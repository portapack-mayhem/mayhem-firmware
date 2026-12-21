#ifndef __UI_TETRA_RX_H__
#define __UI_TETRA_RX_H__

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
#include "message.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "rtc_time.hpp"
#include "ui.hpp"
#include "ui_freq_field.hpp"
#include "ui_language.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"
#include "utility.hpp"

using namespace ui;

namespace ui::external_app::tetra_rx {

enum class TetraBand : uint8_t {
    E390 = 0u,
    E395 = 1u,
    C420 = 2u,
    C460 = 3u,
    T850 = 4u,
    ALL = 5u,
};

class TetraChannelDecoder {
   public:
    struct Result {
        enum class Type {
            None,
            Sync,
            SyncFull,
            Dnb
        };
        Type type{Type::None};

        bool is_ok{false};
        uint8_t sync_errors{0};
        bool inverted{false};

        uint16_t crc{0};
        int cost{0};

        uint8_t timeslot{0xff};
        uint8_t frame_number{0xff};
        uint16_t mcc{0xffff};
        uint16_t mnc{0xffff};
        uint8_t bcc{0xff};

        uint8_t pdu_type{0xff};
        uint16_t la{0xffff};
        uint8_t encryption{0xff};

        uint8_t cmce_type{0xff};
        uint16_t call_id{0xffff};
        uint32_t calling_ssi{0};

        std::array<uint8_t, 34> payload{};
    };

        void reset() {
            last_mcc = 0u;
            last_mnc = 0u;
            last_bcc = 0u;
            network_synced = false;
        }

        static const char* get_pdu_name(uint8_t pdu_type) {
            switch (pdu_type) {
                case 0:
                    return "MAC-RESOURCE";
                case 1:
                    return "MAC-FRAG";
                case 2:
                    return "SYSINFO/BCAST";
                case 3:
                    return "MAC-U-SIGNAL";
                default:
                    return "UNKNOWN";
            }
        }

        Result decode_burst(const TetraBurstMessage& message);
        Result decode_dnb(const TetraDnbMessage& message);

       private:
        static constexpr size_t BLK1_OFFSET_BITS = 94;
        static constexpr size_t BLK1_LEN_BITS = 120;
        static constexpr size_t TMO_BLK2_OFFSET_BITS = 282;
        static constexpr size_t BLK2_LEN_BITS = 216;
        static constexpr size_t SB1_TYPE1_BITS = 60;
        static constexpr size_t SB1_TYPE2_BITS = 80;
        static constexpr size_t SB1_INTERLEAVE_A = 11;
        static constexpr size_t SB2_TYPE1_BITS = 124;
        static constexpr size_t SB2_TYPE2_BITS = 144;
        static constexpr size_t SB2_INTERLEAVE_A = 101;

        static constexpr size_t SCH_F_LEN_BITS = 432;
        static constexpr size_t SCH_F_TYPE1_BITS = 268;
        static constexpr size_t SCH_F_TYPE2_BITS = 288;
        static constexpr size_t SCH_F_INTERLEAVE_A = 103;

        uint16_t last_mcc{0};
        uint16_t last_mnc{0};
        uint8_t last_bcc{0};
        bool network_synced{false};

        uint8_t trace_buffer[SCH_F_TYPE2_BITS * 2]{};

        template <size_t OutBytes>
        bool decode_block(const std::array<uint8_t, 63>& burst,
                          size_t offset,
                          size_t len_t5,
                          size_t type1_bits,
                          size_t type2_bits,
                          size_t interleave_a,
                          std::array<uint8_t, OutBytes>& out,
                          uint16_t& crc,
                          int& cost,
                          uint32_t scramb_init);

        void parse_sync_pdu(Result & result);
        void parse_mac_pdu(Result & result);
        uint32_t read_bits(const uint8_t* bytes, size_t bit, size_t count) const;

        template <size_t N>
        uint8_t get_bit(const std::array<uint8_t, N>& arr, size_t bit_idx) const {
            return (arr[bit_idx / 8] >> (7 - (bit_idx % 8))) & 0x01;
        }

        template <size_t N>
        void set_bit(std::array<uint8_t, N> & arr, size_t bit_idx, uint8_t val) const {
            if (val)
                arr[bit_idx / 8] |= (1 << (7 - (bit_idx % 8)));
            else
                arr[bit_idx / 8] &= ~(1 << (7 - (bit_idx % 8)));
        }
    };

    struct TetraCellEntry {
        using Key = uint32_t;
        static constexpr Key invalid_key = 0xFFFFFFFFu;

