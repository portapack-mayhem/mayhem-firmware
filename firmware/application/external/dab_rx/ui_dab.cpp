/*
 * Copyright (C) 2026 Mayhem firmware contributors
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

#include "ui_dab.hpp"
#include "dab/dab_fec.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "portapack_shared_memory.hpp"
#include "string_format.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::dab_rx {

namespace {

/* field_block's value for a block name (Band III then L-Band on PRALINE), or -1. */
int32_t block_value(const char* name) {
    char blk[4];
    for (size_t i = 0; i < dab::kBlockCount; i++) {
        dab::block_at(i, blk);
        if (std::strcmp(blk, name) == 0)
            return static_cast<int32_t>(i);
    }
    return -1;
}

/* Tiny stack-buffer formatters: avoids std::string +/-/resize and linker stubs. */
char* put_str(char* p, const char* s) {
    while (*s)
        *p++ = *s++;
    return p;
}

char* put_uint(char* p, uint32_t v, size_t width = 0) {
    char tmp[10];
    size_t n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10));
        v /= 10;
    } while (v != 0);
    while (n < width)
        *p++ = ' ', --width;
    while (n > 0)
        *p++ = tmp[--n];
    return p;
}

/* Text::set() repaints even an unchanged line, and refresh() runs on every
 * status. get() would copy the string; this reads it in place. */
struct TextPeek : Text {
    static constexpr std::string Text::*kText = &TextPeek::text;
};

__attribute__((noinline)) void set_text(Text& t, const char* s) {
    if (std::strcmp((t.*TextPeek::kText).c_str(), s) != 0)
        t.set(s);
}

/* The image, and the one message this app sends it. baseband::send_message()
 * is private to the firmware, so this is the same hand-over: post, raise the
 * M0 -> M4 event, wait for the M4 to take it, panic if it never does. */
constexpr portapack::spi_flash::image_tag_t kImageTagDab{'P', 'D', 'A', 'B'};

void set_subchannel(uint16_t start_cu, uint16_t size_cu, uint8_t protection_level, bool option_b, bool dab_plus, uint32_t carrier_hz, bool restart = false) {
    const DabConfigureMessage message{start_cu, size_cu, protection_level, option_b, dab_plus, carrier_hz, restart};
    shared_memory.baseband_message = &message;
    lpc43xx::creg::m0apptxevent::assert_event();
#ifdef PRALINE
    auto count = 200'000'000u;
#else
    auto count = UINT32_MAX;
#endif
    while (shared_memory.baseband_message && --count);
    if (count == 0)
        chDbgPanic("DAB Msg Timeout");
}

}  // namespace

DabView::DabView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(kImageTagDab);

    /* Unset, the codec keeps the previous app's rate. 48 kHz is the 24 kHz
     * AAC core doubled by dab::AudioRing. Set before start(), which unmutes. */
    audio::set_rate(audio::Rate::Hz_48000);

    audio::output::start();

    add_children({&labels,
                  &field_frequency,
                  &field_rf_amp,
                  &field_lna,
                  &field_vga,
#ifdef PRALINE
                  &rssi,
#endif
                  &field_volume,
                  &field_block,
                  &field_service,
                  &text_dls,
                  &text_quality});

    for (size_t row = 0; row < kServiceRows; row++) {
        service_rows_[row].set_parent_rect({UI_POS_X(0), UI_POS_Y(5 + static_cast<int>(row)), UI_POS_WIDTH_REMAINING(0), 16});
        add_child(&service_rows_[row]);
    }

    /* A value indexes Band III then L-Band end to end, as tune_block() decodes it.
     * Whole option_t values: emplace_back(const char*, int) would instantiate a
     * template the firmware lacks, and the linker places it there, not in the app. */
    OptionsField::options_t options;
    char blk[4];
    for (size_t i = 0; i < dab::kBlockCount; i++) {
        dab::block_at(i, blk);
        options.emplace_back(OptionsField::option_t{blk, static_cast<int32_t>(i)});
    }

    field_block.set_options(std::move(options));

    field_block.on_change = [this](size_t, OptionsField::value_t v) {
        this->tune_block(static_cast<size_t>(v));
    };

    field_service.on_change = [this](size_t, OptionsField::value_t v) {
        if (!rebuilding_services_)
            this->select_service(static_cast<size_t>(v));
    };

    /* Tuned by hand: another multiplex, or none, so the list is not this one's. */
    field_frequency.updated = [this](rf::Frequency) {
        if (tuning_block_)
            return;
        database_.clear();
        parser_.reset_counters();
        search_frames_ = 0;
        stop_audio(true);
        pending_sid_ = 0;
        refresh();
    };

    /* DAB mode I's native rate. The passband sits a quarter rate off centre;
     * open the analogue filter to fit it. */
