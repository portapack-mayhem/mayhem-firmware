#include "ui_file_share.hpp"

#include "baseband_api.hpp"
#include "cc1101_packet.hpp"
#include "file_path.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "ui_fileman.hpp"

#include "fileshare_protocol.hpp"
#include "md5.hpp"

#include <algorithm>
#include <cstring>

using namespace portapack;
namespace fs = std::filesystem;
namespace proto = ui::external_app::fileshare::protocol;

namespace ui::external_app::fileshare {
namespace {
constexpr uint32_t TX_SAMPLE_RATE = 2280000;
constexpr uint32_t TX_SAMPLES_PER_BIT = 227;
constexpr systime_t TX_MARGIN = MS2ST(1000);
constexpr systime_t TX_SETTLE_MS = 20;
constexpr systime_t TX_DRAIN_MS = 10;
constexpr systime_t DATA_GAP_MS = MS2ST(120);
constexpr systime_t RETRY_MS = MS2ST(700);
constexpr systime_t ANNOUNCE_MS = MS2ST(3000);
constexpr uint32_t WINDOW_BLOCKS = 16;
constexpr uint32_t MAX_NAME = 36;
constexpr uint32_t SHARE_FREQUENCY = 433920000;

bool safe_name(const uint8_t* bytes, char* output) {
    size_t n = 0;
    while (n < MAX_NAME && bytes[n]) {
        const uint8_t c = bytes[n];
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                             (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == ' ';
        output[n] = allowed ? (char)c : '_';
        ++n;
    }
    if (!n) return false;
    if (output[0] == '.') output[0] = '_';
    output[n] = 0;
    return true;
}

fs::path ascii_path(const char* name) {
    std::u16string wide;
    while (*name) wide.push_back((char16_t)(uint8_t)*name++);
    return fs::path{wide};
}
}  // namespace

FileShareView::FileShareView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_subghz_chat);
    add_children({&field_frequency, &field_rf_amp, &field_lna, &field_vga, &rssi,
                  &text_tx_label, &tx_view, &button_send, &button_receive,
                  &text_progress, &progressbar, &text_status, &text_filename});
    field_frequency.set_step(25000);
    field_frequency.set_value(SHARE_FREQUENCY);
    field_frequency.set_focusable(false);
    field_rf_amp.set_value(0);
    field_lna.set_value(8);
    field_vga.set_value(10);
    progressbar.set_max(1);
    progressbar.set_value(0);
    receiver_model.enable();

    button_send.on_select = [this](Button&) {
        if (mode_ == Mode::Idle)
            choose_file();
        else
            stop();
    };
    button_receive.on_select = [this](Button&) {
        if (mode_ == Mode::Receiving)
            stop();
        else if (mode_ == Mode::Idle)
            start_receive();
    };
}

FileShareView::~FileShareView() {
    if (transmitting_)
        transmitter_model.disable();
    else
        receiver_model.disable();
    baseband::shutdown();
}

void FileShareView::set_status(const std::string& text) {
    text_status.set(text);
}

void FileShareView::choose_file() {
    auto picker = nav_.push<FileLoadView>("");
    picker->on_changed = [this](fs::path path) { prepare_send(path); };
}

bool FileShareView::start_hash(const fs::path& path, bool receiving) {
    hash_file_.close();
    if (hash_file_.open(path)) return false;
    hash_.reset();
    hashing_receive_ = receiving;
    hash_active_ = true;
    return true;
}

bool FileShareView::prepare_send(const fs::path& path) {
    send_file_.close();
    if (send_file_.open(path)) {
        stop();
        set_status("Cannot open file");
        return false;
    }
    if (send_file_.size() > UINT32_MAX || path.filename().string().size() > MAX_NAME) {
        stop();
        set_status("File too large/name");
        return false;
    }
    file_size_ = (uint32_t)send_file_.size();
    block_count_ = file_size_ / proto::DATA_SIZE + (file_size_ % proto::DATA_SIZE != 0);
    sent_progress_ = 0;
    progressbar.set_max(block_count_ ? block_count_ : 1);
    progressbar.set_value(0);
    text_progress.set("TX: 0%");
    send_name_ = path.filename().string();
    text_filename.set("File name: " + send_name_);
    if (!start_hash(path, false)) {
        stop();
        set_status("Cannot hash file");
        return false;
    }
    send_path_ = path;
    tx_id_ = (uint8_t)(chTimeNow() ^ (chTimeNow() >> 8));
    mode_ = Mode::HashingSend;
    last_announce_ = 0;
    data_stream_ = false;
    button_send.set_text("Stop send");
    button_receive.set_text("Receive");
    set_status("Hashing file");
    return true;
}

