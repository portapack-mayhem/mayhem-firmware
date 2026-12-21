#ifndef __UI_ANTPLUS_RX_HPP__
#define __UI_ANTPLUS_RX_HPP__

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "antplus_defs.hpp"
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

namespace ui::external_app::antplus_rx {

struct AntSensorEntry {
    using Key = uint32_t;
    static constexpr Key invalid_key = 0xFFFFFFFFu;

    Key entry_key{0u};
    uint32_t freq_hz{antplus::kDefaultFreqHz};
    uint16_t device_id{0u};
    uint8_t device_type{0u};
    uint8_t trans_type{0u};
    uint8_t last_page{0u};
    int8_t max_db{-96};
    uint16_t age_sec{0u};
    uint16_t hits{0u};

    uint16_t mfr_id{0u};
    uint16_t model_num{0u};
    uint16_t batt_mv{0u};
    uint8_t batt_pct{0xFFu};
    uint8_t batt_status{0u};

    uint8_t hr_bpm{0u};
    uint8_t hr_beats{0u};
    uint16_t hr_rr_ms{0u};
    uint16_t prev_beat_time{0u};
    bool has_prev_beat{false};

    uint16_t power_w{0u};
    uint8_t cadence_rpm{0xFFu};
    uint8_t pedal_bal{0xFFu};

    uint16_t speed_x10_kmh{0u};
    uint16_t prev_spd_time{0u};
    uint16_t prev_spd_rev{0u};
    uint16_t prev_cad_time{0u};
    uint16_t prev_cad_rev{0u};
    bool has_prev_spd{false};
    bool has_prev_cad{false};

    int16_t temp_x100_c{0};
    int16_t temp_lo_x10_c{0};
    int16_t temp_hi_x10_c{0};
    bool has_temp{false};

    uint8_t radar_targets{0u};
    uint8_t radar_threat{0u};

    uint8_t last_data[8]{};

    AntSensorEntry()
        : AntSensorEntry{0u} {}

    explicit AntSensorEntry(Key k)
        : entry_key{k} {}

    Key key() const {
        return entry_key;
    }

    static constexpr Key make_key(uint8_t dev_type, uint16_t dev_id) {
        return (static_cast<uint32_t>(dev_type) << 16) | static_cast<uint32_t>(dev_id);
    }
};

using AntSensorEntries = RecentEntries<AntSensorEntry>;
using AntSensorEntriesView = RecentEntriesView<AntSensorEntries>;

class AntSignalBar : public Widget {
   public:
    explicit AntSignalBar(Rect parent_rect)
        : Widget{parent_rect} {}

    void set_db(int8_t db);
    void reset_peak();
    void paint(Painter& painter) override;

   private:
    int8_t level_db_{-96};
    int8_t peak_db_{-96};
    uint8_t peak_hold_{0u};
};

class AntPlusDetailView : public View {
   public:
    std::function<void(void)> on_close{};
    std::function<void(const AntSensorEntry&)> on_log_entry{};

    explicit AntPlusDetailView(NavigationView& nav);
    AntPlusDetailView(const AntPlusDetailView&) = delete;
    AntPlusDetailView& operator=(const AntPlusDetailView&) = delete;

    void set_entry(const AntSensorEntry& entry, bool reset_bar);
    void update_db(int8_t max_db);
    const AntSensorEntry& entry() const { return entry_; }

    void focus() override;

   private:
    void refresh_fields();

    NavigationView& nav_;
    AntSensorEntry entry_{};
    int8_t live_db_{-96};

    Text text_hdr{{UI_POS_X(0), UI_POS_Y(0), UI_POS_MAXWIDTH, 16}, ""};
    Text text_primary{{UI_POS_X(0), UI_POS_Y(1) + 4, UI_POS_MAXWIDTH, 16}, ""};
    Text text_secondary{{UI_POS_X(0), UI_POS_Y(2) + 6, UI_POS_MAXWIDTH, 16}, ""};
    Text text_mfr{{UI_POS_X(0), UI_POS_Y(3) + 8, UI_POS_MAXWIDTH, 16}, ""};
    Text text_batt{{UI_POS_X(0), UI_POS_Y(4) + 10, UI_POS_MAXWIDTH, 16}, ""};
    Text text_rf{{UI_POS_X(0), UI_POS_Y(6), UI_POS_MAXWIDTH, 16}, ""};
    Text text_raw{{UI_POS_X(0), UI_POS_Y(7) + 2, UI_POS_MAXWIDTH, 16}, ""};

    AntSignalBar signal_bar{
        {UI_POS_X(0), UI_POS_Y(9), UI_POS_MAXWIDTH, 14}};

    Text text_info{{UI_POS_X(0), UI_POS_Y(10) + 4, UI_POS_MAXWIDTH, 16}, "ANT+ 1Mbps GFSK CRC-16"};