        Key entry_key{0u};
        TetraBand band{TetraBand::E390};
        uint32_t freq_hz{390012500u};
        uint16_t mcc{0xFFFFu};
        uint16_t mnc{0xFFFFu};
        uint16_t la{0xFFFFu};
        uint8_t bcc{0xFFu};
        uint8_t timeslot{0xFFu};
        uint8_t frame_number{0xFFu};
        uint8_t encryption{0xFFu};
        uint8_t pdu_type{0xFFu};
        int8_t max_db{-96};
        uint16_t age_sec{0u};
        uint16_t hits{0u};
        bool has_full{false};

        TetraCellEntry()
            : TetraCellEntry{0u} {}

        explicit TetraCellEntry(Key k)
            : entry_key{k},
              freq_hz{k} {}

        Key key() const {
            return entry_key;
        }
    };

    using TetraCellEntries = RecentEntries<TetraCellEntry>;
    using TetraCellEntriesView = RecentEntriesView<TetraCellEntries>;

    class TetraSignalBar : public Widget {
       public:
        explicit TetraSignalBar(Rect parent_rect)
            : Widget{parent_rect} {}

        void set_db(int8_t db);
        void reset_peak();
        void paint(Painter& painter) override;

       private:
        int8_t level_db_{-96};
        int8_t peak_db_{-96};
        uint8_t peak_hold_{0u};
    };

    class TetraCellDetailView : public View {
       public:
        std::function<void(void)> on_close{};
        std::function<void(void)> on_unlock{};
        std::function<void(const TetraCellEntry&)> on_log_entry{};

        explicit TetraCellDetailView(NavigationView& nav);
        TetraCellDetailView(const TetraCellDetailView&) = delete;
        TetraCellDetailView& operator=(const TetraCellDetailView&) = delete;

        void set_entry(const TetraCellEntry& entry, bool reset_live);
        void update_db(int8_t max_db);
        void update_counters(uint32_t syn, uint32_t valid, uint32_t h_valid, uint32_t dnb, uint8_t errs);
        void log_cmce(uint8_t cmce_type, uint16_t call_id, uint32_t calling_ssi);
        const TetraCellEntry& entry() const { return entry_; }

        void focus() override;

       private:
        void refresh_fields();

        NavigationView& nav_;
        TetraCellEntry entry_{};
        int8_t live_db_{-96};

        Text text_hdr{{UI_POS_X(0), 0, UI_POS_MAXWIDTH, 16}, ""};
        Text text_net{{UI_POS_X(0), 16, UI_POS_MAXWIDTH, 16}, ""};
        Text text_cell{{UI_POS_X(0), 32, UI_POS_MAXWIDTH, 16}, ""};
        Text text_pdu{{UI_POS_X(0), 48, UI_POS_MAXWIDTH, 16}, ""};
        Text text_dbg{{UI_POS_X(0), 64, UI_POS_MAXWIDTH, 16}, ""};

        TetraSignalBar signal_bar{
            {UI_POS_X(0), 82, UI_POS_MAXWIDTH, 12}};

        Console console{
            {UI_POS_X(0), 98, UI_POS_MAXWIDTH, 152}};

        Button button_log{
            {UI_POS_X(0), 256, UI_POS_WIDTH(9), 28},
            "Log CSV"};

        Button button_unlock{
            {UI_POS_X(10), 256, UI_POS_WIDTH(10), 28},
            "Unlock"};

        Button button_back{
            {UI_POS_X(21), 256, UI_POS_WIDTH(9), 28},
            "Back"};
    };

    class TetraRxView : public View {
       public:
        explicit TetraRxView(NavigationView& nav);
        ~TetraRxView();

        TetraRxView(const TetraRxView&) = delete;
        TetraRxView& operator=(const TetraRxView&) = delete;

        void set_parent_rect(const Rect new_parent_rect) override;
        void paint(Painter& painter) override;
        void focus() override;

        std::string title() const override { return "Tetra Scan"; }

       private:
        static constexpr size_t kMaxCells = 32u;
        static constexpr Dim kHeaderHeight = 4 * 16;

        void reset_baseband_sync();
        void tune_freq(TetraBand band, uint32_t freq_hz);
        void update_ul_display();
        void update_status_bar();
        void advance_scan_channel();
        void reset_scan_cursor();
        void sort_entries();
        void log_cell_csv(const TetraCellEntry& entry);
        void set_list_hidden(bool hide);

        void on_data_tetra(const TetraBurstMessage& message);
        void on_data_dnb(const TetraDnbMessage& message);
        void on_channel_stats(const ChannelStatistics& stats);
        void on_tick_second();
        void on_show_list();
        void on_show_detail(const TetraCellEntry& entry);

        NavigationView& nav_;
        RxRadioState radio_state_{
            390012500u,
            1750000u,
            3072000u,
            ReceiverModel::Mode::NarrowbandFMAudio};

