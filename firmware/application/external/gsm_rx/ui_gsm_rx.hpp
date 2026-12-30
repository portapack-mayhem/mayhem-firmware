#ifndef __UI_GSM_RX_HPP__
#define __UI_GSM_RX_HPP__

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "event_m0.hpp"
#include "file.hpp"
#include "file_path.hpp"
#include "gsm_defs.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::gsm_rx {

struct GsmCellEntry {
    using Key = uint32_t;
    static constexpr Key invalid_key = 0xFFFFFFFFu;

    Key entry_key{0u};
    gsm::Band band{gsm::Band::EGSM900};
    uint16_t arfcn{0u};
    gsm::CellInfo info{};
    uint16_t neighbors[gsm::kMaxNeighbors]{};
    uint8_t neighbor_count{0u};
    uint16_t age_sec{0u};
    uint16_t hits{0u};
    bool from_neighbor{false};

    GsmCellEntry()
        : GsmCellEntry{0u} {}

    explicit GsmCellEntry(Key k)
        : entry_key{k},
          band{static_cast<gsm::Band>((k >> 16) & 0xFFu)},
          arfcn{static_cast<uint16_t>(k & 0xFFFFu)} {}

    Key key() const {
        return entry_key;
    }

    static constexpr Key make_key(gsm::Band b, uint16_t ch) {
        return (static_cast<uint32_t>(b) << 16) | static_cast<uint32_t>(ch);
    }
};

using GsmCellEntries = RecentEntries<GsmCellEntry>;
using GsmCellEntriesView = RecentEntriesView<GsmCellEntries>;

class GsmSignalBar : public Widget {
   public:
    explicit GsmSignalBar(Rect parent_rect)
        : Widget{parent_rect} {}

    void set_rssi(int8_t dbm);
    void reset_peak();
    void paint(Painter& painter) override;

   private:
    int8_t rssi_dbm_{-120};
    int8_t peak_dbm_{-120};
    uint8_t peak_hold_{0u};
};

class GsmCellDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(void)> on_unlock{};
    std::function<void(gsm::Band, uint16_t)> on_tune_neighbor{};
    std::function<void(const GsmCellEntry&)> on_log_entry{};

    explicit GsmCellDetailView(NavigationView& nav);
    GsmCellDetailView(const GsmCellDetailView&) = delete;
    GsmCellDetailView& operator=(const GsmCellDetailView&) = delete;

    void set_entry(const GsmCellEntry& entry, bool reset_live);
    void update_telemetry(const GsmTelemetryMessage& msg);
    const GsmCellEntry& entry() const { return entry_; }

    void focus() override;

   private:
    void refresh_cell_fields();
    void refresh_live_fields(bool force);
    void rebuild_neighbor_options();

    NavigationView& nav_;
    GsmCellEntry entry_{};
    gsm::SyncState live_sync_{gsm::SyncState::Searching};
    uint32_t live_fn_{0u};
    int16_t live_cfo_hz_{0};
    int8_t live_rssi_dbm_{-120};
    int8_t live_snr_db_{0};
    uint8_t live_bsic_{0u};
    uint8_t prev_nb_count_{0xFFu};
    uint8_t telem_div_{0u};

    gsm::SyncState shown_sync_{gsm::SyncState::Searching};
    uint32_t shown_fn_{0xFFFFFFFFu};
    int16_t shown_cfo_hz_{32767};
    int8_t shown_rssi_dbm_{127};
    int8_t shown_snr_db_{127};
    uint8_t shown_bsic_{0xFFu};

    Text text_hdr{{UI_POS_X(0), 0, UI_POS_MAXWIDTH, 16}, ""};
    Text text_freq{{UI_POS_X(0), 16, UI_POS_MAXWIDTH, 16}, ""};
    Text text_plmn{{UI_POS_X(0), 32, UI_POS_MAXWIDTH, 16}, ""};
    Text text_lac{{UI_POS_X(0), 48, UI_POS_MAXWIDTH, 16}, ""};
    Text text_cid{{UI_POS_X(0), 64, UI_POS_MAXWIDTH, 16}, ""};
    Text text_bsic{{UI_POS_X(0), 80, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rf{{UI_POS_X(0), 96, UI_POS_MAXWIDTH, 16}, ""};
    Text text_cfo{{UI_POS_X(0), 112, UI_POS_MAXWIDTH, 16}, ""};
    Text text_params{{UI_POS_X(0), 128, UI_POS_MAXWIDTH, 16}, ""};
    Text text_flags{{UI_POS_X(0), 144, UI_POS_MAXWIDTH, 16}, ""};

    GsmSignalBar signal_bar{
        {UI_POS_X(0), 162, UI_POS_MAXWIDTH, 12}};

    Text text_nb_hdr{{UI_POS_X(0), 176, UI_POS_MAXWIDTH, 16}, ""};
    Text text_nb1{{UI_POS_X(0), 192, UI_POS_MAXWIDTH, 16}, ""};
    Text text_nb2{{UI_POS_X(0), 208, UI_POS_MAXWIDTH, 16}, ""};

    Text label_nb{
        {UI_POS_X(0), UI_POS_Y_BOTTOM(6) + 4, UI_POS_WIDTH(8), UI_POS_HEIGHT(1)},
        "Jump NB:"};

    OptionsField field_nb{
        {UI_POS_X(9), UI_POS_Y_BOTTOM(6) + 4},
        6,
        {{"None", -1}}};

    Button button_tune_nb{
        {UI_POS_X(16), UI_POS_Y_BOTTOM(6) + 2, UI_POS_WIDTH(6), 20},
        "Tune"};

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

class GsmRxView : public View {
   public:
    explicit GsmRxView(NavigationView& nav);
    ~GsmRxView();

    GsmRxView(const GsmRxView&) = delete;
    GsmRxView& operator=(const GsmRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "GSM Scan"; }

   private:
    struct NeighborTarget {
        gsm::Band band{gsm::Band::EGSM900};
        uint16_t arfcn{0u};
        bool queued{false};
        bool visited{false};
    };

    static constexpr size_t kMaxNeighborQueue = 32u;
    static constexpr size_t kMaxCells = 32u;
    static constexpr Dim kHeaderHeight = 4 * 16;

    void configure_baseband(bool reset_sync);
    void tune_channel(gsm::Band band, uint16_t arfcn, bool from_neighbor = false);
    void update_freq_and_ul_display();
    void update_status_bar();
    void advance_scan_channel();
    void enqueue_neighbor(gsm::Band band, uint16_t arfcn);
    bool pop_next_neighbor(gsm::Band& out_band, uint16_t& out_arfcn);
    void step_band_arfcn(gsm::Band& band, uint16_t& arfcn);
    void reset_scan_cursor();
    void sort_entries();
    void log_cell_csv(const GsmCellEntry& entry);

    void on_cell_message(const gsm::CellInfo& info);
    void on_neighbor_message(const gsm::NeighborList& neighbors);
    void on_telemetry_message(const GsmTelemetryMessage& msg);
    void on_tick_second();
    void on_show_list();
    void on_show_detail(const GsmCellEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        935000000u,
        gsm::kBasebandBw,
        gsm::kBasebandFs,
        ReceiverModel::Mode::Capture};

    uint8_t mode_idx_{0u};
    uint8_t band_idx_{0u};
    int8_t squelch_dbm_{-108};
    uint8_t dwell_sec_{3u};
    uint8_t sort_idx_{0u};
    bool logging_enabled_{false};

    app_settings::SettingsManager settings_{
        "rx_gsm",
        app_settings::Mode::RX,
        {
            {"mode"sv, &mode_idx_},
            {"band"sv, &band_idx_},
            {"dwell"sv, &dwell_sec_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    bool scanning_{false};
    bool locked_detail_{false};
    bool syncing_fields_{false};
    bool current_from_neighbor_{false};
    bool current_got_si34_{false};
    bool current_got_si2_{false};
    uint16_t scan_ticks_{0u};
    uint16_t tune_gen_{0u};

    gsm::Band active_band_{gsm::Band::EGSM900};
    uint16_t active_arfcn_{0u};
    gsm::Band scan_sub_band_{gsm::Band::EGSM900};
    uint16_t scan_arfcn_{0u};

    gsm::SyncState last_sync_{gsm::SyncState::Searching};
    int8_t last_rssi_dbm_{-120};
    int8_t last_snr_db_{0};
    int16_t last_cfo_hz_{0};
    uint8_t last_bsic_{0u};
    uint32_t last_fn_{0u};
    char last_status_buf_[28]{};

    std::array<NeighborTarget, kMaxNeighborQueue> neighbor_queue_{};

    GsmCellEntries recent_{};
    RecentEntriesColumns columns_{{
        {"CH", 4},
        {"PLMN", 6},
        {"LAC", 4},
        {"CID", 4},
        {"RSSI", 4},
        {"AG", 3},
    }};
    GsmCellEntriesView recent_entries_view_{columns_, recent_};
    GsmCellDetailView detail_view_{nav_};

    OptionsField field_mode{
        {UI_POS_X(0), UI_POS_Y(0)},
        4,
        {{"Scan", 0}, {"Man", 1}}};

    OptionsField field_band{
        {UI_POS_X(5), UI_POS_Y(0)},
        5,
        {
            {"E900", 0},
            {"D1800", 1},
            {"G850", 2},
            {"P1900", 3},
            {"ALL", 4},
        }};

    RFAmpField field_rf_amp{
        {UI_POS_X(11), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(13), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(16), UI_POS_Y(0)}};

    Text label_sq{
        {UI_POS_X(19), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "SQ"};
    NumberField field_squelch{
        {UI_POS_X(21), UI_POS_Y(0)},
        4,
        {-115, -40},
        5,
        ' '};

    Text label_ch{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "CH"};
    NumberField field_arfcn{
        {UI_POS_X(2), UI_POS_Y(1)},
        4,
        {0, 1023},
        1,
        ' '};
    RxFrequencyField field_freq{
        {UI_POS_X(7), UI_POS_Y(1)},
        nav_};
    Text text_ul{
        {UI_POS_X(18), UI_POS_Y(1), UI_POS_WIDTH_REMAINING(18), UI_POS_HEIGHT(1)},
        ""};

    Button button_scan{
        {UI_POS_X(0), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Scan"};
    OptionsField field_sort{
        {UI_POS_X(7), UI_POS_Y(2)},
        4,
        {{"Age", 0}, {"RSSI", 1}, {"CH", 2}}};
    Text label_dwell{
        {UI_POS_X(12), UI_POS_Y(2), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "Dw"};
    NumberField field_dwell{
        {UI_POS_X(14), UI_POS_Y(2)},
        1,
        {1, 9},
        1,
        ' '};
    Text label_dwell_s{
        {UI_POS_X(15), UI_POS_Y(2), UI_POS_WIDTH(1), UI_POS_HEIGHT(1)},
        "s"};
    Button button_log{
        {UI_POS_X(17), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X(24), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Clear"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(3), UI_POS_WIDTH(22), UI_POS_HEIGHT(1)},
        ""};
    GsmSignalBar status_bar{
        {UI_POS_X(22), UI_POS_Y(3) + 3, UI_POS_WIDTH_REMAINING(22), 10}};

    SignalToken signal_token_tick_second_{};

    MessageHandlerRegistration msg_handler_cell_{
        Message::ID::GsmCell,
        [this](Message* const p) {
            const auto msg = static_cast<const GsmCellMessage*>(p);
            if (msg->tune_gen == this->tune_gen_) {
                this->on_cell_message(msg->info);
            }
        }};

    MessageHandlerRegistration msg_handler_neighbor_{
        Message::ID::GsmNeighbor,
        [this](Message* const p) {
            const auto msg = static_cast<const GsmNeighborMessage*>(p);
            if (msg->tune_gen == this->tune_gen_) {
                this->on_neighbor_message(msg->neighbors);
            }
        }};

    MessageHandlerRegistration msg_handler_telemetry_{
        Message::ID::GsmTelemetry,
        [this](Message* const p) {
            const auto msg = static_cast<const GsmTelemetryMessage*>(p);
            if (msg->tune_gen == this->tune_gen_) {
                this->on_telemetry_message(*msg);
            }
        }};
};

}  // namespace ui::external_app::gsm_rx

#endif