void FileShareView::start_receive() {
    incoming_file_.close();
    hash_file_.close();
    incoming_path_ = {};
    final_path_ = {};
    hash_active_ = false;
    hashing_receive_ = false;
    mode_ = Mode::Receiving;
    receive_session_ = false;
    tx_id_ = 0;
    file_size_ = 0;
    block_count_ = 0;
    received_blocks_ = 0;
    window_start_ = 0;
    window_count_ = 0;
    window_mask_ = 0;
    progressbar.set_max(1);
    progressbar.set_value(0);
    text_progress.set("RX: 0%");
    last_activity_ = chTimeNow();
    button_send.set_text("Send file");
    button_receive.set_text("Stop RX");
    set_status("Listening for announce");
}

void FileShareView::stop() {
    mode_ = Mode::Idle;
    data_stream_ = false;
    tx_pending_ = false;
    tx_packet_is_data_ = false;
    const bool was_transmitting = transmitting_;
    incoming_file_.close();
    hash_file_.close();
    if (!incoming_path_.empty()) delete_file(incoming_path_);
    hash_active_ = false;
    hashing_receive_ = false;
    incoming_path_ = {};
    final_path_ = {};
    window_start_ = 0;
    window_count_ = 0;
    window_mask_ = 0;
    received_blocks_ = 0;
    file_size_ = 0;
    block_count_ = 0;
    sent_progress_ = 0;
    send_block_ = 0;
    send_last_block_ = 0;
    receive_session_ = false;
    send_file_.close();
    send_path_ = {};
    send_name_.clear();
    tx_id_ = 0;
    memset(expected_hash_, 0, sizeof(expected_hash_));
    if (was_transmitting)
        start_rx();
    else
        receiver_model.enable();
    button_send.set_text("Send file");
    button_receive.set_text("Receive");
    set_status("Stopped");
}

void FileShareView::queue_announce() {
    proto::begin(radio_packet_, tx_id_, proto::ANNOUNCE);
    const size_t n = std::min<size_t>(send_name_.size(), MAX_NAME);
    memcpy(radio_packet_.data() + 3, send_name_.data(), n);
    proto::put_u32(radio_packet_.data() + 3 + MAX_NAME, file_size_);
    memcpy(radio_packet_.data() + 3 + MAX_NAME + 4, expected_hash_, 16);
    proto::finish(radio_packet_);
    tx_packet_is_data_ = false;
    tx_pending_ = true;
    last_announce_ = chTimeNow();
}

void FileShareView::queue_request(uint32_t first_block, uint32_t after_last_block) {
    if (first_block >= after_last_block) return;
    proto::begin(radio_packet_, tx_id_, proto::REQUEST);
    const uint32_t start = (uint32_t)std::min<uint64_t>((uint64_t)first_block * proto::DATA_SIZE, file_size_);
    const uint32_t end = (uint32_t)std::min<uint64_t>((uint64_t)after_last_block * proto::DATA_SIZE, file_size_);
    proto::put_u32(radio_packet_.data() + 3, start);
    proto::put_u32(radio_packet_.data() + 7, end);
    proto::finish(radio_packet_);
    tx_packet_is_data_ = false;
    tx_pending_ = true;
    last_activity_ = chTimeNow();
}

bool FileShareView::queue_data(uint32_t block) {
    const uint64_t offset = (uint64_t)block * proto::DATA_SIZE;
    if (offset >= file_size_ || !send_file_.seek(offset)) return false;
    uint8_t payload[proto::DATA_SIZE]{};
    const uint32_t size = std::min<uint32_t>(proto::DATA_SIZE, file_size_ - (uint32_t)offset);
    auto read = send_file_.read(payload, size);
    if (!read || read.value() != size) return false;
    proto::begin(radio_packet_, tx_id_, proto::DATA);
    proto::put_u32(radio_packet_.data() + 3, block);
    memcpy(radio_packet_.data() + 7, payload, sizeof(payload));
    proto::finish(radio_packet_);
    tx_packet_is_data_ = true;
    tx_pending_ = true;
    current_tx_block_ = block;
    set_status("Sending " + to_string_dec_uint(block + 1) + "/" + to_string_dec_uint(block_count_));
    return true;
}

