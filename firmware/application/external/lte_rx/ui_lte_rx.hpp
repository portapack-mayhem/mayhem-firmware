#ifndef __UI_LTE_RX_HPP__
#define __UI_LTE_RX_HPP__

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "event_m0.hpp"
#include "file.hpp"
#include "file_path.hpp"
#include "lte_defs.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::lte_rx {

struct LteCellEntry {
    using Key = uint32_t;
    static constexpr Key invalid_key = 0xFFFFFFFFu;

    Key entry_key{0u};
    lte::Band band{lte::Band::B20};
    uint32_t earfcn{6150u};
    lte::CellInfo info{};
    uint16_t age_sec{0u};
    uint16_t hits{0u};

    LteCellEntry()
        : LteCellEntry{0u} {}

    explicit LteCellEntry(Key k)
        : entry_key{k} {}

    Key key() const {
        return entry_key;
    }

    static constexpr Key make_key(uint32_t earfcn, uint16_t pci) {
        return ((earfcn & 0xFFFFFu) << 10) | (pci & 0x3FFu);
    }
};

using LteCellEntries = RecentEntries<LteCellEntry>;
using LteCellEntriesView = RecentEntriesView<LteCellEntries>;

class LteSignalBar : public Widget {
   public:
    explicit LteSignalBar(Rect parent_rect)
        : Widget{parent_rect} {}

    void set_rssi(int8_t dbm);
    void reset_peak();
    void paint(Painter& painter) override;

   private:
    int8_t rssi_dbm_{-120};
    int8_t peak_dbm_{-120};
    uint8_t peak_hold_{0u};
};

class LteCellDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(void)> on_unlock{};
    std::function<void(const LteCellEntry&)> on_log_entry{};

    explicit LteCellDetailView(NavigationView& nav);
    LteCellDetailView(const LteCellDetailView&) = delete;
    LteCellDetailView& operator=(const LteCellDetailView&) = delete;

    void set_entry(const LteCellEntry& entry, bool reset_live);
    void update_telemetry(const LteTelemetryMessage& msg);
    const LteCellEntry& entry() const { return entry_; }

    void focus() override;

   private:
    void refresh_cell_fields();
    void refresh_live_fields(bool force);

    NavigationView& nav_;
    LteCellEntry entry_{};
    lte::SyncState live_sync_{lte::SyncState::Searching};
    uint16_t live_sfn_{0u};
    int16_t live_cfo_hz_{0};
    int16_t live_rsrp_dbm_{-140};
    int8_t live_rssi_dbm_{-120};
    int8_t live_rsrq_db_{-20};
    int8_t live_snr_db_{0};
    uint8_t telem_div_{0u};

    lte::SyncState shown_sync_{lte::SyncState::Searching};
    uint16_t shown_sfn_{0xFFFFu};
    int16_t shown_cfo_hz_{32767};
    int16_t shown_rsrp_dbm_{32767};
    int8_t shown_rssi_dbm_{127};
    int8_t shown_rsrq_db_{127};
    int8_t shown_snr_db_{127};

    Text text_hdr{{UI_POS_X(0), 0, UI_POS_MAXWIDTH, 16}, ""};
    Text text_freq{{UI_POS_X(0), 16, UI_POS_MAXWIDTH, 16}, ""};
    Text text_pci{{UI_POS_X(0), 32, UI_POS_MAXWIDTH, 16}, ""};
    Text text_mode{{UI_POS_X(0), 48, UI_POS_MAXWIDTH, 16}, ""};
    Text text_bw{{UI_POS_X(0), 64, UI_POS_MAXWIDTH, 16}, ""};
    Text text_phich{{UI_POS_X(0), 80, UI_POS_MAXWIDTH, 16}, ""};
    Text text_sfn{{UI_POS_X(0), 96, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rsrp{{UI_POS_X(0), 112, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rsrq{{UI_POS_X(0), 128, UI_POS_MAXWIDTH, 16}, ""};
    Text text_cfo{{UI_POS_X(0), 144, UI_POS_MAXWIDTH, 16}, ""};

    LteSignalBar signal_bar{
        {UI_POS_X(0), 166, UI_POS_MAXWIDTH, 14}};

    Text text_hits{{UI_POS_X(0), 188, UI_POS_MAXWIDTH, 16}, ""};
    Text text_info{{UI_POS_X(0), 208, UI_POS_MAXWIDTH, 16}, "PSS/SSS/CRS/PBCH-MIB RX"};

    Button button_log{
        {UI_POS_X(0), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(9), 28},
        "Log CSV"};

    Button button_unlock{
        {UI_POS_X_CENTER(10), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(10), 28},
        "Unlock"};

    Button button_back{
        {UI_POS_X_RIGHT(9), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(9), 28},
        "Back"};
};

class LteRxView : public View {
   public:
    explicit LteRxView(NavigationView& nav);
    ~LteRxView();

    LteRxView(const LteRxView&) = delete;
    LteRxView& operator=(const LteRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "LTE Scan"; }

   private:
    static constexpr size_t kMaxCells = 32u;
    static constexpr Dim kHeaderHeight = 4 * 16;

    void configure_baseband(bool reset_sync);
    void tune_channel(lte::Band band, uint32_t earfcn);
    void update_freq_and_ul_display();
    void update_status_bar();
    void advance_scan_channel();
    void reset_scan_cursor();
    void sort_entries();
    void log_cell_csv(const LteCellEntry& entry);

    void on_cell_message(const lte::CellInfo& info);
    void on_telemetry_message(const LteTelemetryMessage& msg);
    void on_tick_second();
    void on_show_list();
    void on_show_detail(const LteCellEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        791000000u,
        lte::kBasebandBw,
        lte::kBasebandFs,
        ReceiverModel::Mode::SpectrumAnalysis};

    uint8_t mode_idx_{0u};
    uint8_t band_idx_{4u};
    int8_t squelch_dbm_{-108};
    uint8_t step_idx_{1u};
    uint8_t sort_idx_{0u};
    bool logging_enabled_{false};

    app_settings::SettingsManager settings_{
        "rx_lte",
        app_settings::Mode::RX,
        {
            {"mode"sv, &mode_idx_},
            {"band"sv, &band_idx_},
            {"step"sv, &step_idx_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    bool scanning_{false};
    bool locked_detail_{false};
    bool syncing_fields_{false};
    bool current_got_mib_{false};
    uint16_t scan_ticks_{0u};
    uint16_t tune_gen_{0u};

    lte::Band active_band_{lte::Band::B20};
    uint32_t active_earfcn_{6150u};
    lte::Band scan_sub_band_{lte::Band::B20};
    uint32_t scan_earfcn_{6150u};

    lte::SyncState last_sync_{lte::SyncState::Searching};
    int16_t last_rsrp_dbm_{-140};
    int8_t last_rssi_dbm_{-120};
    int16_t last_cfo_hz_{0};
    uint16_t last_pci_{0u};
    char last_status_buf_[28]{};

    LteCellEntries recent_{};
    RecentEntriesColumns columns_{{
        {"EARFC", 5},
        {"PCI", 3},
        {"BW", 3},
        {"TX", 2},
        {"RSRP", 4},
        {"RQ", 3},
        {"AG", 3},
    }};
    LteCellEntriesView recent_entries_view_{columns_, recent_};
    LteCellDetailView detail_view_{nav_};

    OptionsField field_mode{
        {UI_POS_X(0), UI_POS_Y(0)},
        4,
        {{"Scan", 0}, {"Man", 1}}};

    OptionsField field_band{
        {UI_POS_X(5), UI_POS_Y(0)},
        4,
        {
            {"B1", 0},
            {"B3", 1},
            {"B7", 2},
            {"B8", 3},
            {"B20", 4},
            {"B28", 5},
            {"B2", 6},
            {"B4", 7},
            {"B5", 8},
            {"B12", 9},
            {"B13", 10},
            {"B38", 11},
            {"B40", 12},
            {"B41", 13},
            {"ALL", 14},
        }};

    RFAmpField field_rf_amp{
        {UI_POS_X(10), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(12), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(15), UI_POS_Y(0)}};

    Text label_sq{
        {UI_POS_X(18), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "SQ"};
    NumberField field_squelch{
        {UI_POS_X(20), UI_POS_Y(0)},
        4,
        {-115, -40},
        5,
        ' '};

    Text label_ch{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(1), UI_POS_HEIGHT(1)},
        "E"};
    NumberField field_earfcn{
        {UI_POS_X(1), UI_POS_Y(1)},
        5,
        {0, 41589},
        1,
        ' '};
    RxFrequencyField field_freq{
        {UI_POS_X(7), UI_POS_Y(1)},
        nav_};
    Text text_ul{
        {UI_POS_X(18), UI_POS_Y(1), UI_POS_WIDTH_REMAINING(18), UI_POS_HEIGHT(1)},
        ""};

    Button button_scan{
        {UI_POS_X(0), UI_POS_Y(2), UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
        "Scan"};
    OptionsField field_sort{
        {UI_POS_X(6), UI_POS_Y(2)},
        4,
        {{"Age", 0}, {"RSRP", 1}, {"CH", 2}}};
    OptionsField field_step{
        {UI_POS_X(11), UI_POS_Y(2)},
        4,
        {{"0.1M", 1}, {"0.2M", 2}, {"0.5M", 5}, {"1.0M", 10}}};
    Button button_log{
        {UI_POS_X(16), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X(23), UI_POS_Y(2), UI_POS_WIDTH(7), UI_POS_HEIGHT(1)},
        "Clear"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(3), UI_POS_WIDTH(22), UI_POS_HEIGHT(1)},
        ""};
    LteSignalBar status_bar{
        {UI_POS_X(22), UI_POS_Y(3) + 3, UI_POS_WIDTH_REMAINING(22), 10}};

    SignalToken signal_token_tick_second_{};

    MessageHandlerRegistration msg_handler_cell_{
        Message::ID::LteCell,
        [this](Message* const p) {
            const auto msg = static_cast<const LteCellMessage*>(p);
            if (msg->tune_gen == this->tune_gen_) {
                this->on_cell_message(msg->info);
            }
        }};

    MessageHandlerRegistration msg_handler_telemetry_{
        Message::ID::LteTelemetry,
        [this](Message* const p) {
            const auto msg = static_cast<const LteTelemetryMessage*>(p);
            if (msg->tune_gen == this->tune_gen_) {
                this->on_telemetry_message(*msg);
            }
        }};
};

}  // namespace ui::external_app::lte_rx

#endif