#ifdef PRALINE
    receiver_model.set_wide_lpf_enabled(true);
#else
    receiver_model.set_baseband_bandwidth(3500000);
#endif
    receiver_model.set_sampling_rate(2048000);
    /* Again after settings_ loaded rx_dab.ini, which can hold the mode of the
     * app before: an audio mode would set the codec to 24 or 12 kHz and send
     * the baseband its configuration, SpectrumAnalysis would tune to the
     * block's centre. */
    receiver_model.set_modulation(ReceiverModel::Mode::Capture);
    receiver_model.enable();

    int32_t start = block_value(block_name_.c_str());
#ifdef PRALINE
    if (start < 0)
        start = block_value("11C");
    /* Always tune, also when the block is the first option (5A), which
     * set_by_value() would leave without calling on_change. Values are indices. */
    if (start >= 0)
        field_block.set_selected_index(static_cast<size_t>(start), true);
#else
    if (start < 0)
        start = 28; /* 11C */
    field_block.set_selected_index(static_cast<size_t>(start), true);
#endif

    refresh();
}

DabView::~DabView() {
    audio::output::stop();
    receiver_model.disable();
#ifdef PRALINE
    receiver_model.set_wide_lpf_enabled(false);
#endif
    baseband::shutdown();
}

void DabView::focus() {
    field_block.focus();
}

void DabView::tune_block(size_t table_index) {
    if (table_index >= dab::kBlockCount)
        return;
    char name[4];
    const uint32_t freq_hz = dab::block_at(table_index, name);
    block_name_ = name;

    /* A new block is a new multiplex: the old list is wrong, not stale. */
    database_.clear();
    parser_.reset_counters();
    fib_error_rate_ = dab::kFibsPerFrame;
    search_frames_ = 0;

    receiver_model.set_target_frequency(freq_hz);
    tuning_block_ = true;
    field_frequency.set_value(freq_hz);
    tuning_block_ = false;
    /* After the retune, so the hunt starts on the new block's samples. */
    stop_audio(true);
    pending_sid_ = station_sid_;

    refresh();
}

void DabView::on_fib(const uint8_t* fib) {
    parser_.parse_fib(fib, database_);

    /* After a reconfiguration the old layout decodes to noise rather than an
     * error, so audio stops and the list is rebuilt. */
    if (database_.reconfiguration_pending()) {
        database_.acknowledge_reconfiguration();

        stop_audio();
        database_.clear();
        search_frames_ = 0;
        /* Play the same station again once the new layout is in. */
        pending_sid_ = station_sid_;
    }
}

/* Data services (EPG, slideshow carousels) have 32-bit service IDs; audio
 * services have 16-bit ones (EN 300 401 6.3.1). */
bool DabView::is_data_service(const dab::DabService& service) {
    return service.sid > 0xFFFF;
}

/* Mirrors the checks in the baseband's on_message(): a subchannel it refuses
 * leaves the FIC locked and the engagement never releases. */
