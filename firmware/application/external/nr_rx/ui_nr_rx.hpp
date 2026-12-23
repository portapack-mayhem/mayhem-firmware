#ifndef __UI_NR_RX_HPP__
#define __UI_NR_RX_HPP__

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
#include "nr_defs.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::nr_rx {

struct NrCellEntry {
    using Key = uint32_t;
    static constexpr Key invalid_key = 0xFFFFFFFFu;

    Key entry_key{0u};
    nr::Band band{nr::Band::N78};
    uint16_t gscn{7847u};
    nr::CellInfo info{};
    uint16_t age_sec{0u};
    uint16_t hits{0u};

    NrCellEntry()
        : NrCellEntry{0u} {}

    explicit NrCellEntry(Key k)
        : entry_key{k} {}

    Key key() const {
        return entry_key;
    }

    static constexpr Key make_key(uint16_t gscn, uint16_t pci) {
        return (static_cast<uint32_t>(gscn) << 10) | (static_cast<uint32_t>(pci) & 0x3FFu);
    }
};

using NrCellEntries = RecentEntries<NrCellEntry>;
using NrCellEntriesView = RecentEntriesView<NrCellEntries>;

class NrSignalBar : public Widget {
   public:
    explicit NrSignalBar(Rect parent_rect)
        : Widget{parent_rect} {}

    void set_rssi(int8_t dbm);
    void reset_peak();
    void paint(Painter& painter) override;

   private:
    int8_t rssi_dbm_{-120};
    int8_t peak_dbm_{-120};
    uint8_t peak_hold_{0u};
};

class NrCellDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(void)> on_unlock{};
    std::function<void(const NrCellEntry&)> on_log_entry{};

    explicit NrCellDetailView(NavigationView& nav);
    NrCellDetailView(const NrCellDetailView&) = delete;
    NrCellDetailView& operator=(const NrCellDetailView&) = delete;

    void set_entry(const NrCellEntry& entry, bool reset_live);
    void update_telemetry(const NrTelemetryMessage& msg);
    const NrCellEntry& entry() const { return entry_; }

    void focus() override;

   private:
    void refresh_cell_fields();
    void refresh_live_fields(bool force);

    NavigationView& nav_;
    NrCellEntry entry_{};
    nr::SyncState live_sync_{nr::SyncState::Searching};
    uint16_t live_sfn_{0u};
    int16_t live_cfo_hz_{0};
    int16_t live_rsrp_dbm_{-140};
    int8_t live_rssi_dbm_{-120};
    int8_t live_rsrq_db_{-20};
    int8_t live_snr_db_{0};
    uint8_t live_ssb_idx_{0u};
    uint8_t telem_div_{0u};

    nr::SyncState shown_sync_{nr::SyncState::Searching};
    uint16_t shown_sfn_{0xFFFFu};
    int16_t shown_cfo_hz_{32767};
    int16_t shown_rsrp_dbm_{32767};
    int8_t shown_rssi_dbm_{127};
    int8_t shown_rsrq_db_{127};
    int8_t shown_snr_db_{127};

    Text text_hdr{{UI_POS_X(0), 0, UI_POS_MAXWIDTH, 16}, ""};
    Text text_freq{{UI_POS_X(0), 16, UI_POS_MAXWIDTH, 16}, ""};
    Text text_pci{{UI_POS_X(0), 32, UI_POS_MAXWIDTH, 16}, ""};
    Text text_scs{{UI_POS_X(0), 48, UI_POS_MAXWIDTH, 16}, ""};
    Text text_kssb{{UI_POS_X(0), 64, UI_POS_MAXWIDTH, 16}, ""};
    Text text_coreset{{UI_POS_X(0), 80, UI_POS_MAXWIDTH, 16}, ""};
    Text text_access{{UI_POS_X(0), 96, UI_POS_MAXWIDTH, 16}, ""};
    Text text_sfn{{UI_POS_X(0), 112, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rsrp{{UI_POS_X(0), 128, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rsrq{{UI_POS_X(0), 144, UI_POS_MAXWIDTH, 16}, ""};
    Text text_cfo{{UI_POS_X(0), 160, UI_POS_MAXWIDTH, 16}, ""};

    NrSignalBar signal_bar{
        {UI_POS_X(0), 182, UI_POS_MAXWIDTH, 14}};

    Text text_info{{UI_POS_X(0), 204, UI_POS_MAXWIDTH, 16}, "SSB: PSS/SSS/DMRS/Polar-MIB"};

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

class NrRxView : public View {
   public:
    explicit NrRxView(NavigationView& nav);
    ~NrRxView();

    NrRxView(const NrRxView&) = delete;
    NrRxView& operator=(const NrRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "5G NR Scan"; }

   private:
    static constexpr size_t kMaxCells = 32u;
    static constexpr Dim kHeaderHeight = 4 * 16;

    uint8_t effective_scs_khz(nr::Band b) const;
    void apply_scs_rf(uint8_t scs_khz);
    void configure_baseband(bool reset_sync);
    void tune_channel(nr::Band band, uint16_t gscn);
    void update_freq_and_arfcn_display();
    void update_status_bar();
    void advance_scan_channel();
    void reset_scan_cursor();
    void sort_entries();
    void log_cell_csv(const NrCellEntry& entry);

    void on_cell_message(const nr::CellInfo& info);
    void on_telemetry_message(const NrTelemetryMessage& msg);
    void on_tick_second();
    void set_list_hidden(bool hide);
    void on_show_list();
    void on_show_detail(const NrCellEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        3501120000ULL,
        nr::kBw30k,
        nr::kFs30k,
        ReceiverModel::Mode::SpectrumAnalysis};

    uint8_t mode_idx_{0u};
    uint8_t band_idx_{0u};
    int8_t squelch_dbm_{-112};
    uint8_t scs_mode_idx_{0u};
    uint8_t sort_idx_{0u};
    bool logging_enabled_{false};

    app_settings::SettingsManager settings_{
        "rx_nr",
        app_settings::Mode::RX,
        {
            {"mode"sv, &mode_idx_},
            {"band"sv, &band_idx_},
            {"scs"sv, &scs_mode_idx_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    bool scanning_{false};
    bool locked_detail_{false};
    bool syncing_fields_{false};
    bool current_got_mib_{false};
    uint16_t scan_ticks_{0u};
    uint16_t tune_gen_{0u};
    uint8_t active_scs_khz_{30u};

    nr::Band active_band_{nr::Band::N78};
    uint16_t active_gscn_{7711u};
    nr::Band scan_sub_band_{nr::Band::N78};
    uint16_t scan_gscn_{7711u};

    nr::SyncState last_sync_{nr::SyncState::Searching};
    int16_t last_rsrp_dbm_{-140};
    int8_t last_rssi_dbm_{-120};
    int16_t last_cfo_hz_{0};
    uint16_t last_pci_{0u};
    char last_status_buf_[28]{};

    NrCellEntries recent_{};
    RecentEntriesColumns columns_{{
        {"GSCN", 4},
        {"PCI", 4},
        {"SC", 3},
        {"SS", 2},
        {"RSRP", 4},
        {"RQ", 3},
        {"AG", 3},
    }};
    NrCellEntriesView recent_entries_view_{columns_, recent_};
    NrCellDetailView detail_view_{nav_};

    OptionsField field_mode{
        {UI_POS_X(0), UI_POS_Y(0)},
        4,
        {{"Scan", 0}, {"Man", 1}}};

    OptionsField field_band{
        {UI_POS_X(5), UI_POS_Y(0)},
        4,
        {
            {"n78", 0},
            {"n28", 1},
            {"n1", 2},
            {"n3", 3},
            {"n7", 4},
            {"n8", 5},
            {"n20", 6},
            {"n41", 7},
            {"n77", 8},
            {"n71", 9},
            {"n2", 10},
            {"n5", 11},
            {"n66", 12},
            {"n40", 13},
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
        {-118, -40},
        5,
        ' '};

    Text label_ch{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(1), UI_POS_HEIGHT(1)},
        "G"};
    NumberField field_gscn{
        {UI_POS_X(1), UI_POS_Y(1)},
        5,
        {2, 22255},
        1,
        ' '};
    RxFrequencyField field_freq{
        {UI_POS_X(7), UI_POS_Y(1)},
        nav_};
    Text text_arfcn{
        {UI_POS_X(18), UI_POS_Y(1), UI_POS_WIDTH_REMAINING(18), UI_POS_HEIGHT(1)},
        ""};

    Button button_scan{
        {UI_POS_X(0), UI_POS_Y(2), UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
        "Scan"};
    OptionsField field_sort{
        {UI_POS_X(6), UI_POS_Y(2)},
        4,
        {{"Age", 0}, {"RSRP", 1}, {"CH", 2}}};
    OptionsField field_scs{
        {UI_POS_X(11), UI_POS_Y(2)},
        4,
        {{"Auto", 0}, {"15k", 1}, {"30k", 2}}};
    Button button_log{
        {UI_POS_X(16), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X(23), UI_POS_Y(2), UI_POS_WIDTH(7), UI_POS_HEIGHT(1)},
        "Clear"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(3), UI_POS_WIDTH(22), UI_POS_HEIGHT(1)},
        ""};
    NrSignalBar status_bar{
        {UI_POS_X(22), UI_POS_Y(3) + 3, UI_POS_WIDTH_REMAINING(22), 10}};

    SignalToken signal_token_tick_second_{};

    MessageHandlerRegistration msg_handler_cell_{
        Message::ID::NrCell,
        [this](Message* const p) {
            const auto msg = static_cast<const NrCellMessage*>(p);
            if (msg->tune_gen == this->tune_gen_) {
                this->on_cell_message(msg->info);
            }
        }};

    MessageHandlerRegistration msg_handler_telemetry_{
        Message::ID::NrTelemetry,
        [this](Message* const p) {
            const auto msg = static_cast<const NrTelemetryMessage*>(p);
            if (msg->tune_gen == this->tune_gen_) {
                this->on_telemetry_message(*msg);
            }
        }};
};

}  // namespace ui::external_app::nr_rx

#endif