    Button button_log{
        {UI_POS_X(0), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Log CSV"};

    Button button_back{
        {UI_POS_X_RIGHT(12), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(12), 28},
        "Back"};
};

class AntPlusRxView : public View {
   public:
    explicit AntPlusRxView(NavigationView& nav);
    ~AntPlusRxView();

    AntPlusRxView(const AntPlusRxView&) = delete;
    AntPlusRxView& operator=(const AntPlusRxView&) = delete;

    void set_parent_rect(const Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    void focus() override;

    std::string title() const override { return "ANT+ RX"; }

   private:
    static constexpr size_t kMaxSensors = 32u;
    static constexpr Dim kHeaderHeight = 4 * 16;

    void configure_baseband(bool reset_sync);
    void tune_freq(uint32_t hz);
    void advance_scan();
    void update_channel_display();
    void update_status_bar();
    void sort_entries();
    void log_sensor_csv(const AntSensorEntry& entry);
    void set_list_hidden(bool hide);

    void on_ant_packet(const antplus::Packet& pkt);
    void on_channel_stats(const ChannelStatistics& stats);
    void on_tick_second();
    void on_show_list();
    void on_show_detail(const AntSensorEntry& entry);

    NavigationView& nav_;

    RxRadioState radio_state_{
        antplus::kDefaultFreqHz,
        antplus::kBw,
        antplus::kFs,
        ReceiverModel::Mode::WidebandFMAudio};

    uint8_t chan_idx_{0u};
    uint8_t sort_idx_{0u};
    int8_t squelch_db_{-72};
    bool logging_enabled_{false};

    app_settings::SettingsManager settings_{
        "rx_antplus",
        app_settings::Mode::RX,
        {
            {"chan"sv, &chan_idx_},
            {"sort"sv, &sort_idx_},
            {"log"sv, &logging_enabled_},
        }};

    bool scanning_{false};
    bool locked_detail_{false};
    bool syncing_freq_{false};
    uint8_t scan_ch_{0u};
    uint8_t scan_ticks_{0u};
    uint16_t tune_gen_{0u};
    uint32_t cur_freq_hz_{antplus::kDefaultFreqHz};

    int8_t live_db_{-96};
    uint32_t total_pkts_{0u};
    char last_status_buf_[28]{};
    SignalToken signal_token_tick_second_{};

    AntSensorEntries entries_{};
    RecentEntriesColumns columns_{{
        {"TYPE", 4},
        {"ID", 5},
        {"VALUE", 9},
        {"DB", 3},
        {"AG", 3},
    }};
    AntSensorEntriesView recent_entries_view_{columns_, entries_};
    AntPlusDetailView detail_view_{nav_};

    OptionsField field_chan{
        {UI_POS_X(0), UI_POS_Y(0)},
        4,
        {
            {"CH57", 0},
            {"CH50", 1},
            {"CH66", 2},
            {"CH78", 3},
        }};

    RFAmpField field_rf_amp{
        {UI_POS_X(5), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(8), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(12), UI_POS_Y(0)}};

    Text label_sq{
        {UI_POS_X(17), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "SQ"};
    NumberField field_squelch{
        {UI_POS_X(19), UI_POS_Y(0)},
        4,
        {-90, -5},
        3,
        ' '};

    RxFrequencyField field_freq{
        {UI_POS_X(0), UI_POS_Y(1)},
        nav_};
    Text text_rf_ch{
        {UI_POS_X(11), UI_POS_Y(1), static_cast<Dim>(UI_POS_WIDTH_REMAINING(11) - UI_POS_WIDTH(6)), UI_POS_HEIGHT(1)},
        ""};
    Button button_scan{
        {UI_POS_X_RIGHT(5), UI_POS_Y(1), UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
        "Scan"};

    OptionsField field_sort{
        {UI_POS_X(0), UI_POS_Y(2)},
        4,
        {
            {"Age", 0},
            {"Lvl", 1},
            {"ID", 2},
        }};
    Button button_log{
        {UI_POS_X(6), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Log:N"};
    Button button_clear{
        {UI_POS_X(13), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "Clear"};
    Text text_cnt{
        {UI_POS_X_RIGHT(6), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        "D:0"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(3), UI_POS_WIDTH(22), UI_POS_HEIGHT(1)},
        ""};
    AntSignalBar status_bar{
        {UI_POS_X(22), UI_POS_Y(3) + 3, UI_POS_WIDTH_REMAINING(22), 10}};

    MessageHandlerRegistration message_handler_stats{
        Message::ID::ChannelStatistics,
        [this](const Message* const p) {
            on_channel_stats(static_cast<const ChannelStatisticsMessage*>(p)->statistics);
        }};

    MessageHandlerRegistration message_handler_pkt{
        Message::ID::AntPlusPacket,
        [this](const Message* const p) {
            const auto& msg = *reinterpret_cast<const AntPlusPacketMessage*>(p);
            if (msg.tune_gen == tune_gen_) {
                on_ant_packet(msg.pkt);
            }
        }};
};

}

#endif