bool DabView::fits_image(const dab::DabService& service) {
    constexpr uint16_t kMaxSubchannelCu = dab::kMaxCodedBitsPerCif / dab::kBitsPerCu;
    if (service.size_cu > kMaxSubchannelCu)
        return false;
    if (!dab::subchannel_placement_ok(service.start_cu, service.size_cu))
        return false;
    dab::ProtectionProfile profile{};
    profile.kind = dab::ProtectionKind::Eep;
    profile.level = service.protection.level;
    profile.option_b = service.protection.option_b;
    const uint32_t bits = dab::eep_subchannel_bits(service.size_cu, profile);
    return bits != 0 && bits <= dab::kMaxPayloadBitsPerCif;
}

/* A row that cannot play. The station already picked stays picked:
 * scrolling past a "-" row must not stop it. */
void DabView::refuse(const char* why) {
    if (!engage_.wanted())
        stop_audio();
    set_message(why);
}

void DabView::stop_audio(bool restart) {
    /* Back to FIC only; half-assembled PAD is meaningless. */
    audio_selected_ = false;
    engage_.drop();
    selected_sid_ = 0;
#ifdef PRALINE
    xpad_.reset();
    dls_.reset();
#endif
    set_message("");
    set_subchannel(0, 0, 0, false, false, static_cast<uint32_t>(receiver_model.target_frequency()), restart);
}

void DabView::select_service(size_t index) {
    if (index >= database_.service_count())
        return;

    const auto& service = database_.services()[index];
    pending_sid_ = 0;
    if (!service.is_playable()) {
        if (!service.has_audio_component) {
#ifdef PRALINE
            refuse("data service, no audio");
#else
            refuse("data only");
#endif
            return;
        }
#ifdef PRALINE
        refuse(service.has_label() ? "waiting for subchannel" : "waiting for label");
#else
        refuse("waiting...");
#endif
        pending_sid_ = service.sid;
        return;
    }

    /* The baseband would refuse it silently, which looks like a dead receiver. */
    if (!fits_image(service)) {
#ifdef PRALINE
        refuse(dab::subchannel_placement_ok(service.start_cu, service.size_cu) ? "too wide for this image"
                                                                               : "subchannel placement unsupported");
#else
        refuse("unsupported");
#endif
        return;
    }

    /* Until ASCTy arrives is_dab_plus reads false, and a DAB+ subchannel
     * engaged as classic DAB is decoded at full cost and discarded. */
    if (service.ascty == dab::kAsctyUnknown) {
#ifdef PRALINE
        refuse("waiting for component type");
#else
        refuse("waiting...");
#endif
        pending_sid_ = service.sid;
        return;
    }

    if (!service.is_dab_plus) {
#ifdef PRALINE
        refuse("DAB (MP2) not supported");
#else
        refuse("MP2 unsupported");
#endif
        return;
    }

    const Target target{service.start_cu, service.size_cu, service.protection.level,
                        service.protection.option_b, service.is_dab_plus};
    /* Back onto the playing station: re-sending would flush the deinterleaver,
     * superframe and decoder (half a second of silence) and lose the DLS text. */
    if (engage_.engaged() && service.sid == selected_sid_ && target == target_) {
#ifdef PRALINE
        set_message(dls_.text());
#else
        set_message("");
#endif
        return;
    }

    selected_sid_ = service.sid;
    station_sid_ = service.sid;
    audio_selected_ = true;

#ifdef PRALINE
    xpad_.reset();
    dls_.reset();
#endif
    set_message("");

    target_ = target;
    /* On a working lock the baseband swaps the subchannel without
     * re-acquiring; otherwise manage_engagement() waits for the lock. */
    if (engage_.want() == dab::Engagement::Action::Engage)
        engage_target();
    else
        set_message("tuning...");
}

void DabView::engage_target() {
#ifdef PRALINE
    if (message_is("tuning...") || message_is("signal lost, retrying"))
        set_message("");
#else
    set_message("");
#endif
    silent_frames_ = 0;
    set_subchannel(target_.start_cu, target_.size_cu, target_.level,
                   target_.option_b, target_.dab_plus,
                   static_cast<uint32_t>(receiver_model.target_frequency()));
}

