#ifndef __UI_WIFI_RX_HPP__
#define __UI_WIFI_RX_HPP__

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "event_m0.hpp"
#include "file.hpp"
#include "file_path.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"
#include "wifi_defs.hpp"

namespace ui::external_app::wifi_rx {

struct WifiApEntry {
    using Key = uint64_t;
    static constexpr Key invalid_key = 0xFFFFFFFFFFFFFFFFULL;

    Key entry_key{0u};
    uint8_t bssid[6]{};
    uint8_t channel{1u};
    uint8_t ssid_len{0u};
    char ssid[33]{};
    uint16_t beacon_int{100u};
    uint16_t cap_info{0u};
    int8_t rssi_db{-96};
    wifi::Security security{wifi::Security::Open};
    uint8_t flags{0u};
    uint16_t age_sec{0u};
    uint16_t hits{0u};

    WifiApEntry()
        : WifiApEntry{0u} {}

    explicit WifiApEntry(Key k)
        : entry_key{k} {}

    Key key() const {
        return entry_key;
    }

    static constexpr Key make_key(const uint8_t b[6]) {
        return (static_cast<uint64_t>(b[0]) << 40) |
               (static_cast<uint64_t>(b[1]) << 32) |
               (static_cast<uint64_t>(b[2]) << 24) |
               (static_cast<uint64_t>(b[3]) << 16) |
               (static_cast<uint64_t>(b[4]) << 8) |
               static_cast<uint64_t>(b[5]);
    }
};

using WifiApEntries = RecentEntries<WifiApEntry>;
using WifiApEntriesView = RecentEntriesView<WifiApEntries>;

class WifiSignalBar : public Widget {
   public:
    explicit WifiSignalBar(Rect parent_rect)
        : Widget{parent_rect} {}

    void set_db(int8_t db);
    void reset_peak();
    void paint(Painter& painter) override;

   private:
    int8_t level_db_{-96};
    int8_t peak_db_{-96};
    uint8_t peak_hold_{0u};
};

class WifiDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(const WifiApEntry&)> on_log_entry{};

    explicit WifiDetailView(NavigationView& nav);
    WifiDetailView(const WifiDetailView&) = delete;
    WifiDetailView& operator=(const WifiDetailView&) = delete;

    void set_entry(const WifiApEntry& entry, bool reset_bar);
    void update_db(int8_t db);
    const WifiApEntry& entry() const { return entry_; }

    void focus() override;

   private:
    void refresh_fields();

    NavigationView& nav_;
    WifiApEntry entry_{};
    int8_t live_db_{-96};