void FileShareView::handle_announce(const uint8_t* payload, uint8_t id) {
    if (has_completed_announce_ && id == completed_tx_id_ &&
        memcmp(payload, completed_announce_.data(), completed_announce_.size()) == 0)
        return;
    if (mode_ != Mode::Receiving || receive_session_) return;
    char name[MAX_NAME + 1]{};
    const uint32_t announced_size = proto::get_u32(payload + MAX_NAME);
    if (!safe_name(payload, name)) {
        set_status("Rejected filename/size");
        return;
    }
    tx_id_ = id;
    memcpy(pending_announce_.data(), payload, pending_announce_.size());
    receive_session_ = true;
    file_size_ = announced_size;
    // The wire size is uint32_t, so UINT32_MAX is the largest representable and
    // supported file size. Compute the rounded block count without 32-bit overflow.
    // Zero-byte files are valid and use the empty-file digest path below.
    const uint64_t announced_blocks = ((uint64_t)file_size_ + proto::DATA_SIZE - 1) / proto::DATA_SIZE;
    if (announced_blocks > UINT32_MAX) {
        receive_session_ = false;
        file_size_ = 0;
        set_status("Rejected file size");
        return;
    }
    block_count_ = (uint32_t)announced_blocks;
    received_blocks_ = 0;
    progressbar.set_max(block_count_ ? block_count_ : 1);
    progressbar.set_value(0);
    text_progress.set("RX: 0%  " + std::string(name));
    memcpy(expected_hash_, payload + MAX_NAME + 4, 16);
    text_filename.set("File name: " + std::string(name));
    const fs::path inbox_dir{u"INBOX"};
    ensure_directory(inbox_dir);

    // Include the transfer ID to avoid overwriting an existing file.
    std::string unique{name};
    const auto extension = unique.find_last_of('.');
    unique.insert(extension == std::string::npos ? unique.size() : extension, "_" + to_string_hex(id, 2));
    final_path_ = inbox_dir / ascii_path(unique.c_str());
    incoming_path_ = inbox_dir / ascii_path((unique + ".PART").c_str());
    if (fs::file_exists(final_path_) || incoming_file_.create(incoming_path_)) {
        incoming_file_.close();
        incoming_path_ = {};
        final_path_ = {};
        file_size_ = 0;
        block_count_ = 0;
        received_blocks_ = 0;
        window_start_ = 0;
        window_count_ = 0;
        window_mask_ = 0;
        set_status("Cannot create inbox file");
        receive_session_ = false;
        return;
    }
    window_start_ = 0;
    window_mask_ = 0;
    window_count_ = (uint8_t)std::min<uint32_t>(WINDOW_BLOCKS, block_count_);
    last_activity_ = chTimeNow();
    set_status("Receiving " + std::string(name));
    if (block_count_)
        request_current_window(false);
    else
        finish_receive();
}