void DabView::release_target() {
    /* A dead constellation does not recover by itself: re-acquire. The pick
     * is engaged again on lock. */
#ifdef PRALINE
    xpad_.reset();
    dls_.reset();
#endif
    set_message("signal lost, retrying");
    set_subchannel(0, 0, 0, false, false, static_cast<uint32_t>(receiver_model.target_frequency()), true);
}

void DabView::manage_engagement(bool locked, uint16_t constellation_r4) {
    switch (engage_.on_frame(locked, constellation_r4, false)) {
        case dab::Engagement::Action::Engage:
            engage_target();
            break;
        case dab::Engagement::Action::Release:
            release_target();
            break;
        default:
            break;
    }
}

void DabView::retry_if_silent(uint16_t msc_state, uint8_t units_decoded) {
    if (!(msc_state & 1) || !engage_.engaged() || units_decoded != 0) {
        silent_frames_ = 0;
        return;
    }
    if (++silent_frames_ < kSilentRetryFrames)
        return;

    /* Silent because the decoder cannot play it: say so instead of retrying. */
    if (msc_state & kMscUnsupported) {
        station_sid_ = 0;
        stop_audio();
#ifdef PRALINE
        set_message("audio format not supported");
#else
        set_message("unsupported");
#endif
        return;
    }

    engage_target();
    /* Restart the warm-up and the loss window with it. */
    lost_state_ = 0;
    set_message("no audio, retrying");
}

#ifdef PRALINE
void DabView::on_pad(const uint8_t* data, size_t length) {
    xpad_.push_pad(data, length, *this);
}

void DabView::on_dls_group(const uint8_t* data, size_t length) {
    if (dls_.push_segment(data, length) && dls_.take_new_text()) {
        set_message(dls_.text());
    }
}
#endif

void DabView::refresh_service_options() {
    const size_t count = database_.service_count();

    /* Labels (FIG 1/1) arrive after the services (FIG 0/2), so the count
     * alone would freeze the dropdown on "(no label)". */
    uint32_t signature = static_cast<uint32_t>(count);
#ifdef PRALINE
    for (size_t i = 0; i < count; i++) {
        const char* label = database_.services()[i].label;
        for (const char* c = label; *c != '\0'; ++c)
            signature = signature * 31u + static_cast<uint8_t>(*c);

        /* Placement, ASCTy and protection arrive later still and change the mark. */
        signature = signature * 31u + database_.services()[i].size_cu;
        signature = signature * 31u + database_.services()[i].start_cu;
        signature = signature * 31u + database_.services()[i].ascty;
        signature = signature * 31u + database_.services()[i].protection.level;
        signature = signature * 31u + (database_.services()[i].protection.option_b ? 1u : 0u);
        signature = signature * 31u + (database_.services()[i].is_playable() ? 1u : 0u);
    }
#else
    const auto* raw = reinterpret_cast<const uint8_t*>(database_.services());
    for (size_t i = 0; i < count * sizeof(dab::DabService); ++i)
        signature = signature * 31u + raw[i];
#endif

    if (count == service_options_count_ && signature == service_label_signature_)
        return;

    service_label_signature_ = signature;

    OptionsField::options_t options;
    for (size_t i = 0; i < count; i++) {
        const auto& service = database_.services()[i];
        /* Skip data services and what this image can never play (the rows
         * still show those); what is not playable yet stays, marked "-". */
        if (is_data_service(service) || (service.is_playable() && !fits_image(service)))
            continue;
        char buf[28];
        char* p = put_str(buf, service.has_label() ? service.label : "(no label)");
        if (!service.is_playable())
            p = put_str(p, " -");
        else if (service.ascty != dab::kAsctyUnknown && !service.is_dab_plus)
            p = put_str(p, " (mp2)");
        *p = '\0';
        options.emplace_back(OptionsField::option_t{buf, static_cast<int32_t>(i)});
    }

    service_options_count_ = count;
    picker_count_ = options.size();

    rebuilding_services_ = true;
    field_service.set_options(std::move(options));

    /* The pick's index may have moved as the list filled in. */
    const uint32_t shown_sid = pending_sid_ ? pending_sid_ : audio_selected_ ? selected_sid_
                                                                             : 0;
    size_t pending_index = SIZE_MAX;
    for (size_t i = 0; shown_sid != 0 && i < count; i++) {
        if (database_.services()[i].sid == shown_sid) {
            field_service.set_by_value(static_cast<int32_t>(i));
            if (pending_sid_)
                pending_index = i;
            break;
        }
    }
    rebuilding_services_ = false;

    /* The list changed, so the waiting pick may be complete now. */
    if (pending_index != SIZE_MAX) {
        const auto& service = database_.services()[pending_index];
        if (service.is_playable() && service.ascty != dab::kAsctyUnknown)
            select_service(pending_index);
    }
}