    Text text_ssid{{UI_POS_X(0), UI_POS_Y(0), UI_POS_MAXWIDTH, 16}, ""};
    Text text_bssid{{UI_POS_X(0), UI_POS_Y(1) + 4, UI_POS_MAXWIDTH, 16}, ""};
    Text text_ch{{UI_POS_X(0), UI_POS_Y(2) + 6, UI_POS_MAXWIDTH, 16}, ""};
    Text text_sec{{UI_POS_X(0), UI_POS_Y(3) + 8, UI_POS_MAXWIDTH, 16}, ""};
    Text text_meta{{UI_POS_X(0), UI_POS_Y(4) + 10, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rf{{UI_POS_X(0), UI_POS_Y(6), UI_POS_MAXWIDTH, 16}, ""};

    WifiSignalBar signal_bar{
        {UI_POS_X(0), UI_POS_Y(8), UI_POS_MAXWIDTH, 14}};

    Text text_info{{UI_POS_X(0), UI_POS_Y(9) + 6, UI_POS_MAXWIDTH, 16}, "802.11b 1Mbps DSSS Barker"};

    Button button_log{
        {UI_POS_X(0), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Log CSV"};

    Button button_back{
        {UI_POS_X_RIGHT(12), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Back"};
};

class WifiRxView : public View {
   public:
    explicit WifiRxView(NavigationView& nav);
    ~WifiRxView();

    WifiRxView(const WifiRxView&) = delete;
    WifiRxView& operator=(const WifiRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "Wi-Fi Scanner"; }

   private:
    static constexpr size_t kMaxAps = 40u;
    static constexpr Dim kHeaderHeight = 3 * 16;

    void configure_baseband(bool reset_sync);
    void tune_channel(uint8_t ch);
    void advance_scan();
    void update_status_bar();
    void sort_entries();
    void log_ap_csv(const WifiApEntry& entry);
    void set_list_hidden(bool hide);

    void on_wifi_beacon(const wifi::BeaconPacket& pkt);
    void on_channel_stats(const ChannelStatistics& stats);
    void on_tick_second();
    void on_show_list();
    void on_show_detail(const WifiApEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        wifi::channel_to_freq_hz(1u),
        wifi::kBw,
        wifi::kFs,
        ReceiverModel::Mode::SpectrumAnalysis};

    uint8_t ch_idx_{0u};
    uint8_t sort_idx_{0u};
    bool logging_enabled_{false};

    app_settings::SettingsManager settings_{
        "rx_wifi",
        app_settings::Mode::RX,
        {
            {"ch"sv, &ch_idx_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    bool scanning_{true};
    bool locked_detail_{false};
    bool syncing_ch_{false};
    uint8_t scan_pos_{0u};
    uint8_t scan_ticks_{0u};
    uint8_t cur_ch_{1u};
    uint16_t tune_gen_{0u};

    int8_t live_db_{-96};
    uint32_t total_beacons_{0u};
    char last_status_buf_[28]{};
    SignalToken signal_token_tick_second_{};

    WifiApEntries entries_{};
    RecentEntriesColumns columns_{{
        {"CH", 2},
        {"SSID", 14},
        {"SEC", 4},
        {"DB", 3},
        {"AG", 3},
    }};
    WifiApEntriesView recent_entries_view_{columns_, entries_};
    WifiDetailView detail_view_{nav_};

    OptionsField field_ch{
        {UI_POS_X(0), UI_POS_Y(0)},
        4,
        {
            {"CH01", 1},
            {"CH02", 2},
            {"CH03", 3},
            {"CH04", 4},
            {"CH05", 5},
            {"CH06", 6},
            {"CH07", 7},
            {"CH08", 8},
            {"CH09", 9},
            {"CH10", 10},
            {"CH11", 11},
            {"CH12", 12},
            {"CH13", 13},
        }};

    RFAmpField field_rf_amp{
        {UI_POS_X(5), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(8), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(12), UI_POS_Y(0)}};

    Button button_scan{
        {UI_POS_X_RIGHT(5), UI_POS_Y(0), UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
        "Stop"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(21), UI_POS_HEIGHT(1)},
        ""};
    WifiSignalBar status_bar{
        {UI_POS_X(21), UI_POS_Y(1) + 3, UI_POS_WIDTH_REMAINING(21), 10}};

    OptionsField field_sort{
        {UI_POS_X(0), UI_POS_Y(2)},
        4,
        {
            {"Lvl", 0},
            {"CH", 1},
            {"Age", 2},
        }};
    Button button_log{
        {UI_POS_X(6), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X(13), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Clear"};
    Text text_cnt{
        {UI_POS_X_RIGHT(6), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "AP:0"};

    MessageHandlerRegistration message_handler_stats{
        Message::ID::ChannelStatistics,
        [this](const Message* const p) {
            on_channel_stats(static_cast<const ChannelStatisticsMessage*>(p)->statistics);
        }};

    MessageHandlerRegistration message_handler_beacon{
        Message::ID::WifiBeacon,
        [this](const Message* const p) {
            const auto& msg = *reinterpret_cast<const WifiBeaconMessage*>(p);
            if (msg.tune_gen == tune_gen_) {
                on_wifi_beacon(msg.pkt);
            }
        }};
};

}  // namespace ui::external_app::wifi_rx

#endif