void FileShareView::handle_data(const uint8_t* payload, uint8_t id) {
    if (mode_ != Mode::Receiving || id != tx_id_ || incoming_path_.empty()) return;
    const uint32_t block = proto::get_u32(payload);
    const uint64_t window_end = (uint64_t)window_start_ + window_count_;
    if (block >= block_count_ || block < window_start_ || (uint64_t)block >= window_end) return;
    const uint64_t offset = (uint64_t)block * proto::DATA_SIZE;
    if (offset >= file_size_) return;
    const uint32_t n = std::min<uint32_t>(proto::DATA_SIZE, file_size_ - (uint32_t)offset);
    if (!incoming_file_.seek(offset)) return;
    auto written = incoming_file_.write(payload + 4, n);
    if (!written || written.value() != n) {
        set_status("SD write failed");
        stop();
        return;
    }
    const uint16_t bit = (uint16_t)(1u << (block - window_start_));
    if (!(window_mask_ & bit)) {
        ++received_blocks_;
        progressbar.set_value(received_blocks_);
        const uint32_t percent = block_count_ ? (uint32_t)((uint64_t)received_blocks_ * 100 / block_count_) : 100;
        text_progress.set("RX: " + to_string_dec_uint(percent) + "%");
    }
    window_mask_ |= bit;
    last_activity_ = chTimeNow();
    set_status("Received " + to_string_dec_uint(block + 1) + "/" + to_string_dec_uint(block_count_));
    const uint16_t complete = window_count_ == 16 ? 0xFFFFu : (uint16_t)((1u << window_count_) - 1u);
    if (window_mask_ == complete) {
        const uint64_t next_window_start = (uint64_t)window_start_ + window_count_;
        if (next_window_start >= block_count_) {
            finish_receive();
            return;
        }
        window_start_ = (uint32_t)next_window_start;
        window_count_ = (uint8_t)std::min<uint32_t>(WINDOW_BLOCKS, block_count_ - window_start_);
        window_mask_ = 0;
        request_current_window(false);
    }
}

void FileShareView::request_current_window(bool missing_only) {
    if (!window_count_) return;
    const uint32_t window_end = (uint32_t)std::min<uint64_t>(
        (uint64_t)window_start_ + window_count_, block_count_);
    if (!missing_only) {
        queue_request(window_start_, window_end);
        return;
    }
    uint32_t first = window_count_;
    for (uint32_t i = 0; i < window_count_; ++i) {
        if (!(window_mask_ & (1u << i))) {
            first = i;
            break;
        }
    }
    if (first == window_count_) return;
    uint32_t after = first + 1;
    while (after < window_count_ && !(window_mask_ & (1u << after))) ++after;
    const uint32_t first_block = (uint32_t)std::min<uint64_t>((uint64_t)window_start_ + first, window_end);
    const uint32_t after_block = (uint32_t)std::min<uint64_t>((uint64_t)window_start_ + after, window_end);
    queue_request(first_block, after_block);
}

void FileShareView::finish_receive() {
    incoming_file_.close();
    if (!start_hash(incoming_path_, true)) {
        stop();
        set_status("Cannot verify received file");
        return;
    }
    set_status("Verifying received file");
}

void FileShareView::process_hash_chunk() {
    uint8_t buffer[256];
    auto result = hash_file_.read(buffer, sizeof(buffer));
    if (!result) {
        hash_file_.close();
        hash_active_ = false;
        if (hashing_receive_) {
            delete_file(incoming_path_);
            incoming_path_ = {};
        }
        stop();
        set_status("File hash failed");
        return;
    }
    const auto count = result.value();
    if (count) {
        hash_.update(buffer, count);
        return;
    }
    hash_file_.close();
    hash_active_ = false;
    uint8_t actual[16];
    hash_.finish(actual);
    if (hashing_receive_) {
        if (memcmp(actual, expected_hash_, sizeof(actual))) {
            stop();
            set_status("Transfer failed: MD5 mismatch");
            return;
        }
        if (!rename_file(incoming_path_, final_path_).ok()) {
            stop();
            set_status("Verified; rename failed");
            return;
        }
        completed_tx_id_ = tx_id_;
        completed_announce_ = pending_announce_;
        has_completed_announce_ = true;
        incoming_path_ = {};
        final_path_ = {};
        window_start_ = 0;
        window_count_ = 0;
        window_mask_ = 0;
        received_blocks_ = 0;
        receive_session_ = false;
        set_status("Received and verified");
        return;
    }
    memcpy(expected_hash_, actual, sizeof(actual));
    mode_ = Mode::Sending;
    set_status("Sending announce; waiting for response");
}