#ifdef PRALINE
namespace {
/* round(10^(k/10)) for k = 1..48: a power ratio's dB by counting. */
constexpr uint16_t kDbSteps[] = {1, 2, 2, 3, 3, 4, 5, 6, 8, 10, 13, 16, 20, 25, 32, 40,
                                 50, 63, 79, 100, 126, 158, 200, 251, 316, 398, 501, 631, 794, 1000, 1259, 1585,
                                 1995, 2512, 3162, 3981, 5012, 6310, 7943, 10000, 12589, 15849, 19953, 25119, 31623, 39811, 50119, 63096};

uint8_t power_db(uint32_t ratio) {
    uint8_t db = 0;
    while (db < sizeof(kDbSteps) / sizeof(kDbSteps[0]) && ratio >= kDbSteps[db])
        ++db;
    return db;
}
}  // namespace

void DabView::account_quality(bool locked, uint16_t null_dip_ratio, uint16_t msc_state, uint8_t dry) {
    locked_ = locked;
    /* The null carries no signal, so reference over null power is (S+N)/N.
     * Smoothed over ~16 frames: a frame whose null was missed reads ~7. */
    if (locked && null_dip_ratio) {
        const int32_t db16 = power_db(null_dip_ratio) * 16;
        snr16_ = snr16_ ? static_cast<uint16_t>(snr16_ + (db16 - snr16_) / 16) : static_cast<uint16_t>(db16);
    }
    if (!(msc_state & 1)) {
        if (warm_ && (message_is("warming up...") || message_is("no audio, retrying")))
            set_message("");
        lost_state_ = 0;
        warm_ = false;
        return;
    }
    if (msc_state != lost_state_) {
        lost_state_ = msc_state;
        for (auto& d : lost_dry_)
            d = 0;
        lost_bucket_ = 0;
        lost_full_ = 0;
        lost_frames_ = 0;
        warm_ = true;
        warm_frames_ = 0;
        warm_flow_ = 0;
        if (!message_[0])
            set_message("warming up...");
        return;
    }
    if (warm_) {
        warm_flow_ = dry == 0 ? static_cast<uint8_t>(warm_flow_ + 1) : 0;
        if (warm_flow_ >= kWarmFlowFrames || ++warm_frames_ >= kWarmMaxFrames) {
            warm_ = false;
            if (message_is("warming up...") ||
                (warm_flow_ >= kWarmFlowFrames && message_is("no audio, retrying")))
                set_message("");
        }
        return;
    }
    lost_dry_[lost_bucket_] = static_cast<uint16_t>(lost_dry_[lost_bucket_] + dry);
    if (++lost_frames_ >= kLostBucketFrames) {
        lost_frames_ = 0;
        lost_bucket_ = static_cast<uint8_t>((lost_bucket_ + 1) % kLostBuckets);
        lost_dry_[lost_bucket_] = 0;
        if (lost_full_ < kLostBuckets - 1)
            ++lost_full_;
    }
}
#endif

