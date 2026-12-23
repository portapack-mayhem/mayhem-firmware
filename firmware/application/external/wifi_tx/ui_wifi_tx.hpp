#ifndef __UI_WIFI_TX_HPP__
#define __UI_WIFI_TX_HPP__

#include <cstddef>
#include <cstdint>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "file.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "rtc_time.hpp"
#include "ui_fileman.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_textentry.hpp"
#include "ui_transmitter.hpp"
#include "ui_widget.hpp"
#include "wifi_defs.hpp"

namespace ui::external_app::wifi_tx {

class WifiTxView : public View {
   public:
    explicit WifiTxView(NavigationView& nav);
    ~WifiTxView();

    WifiTxView(const WifiTxView&) = delete;
    WifiTxView& operator=(const WifiTxView&) = delete;

    void focus() override;
    std::string title() const override { return "Wi-Fi TX"; }

   private:
    static constexpr wifi::Security kHardcodedSecurity = wifi::Security::Wpa2Psk;

    void populate_channel_options();
    uint32_t next_rand32();
    void make_random_bssid(uint8_t out_bssid[6]);
    void send_tx_config(bool enable);
    void start_tx();
    void stop_tx();
    void on_tick_second();
    void on_tx_progress(const TXProgressMessage* msg);
    bool open_ssid_file(const std::filesystem::path& path);
    bool read_next_file_ssid();
    void refresh_ui();

    NavigationView& nav_;

    TxRadioState radio_state_{
        static_cast<rf::Frequency>(wifi::channel_to_freq_hz(1u)),
        wifi::kDsssBw,
        wifi::kDsssFs};

    uint8_t cur_ch_{1u};
    uint8_t active_ch_{1u};
    uint8_t mode_idx_{0u};
    uint32_t rng_state_{0x6D2B79F5u};

    app_settings::SettingsManager settings_{
        "tx_wifi",
        app_settings::Mode::TX,
        {
            {"ch"sv, &cur_ch_},
            {"mode"sv, &mode_idx_},
        }};

    std::string manual_ssid_{"Mayhem-WiFi"};
    std::filesystem::path file_path_{};
    char file_name_[26]{};
    File ssid_file_{};
    bool file_loaded_{false};
    uint32_t file_line_idx_{0u};

    char active_ssid_[33]{};
    uint8_t active_ssid_len_{0u};
    uint8_t active_bssid_[6]{};
    uint32_t pkts_sent_{0u};
    bool transmitting_{false};
    bool syncing_ch_{false};
    SignalToken signal_token_tick_second_{};

    OptionsField field_ch{
        {UI_POS_X(0), UI_POS_Y(0)},
        4,
        {}};
    Text lbl_gain{
        {UI_POS_X(5), UI_POS_Y(0), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)},
        "TX:"};
    NumberField field_tx_gain{
        {UI_POS_X(8), UI_POS_Y(0)},
        2,
        {0, 47},
        1,
        ' '};
    Text lbl_amp{
        {UI_POS_X(12), UI_POS_Y(0), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)},
        "AMP:"};
    OptionsField field_rf_amp{
        {UI_POS_X(16), UI_POS_Y(0)},
        3,
        {
            {"OFF", 0},
            {"ON", 1},
        }};

    Text lbl_mode{
        {UI_POS_X(0), UI_POS_Y(1) + 4, UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
        "Mode:"};
    OptionsField field_mode{
        {UI_POS_X(6), UI_POS_Y(1) + 4},
        12,
        {
            {"Manual SSID", 0},
            {"File 1s Rot", 1},
        }};

    Button button_edit_ssid{
        {UI_POS_X(0), UI_POS_Y(3) + 2, UI_POS_WIDTH(14), 26},
        "Edit SSID"};
    Button button_load_file{
        {UI_POS_X_RIGHT(14), UI_POS_Y(3) + 2, UI_POS_WIDTH(14), 26},
        "Load TXT"};

    Text text_sec{
        {UI_POS_X(0), UI_POS_Y(5) + 4, UI_POS_MAXWIDTH, 16},
        "SEC: WPA2-PSK (802.11b 1M)"};
    Text text_file{
        {UI_POS_X(0), UI_POS_Y(6) + 8, UI_POS_MAXWIDTH, 16},
        ""};
    Text text_ssid_lbl{
        {UI_POS_X(0), UI_POS_Y(8) + 4, UI_POS_MAXWIDTH, 16},
        "Active SSID:"};
    Text text_ssid{
        {UI_POS_X(0), UI_POS_Y(9) + 4, UI_POS_MAXWIDTH, 16},
        ""};
    Text text_bssid{
        {UI_POS_X(0), UI_POS_Y(10) + 8, UI_POS_MAXWIDTH, 16},
        ""};
    Text text_status{
        {UI_POS_X(0), UI_POS_Y(12) + 4, UI_POS_MAXWIDTH, 16},
        ""};

    Button button_tx{
        {UI_POS_X(4), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH_REMAINING(8), 32},
        "START"};

    MessageHandlerRegistration message_handler_tx_progress{
        Message::ID::TXProgress,
        [this](const Message* const p) {
            on_tx_progress(static_cast<const TXProgressMessage*>(p));
        }};
};

}  // namespace ui::external_app::wifi_tx

#endif