void FileShareView::on_packet(const SubGhzChatPacketMessage& message) {
    if (!proto::valid(message.data, message.length)) return;
    const uint8_t* packet = message.data;
    if (packet[2] == proto::ANNOUNCE)
        handle_announce(packet + 3, packet[1]);
    else if (packet[2] == proto::DATA)
        handle_data(packet + 3, packet[1]);
    else if (packet[2] == proto::REQUEST && mode_ == Mode::Sending && packet[1] == tx_id_) {
        const uint32_t start = proto::get_u32(packet + 3);
        const uint32_t end = proto::get_u32(packet + 7);
        // Receivers may request through the end of the last full block. Clamp
        // that rounded endpoint to the exact file size before selecting blocks.
        const uint32_t clamped_end = std::min(end, file_size_);
        if (start < end && start < clamped_end) {
            send_block_ = start / proto::DATA_SIZE;
            send_last_block_ = (clamped_end - 1) / proto::DATA_SIZE;
            data_stream_ = true;
            data_ready_at_ = chTimeNow() + DATA_GAP_MS;
            set_status("Sending blocks");
        }
    }
}

void FileShareView::on_frame_sync() {
    if (hash_active_)
        process_hash_chunk();
    if (mode_ == Mode::Sending && !transmitting_ && !data_stream_ &&
        chTimeNow() - last_announce_ >= ANNOUNCE_MS)
        queue_announce();
    if (mode_ == Mode::Receiving && !incoming_path_.empty() &&
        chTimeNow() - last_activity_ >= RETRY_MS)
        request_current_window(true);
    if (mode_ == Mode::Sending && data_stream_ && !transmitting_ && !tx_pending_ &&
        (int32_t)(chTimeNow() - data_ready_at_) >= 0) {
        if (send_block_ <= send_last_block_) {
            if (!queue_data(send_block_++)) {
                data_stream_ = false;
                set_status("File read failed");
            }
        } else {
            data_stream_ = false;
            set_status("Sent requested blocks");
        }
    }
    if (tx_pending_ && !transmitting_) start_tx();
}

void FileShareView::start_tx() {
    tx_pending_ = false;
    transmitting_ = true;
    receiver_model.disable();
    baseband::shutdown();
    chThdSleepMilliseconds(50);
    baseband::run_image(portapack::spi_flash::image_tag_fsktx);
    chThdSleepMilliseconds(50);
    tx_bits_.fill(0);
    cc1101::BitWriter writer{tx_bits_.data(), (tx_bits_.size() - 4) * 8};
    for (size_t i = 0; i < 24; ++i) writer.byte(0xAA);
    if (!writer.packet(radio_packet_.data(), radio_packet_.size())) {
        transmitting_ = false;
        start_rx();
        set_status("Packet encode failed");
        return;
    }
    memcpy(shared_memory.bb_data.data, tx_bits_.data(), tx_bits_.size());
    transmitter_model.set_target_frequency(field_frequency.value());
    transmitter_model.set_sampling_rate(TX_SAMPLE_RATE);
    transmitter_model.set_baseband_bandwidth(1750000);
    transmitter_model.enable();
    chThdSleepMilliseconds(TX_SETTLE_MS);
    baseband::set_fsk_data(writer.bits(), TX_SAMPLES_PER_BIT, cc1101::DEVIATION_HZ, 1000);
}

void FileShareView::start_rx() {
    chThdSleepMilliseconds(TX_DRAIN_MS);
    transmitter_model.disable();
    baseband::shutdown();
    chThdSleepMilliseconds(50);
    baseband::run_image(portapack::spi_flash::image_tag_subghz_chat);
    chThdSleepMilliseconds(50);
    receiver_model.set_sampling_rate(3072000);
    receiver_model.set_baseband_bandwidth(1750000);
    receiver_model.enable();
    transmitting_ = false;
}

void FileShareView::on_tx_done() {
    if (!transmitting_) return;
    const bool sent_data = tx_packet_is_data_;
    start_rx();
    if (sent_data) {
        if (current_tx_block_ + 1 > sent_progress_)
            sent_progress_ = current_tx_block_ + 1;
        progressbar.set_value(sent_progress_);
        const uint32_t percent = block_count_ ? (uint32_t)((uint64_t)sent_progress_ * 100 / block_count_) : 100;
        text_progress.set("TX: " + to_string_dec_uint(percent) + "%");
        data_ready_at_ = chTimeNow() + DATA_GAP_MS;
    }
    tx_packet_is_data_ = false;
    if (mode_ == Mode::Receiving) last_activity_ = chTimeNow();
}

}  // namespace ui::external_app::fileshare