void DabView::on_status(const DabStatusMessage& m) {
    const bool locked = m.sync == DabStatusMessage::Sync::Locked;
    fib_error_rate_ = m.fib_errors;

    manage_engagement(locked, m.constellation_r4);
    retry_if_silent(m.msc_state, m.units_decoded);
#ifdef PRALINE
    account_quality(locked, m.null_dip_ratio, m.msc_state, m.audio_dry);
#else
    locked_ = locked;
    lost_state_ = m.msc_state;
    if (locked && m.null_dip_ratio) {
        const int32_t db16 = (3 * (31 - __builtin_clz(m.null_dip_ratio))) * 16;
        snr16_ = snr16_ ? static_cast<uint16_t>(snr16_ + (db16 - snr16_) / 16) : static_cast<uint16_t>(db16);
    }
#endif
    if (search_frames_ < 0xFFFF)
        ++search_frames_;

    refresh();
}

#ifdef PRALINE
void DabView::set_message(const char* text) {
    if (!std::strcmp(text, message_))
        return;
    std::strncpy(message_, text, sizeof(message_) - 1);
    message_offset_ = 0;
    message_hold_ = kMessageHold;
    render_message();
}

/* One line under the Rx line; text longer than it scrolls, pausing at the
 * start of each pass, three spaces between passes. Called every status (~10 a
 * second). */
void DabView::render_message() {
    const size_t columns = static_cast<size_t>(text_dls.parent_rect().width()) / 8;
    size_t len = 0;
    while (message_[len])
        ++len;
    if (len <= columns) {
        set_text(text_dls, message_);
        return;
    }
    const size_t loop = len + 3;
    if (message_hold_ > 0) {
        --message_hold_;
    } else if (++message_tick_ >= kMessageTicksPerChar) {
        message_tick_ = 0;
        message_offset_ = (message_offset_ + 1) % loop;
        if (message_offset_ == 0)
            message_hold_ = kMessageHold;
    }
    char view[48];
    const size_t n = columns < sizeof(view) ? columns : sizeof(view) - 1;
    for (size_t i = 0; i < n; i++) {
        const size_t k = (message_offset_ + i) % loop;
        view[i] = k < len ? message_[k] : ' ';
    }
    view[n] = '\0';
    set_text(text_dls, view);
}
#else
void DabView::set_message(const char* text) {
    if (text == message_)
        return;
    message_ = text;
    set_text(text_dls, text);
}
#endif

