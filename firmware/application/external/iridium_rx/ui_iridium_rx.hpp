#ifndef __UI_IRIDIUM_RX_HPP__
#define __UI_IRIDIUM_RX_HPP__

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "event_m0.hpp"
#include "file.hpp"
#include "file_path.hpp"
#include "iridium_defs.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::iridium_rx {

struct IraEntry {
    using Key = uint16_t;
    static constexpr Key invalid_key = 0xFFFFu;

    Key entry_key{0u};
    iridium::IraPacket pkt{};
    uint16_t age_sec{0u};
    uint16_t hits{0u};

    IraEntry()
        : IraEntry{0u} {}

    explicit IraEntry(Key k)
        : entry_key{k} {}

    Key key() const {
        return entry_key;
    }

    static constexpr Key make_key(uint8_t sat_id, uint8_t beam_id) {
        return static_cast<uint16_t>((static_cast<uint16_t>(sat_id) << 8) | beam_id);
    }
};

using IraEntries = RecentEntries<IraEntry>;
using IraEntriesView = RecentEntriesView<IraEntries>;

class IridiumSignalBar : public Widget {
   public:
    explicit IridiumSignalBar(Rect parent_rect)
        : Widget{parent_rect} {}

    void set_rssi(int8_t dbm);
    void reset_peak();
    void paint(Painter& painter) override;

   private:
    int8_t rssi_dbm_{-120};
    int8_t peak_dbm_{-120};
    uint8_t peak_hold_{0u};
};

class IraDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(const IraEntry&)> on_log_entry{};

    explicit IraDetailView(NavigationView& nav);
    IraDetailView(const IraDetailView&) = delete;
    IraDetailView& operator=(const IraDetailView&) = delete;

    void set_entry(const IraEntry& entry, bool reset_bar);
    void update_signal(int8_t peak_dbm);
    const IraEntry& entry() const { return entry_; }

    void focus() override;

   private:
    void refresh_fields();

    NavigationView& nav_;
    IraEntry entry_{};

    Text text_hdr{{UI_POS_X(0), 0, UI_POS_MAXWIDTH, 16}, ""};
    Text text_x{{UI_POS_X(0), 20, UI_POS_MAXWIDTH, 16}, ""};
    Text text_y{{UI_POS_X(0), 36, UI_POS_MAXWIDTH, 16}, ""};
    Text text_z{{UI_POS_X(0), 52, UI_POS_MAXWIDTH, 16}, ""};
    Text text_alt{{UI_POS_X(0), 72, UI_POS_MAXWIDTH, 16}, ""};
    Text text_geo{{UI_POS_X(0), 88, UI_POS_MAXWIDTH, 16}, ""};
    Text text_dop{{UI_POS_X(0), 108, UI_POS_MAXWIDTH, 16}, ""};
    Text text_sig{{UI_POS_X(0), 124, UI_POS_MAXWIDTH, 16}, ""};
    Text text_meta{{UI_POS_X(0), 140, UI_POS_MAXWIDTH, 16}, ""};
    Text text_pages{{UI_POS_X(0), 156, UI_POS_MAXWIDTH, 16}, ""};

    IridiumSignalBar signal_bar{
        {UI_POS_X(0), 178, UI_POS_MAXWIDTH, 14}};

    Text text_info{{UI_POS_X(0), 198, UI_POS_MAXWIDTH, 16}, "IRA: DQPSK 25ksps BCH(31,21)"};

    Button button_log{
        {UI_POS_X(0), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Log CSV"};

    Button button_back{
        {UI_POS_X_RIGHT(12), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Back"};
};

class IridiumRxView : public View {
   public:
    explicit IridiumRxView(NavigationView& nav);
    ~IridiumRxView();

    IridiumRxView(const IridiumRxView&) = delete;
    IridiumRxView& operator=(const IridiumRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "Iridium IRA"; }

   private:
    static constexpr size_t kMaxEntries = 48u;
    static constexpr Dim kHeaderHeight = 4 * 16;

    void configure_baseband(bool reset_sync);
    void tune_freq(uint32_t hz);
    void update_status_bar();
    void sort_entries();
    void log_entry_csv(const IraEntry& entry);
    void set_list_hidden(bool hide);

    void on_ira_packet(const iridium::IraPacket& pkt);
    void on_telemetry(const IridiumTelemetryMessage& msg);
    void on_tick_second();
    void on_show_list();
    void on_show_detail(const IraEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        iridium::kDefaultFreqHz,
        iridium::kBw,
        iridium::kFs,
        ReceiverModel::Mode::SpectrumAnalysis};

    uint8_t chan_idx_{0u};
    uint8_t sort_idx_{0u};
    bool logging_enabled_{false};
    int8_t squelch_dbm_{-108};

    app_settings::SettingsManager settings_{
        "rx_iridium",
        app_settings::Mode::RX,
        {
            {"chan"sv, &chan_idx_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    bool locked_detail_{false};
    bool syncing_freq_{false};
    bool header_written_{false};
    uint16_t tune_gen_{0u};

    int8_t live_rssi_dbm_{-120};
    int8_t live_peak_dbm_{-120};
    uint16_t bursts_seen_{0u};
    uint16_t ira_decoded_{0u};
    int32_t last_doppler_hz_{0};
    char last_status_buf_[28]{};
    SignalToken signal_token_tick_second_{};

    IraEntries entries_{};
    RecentEntriesColumns columns_{{
        {"SAT", 3},
        {"BM", 2},
        {"X(km)", 5},
        {"Y(km)", 5},
        {"Z(km)", 5},
        {"P", 1},
        {"AG", 3},
    }};
    IraEntriesView recent_entries_view{columns_, entries_};
    IraDetailView detail_view{nav_};

    OptionsField field_chan{
        {UI_POS_X(0), UI_POS_Y(0)},
        5,
        {
            {"IRA  ", 0},
            {"BC1  ", 1},
            {"BC2  ", 2},
            {"BC3  ", 3},
            {"BC4  ", 4},
        }};

    RFAmpField field_rf_amp{
        {UI_POS_X(6), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(9), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(13), UI_POS_Y(0)}};

    Text label_sq{
        {UI_POS_X(18), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "SQ"};
    NumberField field_squelch{
        {UI_POS_X(20), UI_POS_Y(0)},
        4,
        {-120, -40},
        4,
        ' '};

    RxFrequencyField field_freq{
        {UI_POS_X(0), UI_POS_Y(1)},
        nav_};
    Text text_doppler{
        {UI_POS_X(11), UI_POS_Y(1), UI_POS_WIDTH_REMAINING(11), UI_POS_HEIGHT(1)},
        ""};

    OptionsField field_sort{
        {UI_POS_X(0), UI_POS_Y(2)},
        4,
        {
            {"Age", 0},
            {"SAT", 1},
            {"SNR", 2},
        }};
    Button button_log{
        {UI_POS_X(6), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X(14), UI_POS_Y(2), UI_POS_WIDTH(7), UI_POS_HEIGHT(1)},
        "Clear"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(3), UI_POS_WIDTH(22), UI_POS_HEIGHT(1)},
        ""};
    IridiumSignalBar status_bar{
        {UI_POS_X(22), UI_POS_Y(3) + 3, UI_POS_WIDTH_REMAINING(22), 10}};

    MessageHandlerRegistration message_handler_ira{
        Message::ID::IridiumIra,
        [this](const Message* const p) {
            const auto& msg = *reinterpret_cast<const IridiumIraMessage*>(p);
            if (msg.tune_gen == this->tune_gen_) {
                this->on_ira_packet(msg.pkt);
            }
        }};

    MessageHandlerRegistration message_handler_telemetry{
        Message::ID::IridiumTelemetry,
        [this](const Message* const p) {
            const auto& msg = *reinterpret_cast<const IridiumTelemetryMessage*>(p);
            if (msg.tune_gen == this->tune_gen_) {
                this->on_telemetry(msg);
            }
        }};
};

}  // namespace ui::external_app::iridium_rx

#endif
