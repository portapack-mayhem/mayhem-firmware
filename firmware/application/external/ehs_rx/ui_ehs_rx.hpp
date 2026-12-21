#ifndef __UI_EHS_RX_HPP__
#define __UI_EHS_RX_HPP__

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "ehs_decoder.hpp"
#include "file.hpp"
#include "file_path.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::ehs_rx {

using EhsEntries = RecentEntries<EhsAircraft>;
using EhsEntriesView = RecentEntriesView<EhsEntries>;

class EhsDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(const EhsAircraft&)> on_log_entry{};

    explicit EhsDetailView(NavigationView& nav);
    EhsDetailView(const EhsDetailView&) = delete;
    EhsDetailView& operator=(const EhsDetailView&) = delete;

    void set_entry(const EhsAircraft& entry);
    const EhsAircraft& entry() const { return entry_; }
    void focus() override;
    void paint(Painter& painter) override;

   private:
    void refresh_fields();

    NavigationView& nav_;
    EhsAircraft entry_{};

    Text text_hdr{{UI_POS_X(0), UI_POS_Y(0), UI_POS_MAXWIDTH, 16}, ""};
    Text text_bds{{UI_POS_X(0), UI_POS_Y(1), UI_POS_MAXWIDTH, 16}, ""};

    Text lbl_ap{{UI_POS_X(0), UI_POS_Y(2) + 4, UI_POS_MAXWIDTH, 16}, "-- AUTOPILOT (BDS40/TC29) --"};
    Text text_ap1{{UI_POS_X(0), UI_POS_Y(3) + 4, UI_POS_MAXWIDTH, 16}, ""};
    Text text_ap2{{UI_POS_X(0), UI_POS_Y(4) + 4, UI_POS_MAXWIDTH, 16}, ""};
    Text text_ap3{{UI_POS_X(0), UI_POS_Y(5) + 4, UI_POS_MAXWIDTH, 16}, ""};

    Text lbl_kin{{UI_POS_X(0), UI_POS_Y(6) + 8, UI_POS_MAXWIDTH, 16}, "-- FLIGHT (BDS50/BDS60) --"};
    Text text_kin1{{UI_POS_X(0), UI_POS_Y(7) + 8, UI_POS_MAXWIDTH, 16}, ""};
    Text text_kin2{{UI_POS_X(0), UI_POS_Y(8) + 8, UI_POS_MAXWIDTH, 16}, ""};

    Text lbl_wx{{UI_POS_X(0), UI_POS_Y(9) + 12, UI_POS_MAXWIDTH, 16}, "-- UPPER-AIR WEATHER --"};
    Text text_wx1{{UI_POS_X(0), UI_POS_Y(10) + 12, UI_POS_MAXWIDTH, 16}, ""};
    Text text_wx2{{UI_POS_X(0), UI_POS_Y(11) + 12, UI_POS_MAXWIDTH, 16}, ""};
    Text text_wx3{{UI_POS_X(0), UI_POS_Y(12) + 12, UI_POS_MAXWIDTH, 16}, ""};
    Text text_acas{{UI_POS_X(0), UI_POS_Y(13) + 16, UI_POS_MAXWIDTH, 16}, ""};

    Button button_log{
        {UI_POS_X(0), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Log CSV"};

    Button button_back{
        {UI_POS_X_RIGHT(12), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Back"};
};

class EhsWxProfileView : public View {
   public:
    static constexpr size_t kNumLayers = 6u;
    std::function<void(void)> on_close{};

    explicit EhsWxProfileView(NavigationView& nav);
    EhsWxProfileView(const EhsWxProfileView&) = delete;
    EhsWxProfileView& operator=(const EhsWxProfileView&) = delete;

    void update_profile(const EhsEntries& entries);
    void focus() override;
    void paint(Painter& painter) override;

   private:
    NavigationView& nav_;
    WxLayerSummary layers_[kNumLayers]{};
    uint16_t sfc_qnh_x10_{0u};
    uint16_t sfc_qnh_cnt_{0u};
    uint16_t wx_ac_cnt_{0u};

    Text text_title{{UI_POS_X(0), UI_POS_Y(0), UI_POS_MAXWIDTH, 16}, "UPPER-AIR SOUNDING (EHS/B44)"};
    Text text_qnh{{UI_POS_X(0), UI_POS_Y(1) + 2, UI_POS_MAXWIDTH, 16}, ""};
    Text text_cols{{UI_POS_X(0), UI_POS_Y(2) + 6, UI_POS_MAXWIDTH, 16}, "LAYER   OAT  ISA  WIND   N"};
    Text text_row0{{UI_POS_X(0), UI_POS_Y(3) + 8, UI_POS_MAXWIDTH, 16}, ""};
    Text text_row1{{UI_POS_X(0), UI_POS_Y(4) + 12, UI_POS_MAXWIDTH, 16}, ""};
    Text text_row2{{UI_POS_X(0), UI_POS_Y(5) + 16, UI_POS_MAXWIDTH, 16}, ""};
    Text text_row3{{UI_POS_X(0), UI_POS_Y(6) + 20, UI_POS_MAXWIDTH, 16}, ""};
    Text text_row4{{UI_POS_X(0), UI_POS_Y(7) + 24, UI_POS_MAXWIDTH, 16}, ""};
    Text text_row5{{UI_POS_X(0), UI_POS_Y(8) + 28, UI_POS_MAXWIDTH, 16}, ""};
    Text text_note{{UI_POS_X(0), UI_POS_Y(11) + 8, UI_POS_MAXWIDTH, 16}, "Wind: FROM deg/kt  OAT: degC"};

    Button button_back{
        {UI_POS_X_RIGHT(12), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Back"};
};

class EhsRxView : public View {
   public:
    explicit EhsRxView(NavigationView& nav);
    ~EhsRxView();

    EhsRxView(const EhsRxView&) = delete;
    EhsRxView& operator=(const EhsRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "Mode-S EHS"; }

   private:
    static constexpr size_t kMaxAircraft = 48u;
    static constexpr uint16_t kExpireSec = 180u;
    static constexpr Dim kHeaderHeight = 3 * 16;

    enum class SubView : uint8_t {
        List = 0,
        Detail = 1,
        WxProfile = 2,
    };

    void on_frame(const ADSBFrameMessage* msg);
    void on_tick_second();
    void update_stats_text();
    void sort_entries();
    void log_aircraft_csv(const EhsAircraft& ac);
    void set_list_hidden(bool hide);
    void show_list();
    void show_detail(const EhsAircraft& ac);
    void show_wx_profile();

    NavigationView& nav_;

    RxRadioState radio_state_{
        1'090'000'000,
        2'500'000,
        2'000'000,
        ReceiverModel::Mode::SpectrumAnalysis};

    int32_t mag_var_deg_{5};
    uint8_t sort_idx_{0u};
    bool logging_enabled_{false};

    app_settings::SettingsManager settings_{
        "rx_ehs",
        app_settings::Mode::RX,
        {
            {"magvar"sv, &mag_var_deg_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    SubView sub_view_{SubView::List};
    uint32_t detail_icao_{EhsAircraft::invalid_key};
    uint32_t total_ehs_{0u};
    uint8_t tick_div_{0u};
    char last_stats_buf_[32]{};
    SignalToken signal_token_tick_second_{};

    EhsEntries entries_{};
    RecentEntriesColumns columns_{{
        {"CALL/ID", 7},
        {"FL", 3},
        {"MCP", 3},
        {"OAT", 4},
        {"WIND", 6},
        {"AG", 2},
    }};
    EhsEntriesView recent_entries_view_{columns_, entries_};
    EhsDetailView detail_view_{nav_};
    EhsWxProfileView wx_view_{nav_};

    LNAGainField field_lna{{UI_POS_X(0), UI_POS_Y(0)}};
    VGAGainField field_vga{{UI_POS_X(4), UI_POS_Y(0)}};
    RFAmpField field_rf_amp{{UI_POS_X(8), UI_POS_Y(0)}};
    RSSI rssi{{UI_POS_X(11), 4, UI_POS_WIDTH_REMAINING(14), 8}};
    ActivityDot status_frame{
        {UI_POS_X_RIGHT(2) + 2, 3, 2, 2},
        Theme::getInstance()->fg_light->foreground};
    ActivityDot status_ehs{
        {UI_POS_X_RIGHT(2) + 2, 9, 2, 2},
        Theme::getInstance()->fg_cyan->foreground};

    Text text_stats{{UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(20), UI_POS_HEIGHT(1)}, ""};
    Text lbl_mv{{UI_POS_X(20), UI_POS_Y(1), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)}, "MV:"};
    NumberField field_magvar{
        {UI_POS_X(23), UI_POS_Y(1)},
        3,
        {-30, 30},
        1,
        ' '};

    OptionsField field_sort{
        {UI_POS_X(0), UI_POS_Y(2)},
        4,
        {
            {"EHS", 0},
            {"ALT", 1},
            {"AGE", 2},
        }};
    Button button_wx{
        {UI_POS_X(5), UI_POS_Y(2), UI_POS_WIDTH(8), UI_POS_HEIGHT(1)},
        "WX Prof"};
    Button button_log{
        {UI_POS_X(14), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X_RIGHT(6), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Clear"};

    MessageHandlerRegistration message_handler_frame{
        Message::ID::ADSBFrame,
        [this](Message* const p) {
            on_frame(static_cast<const ADSBFrameMessage*>(p));
        }};
};

}  // namespace ui::external_app::ehs_rx

#endif