void DabView::refresh() {
#ifdef PRALINE
    render_message();
#endif
    refresh_service_options();

    /* Fixed width, field by field, so nothing moves as the numbers change:
     *   "28dB Lost:   0.3%"   a station playing
     *   "28dB Lost:   warm"   picked, deinterleaver still filling
     *   "28dB FIB:    9/12"   no station: FIBs failed of 12 */
    char qbuf[36];
    char* qp = locked_ ? put_uint(qbuf, (snr16_ + 8) / 16, 2) : put_str(qbuf, "--");
    qp = put_str(qp, "dB ");
    if (lost_state_ & 1) {
#ifdef PRALINE
        if (warm_) {
            qp = put_str(qp, "Lost:   warm ");
        } else {
            uint32_t dry = 0;
            for (const auto d : lost_dry_)
                dry += d;
            const uint32_t frames = static_cast<uint32_t>(lost_full_) * kLostBucketFrames + lost_frames_;
            uint32_t permille = frames ? dry * 1000 / (frames * kTransfersPerFrame) : 0;
            if (permille > 1000)
                permille = 1000;
            qp = put_str(qp, "Lost: ");
            qp = put_uint(qp, permille / 10, 3);
            *qp++ = '.';
            qp = put_uint(qp, permille % 10);
            qp = put_str(qp, "% ");
        }
#else
        qp = put_str(qp, "Audio OK  ");
#endif
    } else {
#ifdef PRALINE
        qp = put_str(qp, "FIB:   ");
#else
        qp = put_str(qp, "FIB:");
#endif
        qp = put_uint(qp, fib_error_rate_, 2);
        qp = put_str(qp, "/12 ");
    }
    *qp = '\0';
    set_text(text_quality, qbuf);

    /* Marker for the picked station, name, then the bit rate right-aligned
     * at the edge ("X" if this image cannot play it, "-" before its subchannel):
     *   ">Station name              96k" */
    const size_t columns = static_cast<size_t>(service_rows_[0].parent_rect().width()) / 8;
    constexpr size_t kTail = 5;
    const size_t name_width = columns > kTail ? columns - kTail : 0;
    /* Rows are the audio services only; `focus` is a database index and
     * `focus_row` its position among them. */
    uint16_t shown[dab::kMaxServices];
    size_t count = 0;
    const size_t focus = picker_count_ ? static_cast<size_t>(field_service.selected_index_value()) : SIZE_MAX;
    size_t focus_row = SIZE_MAX;
    for (size_t i = 0; i < database_.service_count() && count < dab::kMaxServices; i++) {
        if (is_data_service(database_.services()[i]))
            continue;
        if (i == focus)
            focus_row = count;
        shown[count++] = static_cast<uint16_t>(i);
    }
    if (focus_row != SIZE_MAX) {
        if (focus_row < list_top_)
            list_top_ = focus_row;
        else if (focus_row >= list_top_ + kServiceRows)
            list_top_ = focus_row - kServiceRows + 1;
    }
    if (list_top_ + kServiceRows > count)
        list_top_ = (count > kServiceRows) ? count - kServiceRows : 0;

        /* An empty list says what it is waiting for; 96 ms a report. */
#ifdef PRALINE
    static constexpr const char* kReading = " Reading station list... ";
    static constexpr const char* kSearching = " Searching for signal... ";
    static constexpr const char* kAntenna = " Check antenna and block";
#else
    static constexpr const char* kReading = " Reading... ";
    static constexpr const char* kSearching = " Searching... ";
    static constexpr const char* kAntenna = " Check antenna";
#endif
    char line[64];
    const size_t safe_name_width = (name_width < sizeof(line) - 12) ? name_width : (sizeof(line) - 12);
    for (size_t row = 0; row < kServiceRows; row++) {
        const char* out = "";
        if (list_top_ + row >= count) {
            if (count == 0 && row == 0) {
                char* p = put_str(line, database_.has_ensemble_id() ? kReading : kSearching);
                p = put_uint(p, search_frames_ * 96u / 1000u);
                *p++ = 's';
                *p = '\0';
                out = line;
            } else if (count == 0 && row == 1 && !database_.has_ensemble_id() && search_frames_ >= kAntennaHintFrames) {
                out = kAntenna;
            }
        } else {
            const size_t index = shown[list_top_ + row];
            const auto& service = database_.services()[index];

            line[0] = (index == focus) ? '>' : ' ';
            const char* lbl = service.has_label() ? service.label : "(no label)";
            size_t pos = 1;
            while (pos < safe_name_width && *lbl)
                line[pos++] = *lbl++;
            while (pos < safe_name_width)
                line[pos++] = ' ';
            char* p = line + pos;

            const bool mp2 = service.ascty != dab::kAsctyUnknown && !service.is_dab_plus;
            if (!service.has_subchannel()) {
                p = put_str(p, "    -");
            } else if (mp2 || !fits_image(service)) {
                p = put_str(p, "    X");
            } else {
                *p++ = ' ';
                p = put_uint(p, service.bitrate / 1000, 3);
                *p++ = 'k';
            }
            *p = '\0';
            out = line;
        }
        set_text(service_rows_[row], out);
    }
}

} /* namespace ui::external_app::dab_rx */
