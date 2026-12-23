#ifndef __UI_UMTS_RX_HPP__
#define __UI_UMTS_RX_HPP__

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
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"
#include "umts_defs.hpp"

namespace ui::external_app::umts_rx {

struct UmtsCellEntry {
    using Key = uint32_t;
    static constexpr Key invalid_key = 0xFFFFFFFFu;

    Key entry_key{0u};
    umts::Band band{umts::Band::B1_2100};
    uint16_t uarfcn{10562u};
    umts::CellInfo info{};
    uint16_t age_sec{0u};
    uint16_t hits{0u};

    UmtsCellEntry()
        : UmtsCellEntry{0u} {}

    explicit UmtsCellEntry(Key k)
        : entry_key{k} {}

    Key key() const {
        return entry_key;
    }

    static constexpr Key make_key(uint16_t uarfcn, uint16_t psc) {
        return (static_cast<uint32_t>(uarfcn) << 10) | (static_cast<uint32_t>(psc) & 0x3FFu);
    }
};

using UmtsCellEntries = RecentEntries<UmtsCellEntry>;
using UmtsCellEntriesView = RecentEntriesView<UmtsCellEntries>;

class UmtsSignalBar : public Widget {
   public:
    explicit UmtsSignalBar(Rect parent_rect)
        : Widget{parent_rect} {}

    void set_rssi(int8_t dbm);
    void reset_peak();
    void paint(Painter& painter) override;

   private:
    int8_t rssi_dbm_{-120};
    int8_t peak_dbm_{-120};
    uint8_t peak_hold_{0u};
};

class UmtsCellDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(void)> on_unlock{};
    std::function<void(const UmtsCellEntry&)> on_log_entry{};

    explicit UmtsCellDetailView(NavigationView& nav);
    UmtsCellDetailView(const UmtsCellDetailView&) = delete;
    UmtsCellDetailView& operator=(const UmtsCellDetailView&) = delete;

    void set_entry(const UmtsCellEntry& entry, bool reset_live);
    void update_telemetry(const UmtsTelemetryMessage& msg);
    const UmtsCellEntry& entry() const { return entry_; }

    void focus() override;

   private:
    void refresh_cell_fields();
    void refresh_live_fields(bool force);

    NavigationView& nav_;
    UmtsCellEntry entry_{};
    umts::SyncState live_sync_{umts::SyncState::Searching};
    uint16_t live_sfn_{0u};
    int16_t live_cfo_hz_{0};
    int16_t live_rscp_dbm_{-140};
    int8_t live_ecio_db_{-24};
    int8_t live_rssi_dbm_{-120};
    int8_t live_snr_db_{0};
    uint8_t telem_div_{0u};

    umts::SyncState shown_sync_{umts::SyncState::Searching};
    uint16_t shown_sfn_{0xFFFFu};
    int16_t shown_cfo_hz_{32767};
    int16_t shown_rscp_dbm_{32767};
    int8_t shown_ecio_db_{127};
    int8_t shown_rssi_dbm_{127};
    int8_t shown_snr_db_{127};

