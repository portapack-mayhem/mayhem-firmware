#pragma once

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "ui_freq_field.hpp"
#include "ui_rssi.hpp"
#include "ui_transmitter.hpp"
#include "radio_state.hpp"
#include "message.hpp"
#include "file.hpp"
#include "md5.hpp"

#include <array>
#include <string>

namespace ui::external_app::fileshare {

class FileShareView : public View {
   public:
    explicit FileShareView(NavigationView& nav);
    ~FileShareView() override;
    std::string title() const override { return "File Share"; }
    void focus() override { button_send.focus(); }

   private:
    enum class Mode : uint8_t { Idle,
                                HashingSend,
                                Sending,
                                Receiving };

    NavigationView& nav_;
    RxRadioState radio_state_{433920000, 1750000, 3072000};
    TxRadioState tx_radio_state_{433920000, 1750000, 2280000};
    Mode mode_{Mode::Idle};
    bool transmitting_{false};
    bool tx_pending_{false};
    bool tx_packet_is_data_{false};
    bool data_stream_{false};
    bool receive_session_{false};
    bool has_completed_announce_{false};
    uint8_t tx_id_{0};
    uint8_t completed_tx_id_{0};
    systime_t last_activity_{0};
    systime_t last_announce_{0};
    systime_t data_ready_at_{0};
    uint32_t file_size_{0};
    uint32_t block_count_{0};
    uint32_t received_blocks_{0};
    uint32_t sent_progress_{0};
    uint32_t current_tx_block_{0};
    uint32_t window_start_{0};
    uint8_t window_count_{0};
    uint16_t window_mask_{0};
    uint32_t send_block_{0};
    uint32_t send_last_block_{0};
    std::string send_name_{};
    std::filesystem::path send_path_{};
    std::filesystem::path incoming_path_{};
    std::filesystem::path final_path_{};
    File send_file_{};
    File incoming_file_{};
    File hash_file_{};
    Md5 hash_{};
    bool hashing_receive_{false};
    bool hash_active_{false};
    std::array<uint8_t, 60> radio_packet_{};
    std::array<uint8_t, 56> pending_announce_{};
    std::array<uint8_t, 56> completed_announce_{};
    std::array<uint8_t, 512> tx_bits_{};
    uint8_t expected_hash_[16]{};

    RxFrequencyField field_frequency{{UI_POS_X(0), UI_POS_Y(0)}, nav_};
    RFAmpField field_rf_amp{{UI_POS_X(13), UI_POS_Y(0)}};
    LNAGainField field_lna{{UI_POS_X(15), UI_POS_Y(0)}};
    VGAGainField field_vga{{UI_POS_X(18), UI_POS_Y(0)}};
    RSSI rssi{{UI_POS_X(21), UI_POS_Y(0), UI_POS_WIDTH_REMAINING(24), 4}};
    Text text_tx_label{{UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(12), UI_POS_HEIGHT(1)}, "TX settings:"};
    TransmitterView2 tx_view{{UI_POS_X(12), UI_POS_Y(1)}, true};
    Button button_send{{UI_POS_X(1), UI_POS_Y(2), UI_POS_WIDTH(10), UI_POS_HEIGHT(2)}, "Send file"};
    Button button_receive{{UI_POS_X(14), UI_POS_Y(2), UI_POS_WIDTH(10), UI_POS_HEIGHT(2)}, "Receive"};
    Text text_progress{{UI_POS_X(1), UI_POS_Y(4), UI_POS_WIDTH_REMAINING(2), UI_POS_HEIGHT(1)}, "Transfer progress"};
    ProgressBar progressbar{{UI_POS_X(1), UI_POS_Y(5), UI_POS_WIDTH_REMAINING(2), UI_POS_HEIGHT(1)}};
    Text text_status{{UI_POS_X(1), UI_POS_Y(6), UI_POS_WIDTH_REMAINING(2), UI_POS_HEIGHT(2)}, "Choose Send or Receive"};
    Text text_filename{{UI_POS_X(1), UI_POS_Y(8), UI_POS_WIDTH_REMAINING(2), UI_POS_HEIGHT(2)}, "File name: -"};

    void choose_file();
    bool prepare_send(const std::filesystem::path& path);
    bool start_hash(const std::filesystem::path& path, bool receiving);
    void process_hash_chunk();
    void start_receive();
    void stop();
    void on_packet(const SubGhzChatPacketMessage& message);
    void on_frame_sync();
    void on_tx_done();
    void start_tx();
    void start_rx();
    void queue_announce();
    void queue_request(uint32_t first_block, uint32_t after_last_block);
    bool queue_data(uint32_t block);
    void handle_announce(const uint8_t* payload, uint8_t tx_id);
    void handle_data(const uint8_t* payload, uint8_t tx_id);
    void request_current_window(bool missing_only);
    void finish_receive();
    void set_status(const std::string& text);

    MessageHandlerRegistration packet_handler{
        Message::ID::SubGhzChatPacket,
        [this](Message* const p) { on_packet(*static_cast<const SubGhzChatPacketMessage*>(p)); }};
    MessageHandlerRegistration tx_handler{
        Message::ID::TXProgress,
        [this](Message* const p) {
            if (static_cast<const TXProgressMessage*>(p)->done) on_tx_done();
        }};
    MessageHandlerRegistration frame_handler{
        Message::ID::DisplayFrameSync,
        [this](const Message* const) { on_frame_sync(); }};
};

}  // namespace ui::external_app::fileshare