        uint8_t mode_idx_{0u};
        uint8_t band_idx_{0u};
        uint8_t step_idx_{2u};
        uint8_t sort_idx_{0u};
        int8_t squelch_db_{-48};
        bool logging_enabled_{false};

        app_settings::SettingsManager settings_{
            "rx_tetra",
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
        bool cur_got_sync_{false};
        bool cur_got_full_{false};
        uint16_t scan_ticks_{0u};
        uint16_t cur_sync_tick_{0u};

        TetraBand active_band_{TetraBand::E390};
        TetraBand scan_sub_band_{TetraBand::E390};
        uint32_t active_freq_hz_{390012500u};
        uint32_t scan_freq_hz_{390012500u};

        int8_t last_db_{-96};
        uint16_t last_mcc_{0xFFFFu};
        uint16_t last_mnc_{0xFFFFu};
        uint32_t packet_count_{0u};
        uint32_t valid_count_{0u};
        uint32_t h_valid_count_{0u};
        uint32_t dnb_count_{0u};
        uint8_t last_sync_errs_{0u};
        char last_status_buf_[28]{};
        SignalToken signal_token_tick_second_{};

        TetraChannelDecoder decoder_{};

        TetraCellEntries recent_{};
        RecentEntriesColumns columns_{{
            {"FREQ", 8},
            {"MCC", 3},
            {"MNC", 4},
            {"LA", 4},
            {"DB", 3},
            {"AG", 3},
        }};
        TetraCellEntriesView recent_entries_view_{columns_, recent_};
        TetraCellDetailView detail_view_{nav_};

                    OptionsField field_mode{
                        {UI_POS_X(0), UI_POS_Y(0)},
                        4,
                        {{"Scan", 0}, {"Man", 1}}};

                    OptionsField field_band{
                        {UI_POS_X(5), UI_POS_Y(0)},
                        4,
                        {
                            {"E390", 0},
                            {"E395", 1},
                            {"C420", 2},
                            {"C460", 3},
                            {"T850", 4},
                            {"ALL", 5},
                        }};

                    RFAmpField field_rf_amp{
                        {UI_POS_X(10), UI_POS_Y(0)}};
                    LNAGainField field_lna{
                        {UI_POS_X(12), UI_POS_Y(0)}};
                    VGAGainField field_vga{
                        {UI_POS_X(15), UI_POS_Y(0)}};

                    Text label_sq{
                        {UI_POS_X(19), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
                        "SQ"};
                    NumberField field_squelch{
                        {UI_POS_X(21), UI_POS_Y(0)},
                        4,
                        {-90, -5},
                        3,
                        ' '};

                    RxFrequencyField field_frequency{
                        {UI_POS_X(0), UI_POS_Y(1)},
                        nav_};

                    Text text_ul{
                        {UI_POS_X(11), UI_POS_Y(1), UI_POS_WIDTH(13), UI_POS_HEIGHT(1)},
                        ""};

                    Button button_scan{
                        {UI_POS_X(25), UI_POS_Y(1), UI_POS_WIDTH(5), UI_POS_HEIGHT(1)},
                        "Lock"};

                    OptionsField field_sort{
                        {UI_POS_X(0), UI_POS_Y(2)},
                        4,
                        {
                            {"Age", 0},
                            {"Lvl", 1},
                            {"Frq", 2},
                        }};

                    OptionsField field_step{
                        {UI_POS_X(5), UI_POS_Y(2)},
                        4,
                        {
                            {"25k", 0},
                            {"25+", 1},
                            {"12.5", 2},
                        }};

                    Button button_log{
                        {UI_POS_X(10), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
                        "Log:N"};

                    Button button_clear{
                        {UI_POS_X(17), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
                        "Clear"};

                    Text text_cells{
                        {UI_POS_X(24), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
                        "C:0"};

                    Text text_status{
                        {UI_POS_X(0), UI_POS_Y(3), UI_POS_WIDTH(22), UI_POS_HEIGHT(1)},
                        ""};

                    TetraSignalBar status_bar{
                        {UI_POS_X(22), UI_POS_Y(3) + 3, UI_POS_WIDTH(8), 10}};

                    MessageHandlerRegistration message_handler_stats{
                        Message::ID::ChannelStatistics,
                        [this](const Message* const p) {
                            this->on_channel_stats(static_cast<const ChannelStatisticsMessage*>(p)->statistics);
                        }};

                    MessageHandlerRegistration message_handler_packet{
                        Message::ID::TetraBsch,
                        [this](Message* const p) {
                            this->on_data_tetra(*static_cast<const TetraBurstMessage*>(p));
                        }};

                    MessageHandlerRegistration message_handler_dnb{
                        Message::ID::TetraDnb,
                        [this](Message* const p) {
                            this->on_data_dnb(*static_cast<const TetraDnbMessage*>(p));
                        }};
                };

    }

#endif