    Text text_hdr{{UI_POS_X(0), 0, UI_POS_MAXWIDTH, 16}, ""};
    Text text_freq{{UI_POS_X(0), 16, UI_POS_MAXWIDTH, 16}, ""};
    Text text_psc{{UI_POS_X(0), 32, UI_POS_MAXWIDTH, 16}, ""};
    Text text_plmn{{UI_POS_X(0), 48, UI_POS_MAXWIDTH, 16}, ""};
    Text text_lac{{UI_POS_X(0), 64, UI_POS_MAXWIDTH, 16}, ""};
    Text text_cid{{UI_POS_X(0), 80, UI_POS_MAXWIDTH, 16}, ""};
    Text text_sfn{{UI_POS_X(0), 96, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rscp{{UI_POS_X(0), 112, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rssi{{UI_POS_X(0), 128, UI_POS_MAXWIDTH, 16}, ""};
    Text text_cfo{{UI_POS_X(0), 144, UI_POS_MAXWIDTH, 16}, ""};

    UmtsSignalBar signal_bar{
        {UI_POS_X(0), 166, UI_POS_MAXWIDTH, 14}};

    Text text_info{{UI_POS_X(0), 188, UI_POS_MAXWIDTH, 16}, "WCDMA: PSCH/SSCH/CPICH/BCH"};

    Button button_log{
        {UI_POS_X(0), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(9), 28},
        "Log CSV"};

    Button button_unlock{
        {UI_POS_X_CENTER(10), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(10), 28},
        "Scan"};

    Button button_back{
        {UI_POS_X_RIGHT(9), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(9), 28},
        "Back"};
};

class UmtsRxView : public View {
   public:
    explicit UmtsRxView(NavigationView& nav);
    ~UmtsRxView();

    UmtsRxView(const UmtsRxView&) = delete;
    UmtsRxView& operator=(const UmtsRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "3G UMTS Scan"; }

   private:
    static constexpr size_t kMaxCells = 32u;
    static constexpr Dim kHeaderHeight = 4 * 16;

    void configure_baseband(bool reset_sync);
    void tune_channel(umts::Band band, uint16_t uarfcn);
    void update_freq_and_uarfcn_display();
    void update_status_bar();
    void advance_scan_channel();
    void reset_scan_cursor();
    void sort_entries();
    void log_cell_csv(const UmtsCellEntry& entry);

    void on_cell_message(const umts::CellInfo& info);
    void on_telemetry_message(const UmtsTelemetryMessage& msg);
    void on_tick_second();
    void on_show_list();
    void on_show_detail(const UmtsCellEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        2112400000ULL,
        umts::kBw,
        umts::kFs,
        ReceiverModel::Mode::SpectrumAnalysis};

    uint8_t band_idx_{0u};
    uint8_t step_idx_{0u};
    uint8_t sort_idx_{0u};
    bool logging_enabled_{false};
    int8_t squelch_dbm_{-112};

    app_settings::SettingsManager settings_{
        "rx_umts",
        app_settings::Mode::RX,
        {
            {"band"sv, &band_idx_},
            {"step"sv, &step_idx_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    bool scanning_{true};
    bool locked_detail_{false};
    bool syncing_fields_{false};
    bool header_written_{false};
    bool got_cell_on_ch_{false};
    bool got_mib_on_ch_{false};

    umts::Band current_band_{umts::Band::B1_2100};
    uint16_t current_uarfcn_{10562u};
    uint16_t tune_gen_{0u};
    uint8_t scan_band_pos_{0u};
    uint16_t dwell_ms_{0u};
    uint16_t empty_ms_{0u};

    umts::SyncState live_sync_{umts::SyncState::Searching};
    int8_t live_rssi_dbm_{-120};
    bool live_signal_{false};
    uint16_t live_psc_{0u};
    char last_status_buf_[28]{};
    SignalToken signal_token_tick_second_{};

    UmtsCellEntries entries_{};
    RecentEntriesColumns columns_{{
        {"UARFC", 5},
        {"PSC", 3},
        {"PLMN", 6},
        {"LAC", 4},
        {"RSCP", 4},
        {"AG", 3},
    }};
    UmtsCellEntriesView recent_entries_view{columns_, entries_};
    UmtsCellDetailView detail_view{nav_};

    Button button_scan{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
        "Stop"};

    OptionsField field_band{
        {UI_POS_X(6), UI_POS_Y(0)},
        4,
        {
            {"B1", 0},
            {"B8", 1},
            {"B2", 2},
            {"B5", 3},
            {"B4", 4},
            {"ALL", 5},
        }};

    RFAmpField field_rf_amp{
        {UI_POS_X(11), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(13), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(16), UI_POS_Y(0)}};

    Text label_sq{
        {UI_POS_X(20), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "SQ"};
    NumberField field_squelch{
        {UI_POS_X(22), UI_POS_Y(0)},
        4,
        {-120, -40},
        5,
        ' '};

    Text label_ch{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(1), UI_POS_HEIGHT(1)},
        "U"};
    NumberField field_uarfcn{
        {UI_POS_X(1), UI_POS_Y(1)},
        5,
        {1537, 10838},
        1,
        ' '};
    RxFrequencyField field_freq{
        {UI_POS_X(7), UI_POS_Y(1)},
        nav_};
    Text text_ul{
        {UI_POS_X(18), UI_POS_Y(1), UI_POS_WIDTH_REMAINING(18), UI_POS_HEIGHT(1)},
        ""};

    OptionsField field_sort{
        {UI_POS_X(0), UI_POS_Y(2)},
        4,
        {
            {"Age", 0},
            {"RSCP", 1},
            {"CH", 2},
        }};
    OptionsField field_step{
        {UI_POS_X(6), UI_POS_Y(2)},
        4,
        {
            {"0.2M", 0},
            {"1.0M", 1},
            {"5.0M", 2},
        }};
    Button button_log{
        {UI_POS_X(12), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X(19), UI_POS_Y(2), UI_POS_WIDTH(7), UI_POS_HEIGHT(1)},
        "Clear"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(3), UI_POS_WIDTH(22), UI_POS_HEIGHT(1)},
        ""};
    UmtsSignalBar status_bar{
        {UI_POS_X(22), UI_POS_Y(3) + 3, UI_POS_WIDTH_REMAINING(22), 10}};

    MessageHandlerRegistration message_handler_cell{
        Message::ID::UmtsCell,
        [this](const Message* const p) {
            const auto& msg = *reinterpret_cast<const UmtsCellMessage*>(p);
            if (msg.tune_gen == this->tune_gen_) {
                this->on_cell_message(msg.info);
            }
        }};

    MessageHandlerRegistration message_handler_telemetry{
        Message::ID::UmtsTelemetry,
        [this](const Message* const p) {
            const auto& msg = *reinterpret_cast<const UmtsTelemetryMessage*>(p);
            if (msg.tune_gen == this->tune_gen_) {
                this->on_telemetry_message(msg);
            }
        }};
};

}  // namespace ui::external_app::umts_rx

#endif
