/*
 * Satellite TX - the app screen.
 *
 * Copyright (C) 2026 radon
 * GPL-3.0-or-later
 */

#ifndef __UI_SATELLITE_TX_H__
#define __UI_SATELLITE_TX_H__

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "ui_widget.hpp"
#include "ui_receiver.hpp"
#include "ui_fileman.hpp"
#include "app_settings.hpp"
#include "radio_state.hpp"
#include "transmitter_model.hpp"

#include "satcore.hpp"
#include "tx_guard.hpp"

#include <string>

namespace ui::external_app::satellite_tx {

using Mod = ::satellite_tx::Mod;
using Shape = ::satellite_tx::Shape;
using satcore::Coding;
using satcore::FrameProfile;
using satcore::Framing;
using satcore::Outcome;

enum class LineCode : uint8_t {
    NrzL = 0,
    NrzM,
    BiphaseL,
};

// One entry of the Modulation field. Append only: the index is saved.
struct ModEntry {
    char name[11];  // = width of the field
    Mod mod;
    uint8_t flags;  // DQPSK
};

struct Preset {
    char name[23];       // = width of the field
    uint8_t modulation;  // index into modulation_table
    uint16_t rate;       // symbol rate
    uint8_t shape;       // Shape
    uint16_t deviation;
    Framing framing;
    Coding coding;
    LineCode line;
};

// Rows of the Data frame screen, in screen order.
enum class Row : uint8_t {
    Profile = 0,
    Errors,
    ErrorBits,
    Preamble,
    Pattern,
    Crc,
    Polarity,
    BitOrder,
    Sync,
    Scid,
    Vcid,
    Counter,
    Dest,
    Source,
    Scrambler,
    Line,
    Mode,     // the Doppler screen from here: Off / Linear / LEO pass
    Doppler,  // the offset (Linear) or the peak (LEO pass)
    Drift,    // Linear
    Pass,     // LEO pass
    COUNT
};

// How far a setting moves the frame away from the standard; also the colour.
enum Level : uint8_t {
    standard = 0,  // white
    custom,        // cyan: a normal decoder still reads it
    nonstandard,   // yellow: the receiver needs matching settings
    corrupted,     // red: deliberately broken
};

class SatelliteTxView;

// The parameter list of the Data frame and Doppler screens: label left,
// value right in its level colour. Up/Down pick a row, Left/Right or the
// encoder change it (Doppler, drift and pass: Left/Right in big steps, the
// encoder in small ones), OK types text rows (sync word, callsigns).
// Scrolls when there are more rows than lines.
class FrameRows : public Widget {
   public:
    FrameRows(Rect parent_rect, SatelliteTxView& owner, bool doppler);
    void paint(Painter& painter) override;
    bool on_key(KeyEvent key) override;
    bool on_encoder(EncoderEvent delta) override;
    void on_focus() override { set_dirty(); }
    void on_blur() override { set_dirty(); }

   private:
    void step(int delta);
    SatelliteTxView& owner_;
    const bool doppler_;  // the Doppler rows instead of the frame
    static constexpr uint8_t visible_rows = 15;
    uint8_t selected_{0};  // among the rows shown
    uint8_t top_{0};       // first row on screen
};

class DataFrameView : public View {
   public:
    DataFrameView(NavigationView& nav, SatelliteTxView& owner, bool doppler);
    void focus() override;
    std::string title() const override;
    void update();  // after any change: list, burst size, state

   private:
    SatelliteTxView& owner_;
    const bool doppler_;  // the Doppler screen
    // 15 rows, then burst size and state (not on the Doppler screen), then
    // the expectation
    FrameRows rows{{0 * 8, 0, 30 * 8, 15 * 16 + 36}, owner_, doppler_};
    Button button_defaults{{9 * 8, 280, 12 * 8, 22}, "Defaults", false};
};

class SatelliteTxView : public View {
   public:
    SatelliteTxView(NavigationView& nav);
    ~SatelliteTxView() override;

    SatelliteTxView(const SatelliteTxView&) = delete;
    SatelliteTxView& operator=(const SatelliteTxView&) = delete;

    void focus() override;
    void paint(Painter& painter) override;
    bool on_key(KeyEvent key) override;
    bool on_encoder(EncoderEvent delta) override;
    std::string title() const override { return "Satellite TX"; };

   private:
    friend class FrameRows;
    friend class DataFrameView;

    static constexpr uint32_t sampling_rate = 2280000;  // proc_satellite_tx
    static constexpr size_t payload_max = 64;           // text
    static constexpr size_t file_payload_max = 512;     // first bytes of a file
    static constexpr rf::Frequency default_frequency = 433920000;
    static constexpr uint32_t custom_preset = 255;

    static constexpr uint8_t modulation_count = 13;
    static const ModEntry modulation_table[modulation_count];
    static constexpr uint8_t preset_count = 10;
    static const Preset presets[preset_count];
    static constexpr uint32_t manual_profile = 255;
    static constexpr uint32_t standard_value = 255;  // Data frame setting: the framing's own
    enum DopplerMode : uint32_t {
        doppler_off = 0,
        doppler_linear,  // offset + drift, stops at the range limit
        doppler_leo,     // the pass curve, continuous TX only
        doppler_unset,
    };

    const ModEntry& modulation() const;
    Shape shape() const;
    uint8_t flags() const;
    uint8_t bits() const;  // per symbol
    satcore::Link link() const;
    guard::Sweep sweep(rf::Frequency frequency, const satcore::Link& l) const;
    uint8_t region_index() const;
    bool lab_region() const;
    bool uses_payload() const;
    bool sends_file() const;  // file payload selected and the framing uses it
    uint32_t repeat() const;
    uint32_t airtime_ms(const satcore::Link& l) const;
    bool continuous() const;        // Repeat 0, CUSTOM only
    size_t payload_length() const;  // bytes of the payload in the frame

    void apply_preset(uint32_t index);
    bool matches_preset(uint32_t index) const;
    void rebuild();  // option lists that depend on other fields, then refresh()
    void changed();  // a field was changed by hand
    void bind(OptionsField& field, uint32_t& setting);
    size_t build_stream();  // fills shared_memory.bb_data, returns the bit count
    void refresh(bool keep_status = false);
    void start_tx();
    void stop_tx();
    void clean_for_file();
    void save_now();
    void on_tx_progress(const uint32_t progress, const bool done);
    void check_tx_timeout();
    void show_verdict(guard::Verdict verdict);
    void status(const char* text);
    bool load_file(const std::filesystem::path& path);
    void pick_payload();
    void update_gain_range();
    void update_hint();
    std::string payload_label() const;
    std::string summary_label() const;

    SettingBindings bindings();

    // Data frame
    satcore::FrameParams standard_params() const;  // the standard frame of the link settings
    satcore::FrameParams frame_params() const;     // the same with the Data frame rows on top
    bool framed() const;                           // a frame the Data frame screen can change
    uint8_t frame_rows(Row* rows, bool doppler = false) const;
    std::string row_value(Row row) const;
    Level row_level(Row row) const;
    Level frame_level() const;  // worst row
    Outcome expectation() const;
    void row_step(Row row, int delta);
    void row_select(Row row);
    void frame_defaults(bool keep_identity = false);
    void apply_profile(uint32_t index);
    bool profile_applies(uint32_t index) const;
    bool can_invert() const;
    bool can_doppler() const;
    void check_frame_settings();

    NavigationView& nav_;

    // Saved between runs. The radio model is not (NO_RF below): start_tx()
    // sets frequency, gain and amp itself, and clamps the gain again. The
    // defaults are those of the first preset.
    uint32_t region_setting{0};         // index into guard::regions, not saved
    std::string region_name{"CUSTOM"};  // saved: indexes move when the table changes
    uint32_t preset_setting{0};
    uint32_t modulation_setting{3};  // BPSK
    uint32_t rate_setting{9600};     // symbol rate
    uint32_t bitrate_setting{0};     // the picked bitrate, rate_setting is made from it; 0 in files from before it
    uint32_t shape_setting{(uint32_t)Shape::RRC035};
    uint32_t deviation_setting{2400};
    uint32_t framing_setting{(uint32_t)Framing::CcsdsTm};
    uint32_t coding_setting{(uint32_t)Coding::Rs};
    uint32_t scrambler_setting{1};  // 0 none, 1 the framing's own, 2 CCSDS, 3 G3RUH
    uint32_t line_setting{(uint32_t)LineCode::NrzL};
    uint32_t gain_setting{0};    // not saved: every start is at 0
    uint32_t repeat_setting{1};  // 0 = continuous, never saved
    rf::Frequency frequency_setting{default_frequency};
    std::string payload{"hello from HackRF"};
    uint32_t payload_source{0};  // 0 = text, 1 = file
    std::string payload_file{};
    // Data frame; standard_value = what the framing uses
    uint32_t profile_setting{0};
    uint32_t preamble_setting{standard_value};  // bytes, or AX.25 flags
    uint32_t pattern_setting{standard_value};   // index into frame_patterns
    uint32_t crc_setting{standard_value};       // satcore::Crc
    uint32_t bit_order_setting{0};              // 1 = the other order
    uint32_t polarity_setting{0};               // 1 = inverted
    std::string sync_setting{};                 // hex digits, empty = standard
    uint32_t scid_setting{0x0AB};
    uint32_t vcid_setting{0};
    uint32_t counter_setting{0};
    std::string dst_setting{"CQ-0"};
    std::string src_setting{"N0CALL-0"};
    // Doppler screen. The mode starts as "not in the file": old files
    // only have the offset and drift.
    uint32_t doppler_mode{doppler_unset};  // DopplerMode
    uint32_t doppler_setting{0};           // Hz, signed: the offset, or the peak of a pass
    uint32_t drift_setting{0};             // Hz/s, signed
    uint32_t pass_setting{600};            // s, LEO pass
    // Red settings: never saved, so a restart always gives a valid frame.
    uint8_t error_setting{0};  // Errors row choice
    uint8_t error_bits{4};
    bool wrong_crc{false};
    std::string edit_text{};  // what the keyboard edits

    TxRadioState radio_state_{
        default_frequency,
        1750000 /* bandwidth */,
        sampling_rate};
    app_settings::SettingsManager settings_{"tx_satellite", app_settings::Mode::NO_RF, bindings()};

    guard::TxAccount account_{};
    uint8_t file_data[file_payload_max]{};
    size_t file_len{0};
    uint32_t file_size{0};
    uint8_t frame[satcore::frame_work_size]{};
    size_t stream_bits{0};
    uint32_t repeat_from{0};    // bit where the passes after the first start
    uint8_t frame_count{0};     // frame counters, one step per TX
    uint32_t frame_framing{0};  // framing the Data frame fields belong to
    uint8_t line_mask{1};       // line codes the link allows, bit = LineCode
    bool tx_continuous{false};
    bool tx_answered{false};  // the baseband took the setup
    bool tx_active{false};
    // what went out with the last TX, for the timeout and the "TX done" line
    uint32_t tx_start_ms{0};
    uint32_t tx_airtime_ms{0};
    uint8_t tx_gain_db{0};
    bool ready{false};
    bool updating{false};  // rebuilding option lists: ignore their on_change
    Widget* return_focus{nullptr};

    // Layout: 30 columns of 8 px, rows on a 20 px pitch, all inside
    // 240 x 304 (the screen minus the title bar).
    // The field labels are drawn by paint() from a table in the .cpp.

    OptionsField options_region{{8 * 8, 0}, 8, {}};

    // CUSTOM has no band to stay in
    Text text_region_tag{{17 * 8, 0, 10 * 8, 16}};

    OptionsField options_preset{{7 * 8, 20}, 22, {}};
    OptionsField options_modulation{{4 * 8, 40}, 10, {}};
    Text text_deviation_label{{15 * 8, 40, 3 * 8, 16}};
    NumberField field_deviation{{19 * 8, 40}, 6, {100, 200000}, 100, ' ', false};
    Text text_deviation_unit{{26 * 8, 40, 4 * 8, 16}};

    OptionsField options_rate{{8 * 8, 60}, 6, {}};  // bit/s
    OptionsField options_shape{{21 * 8, 60}, 9, {}};

    OptionsField options_framing{{6 * 8, 80}, 8, {}};
    OptionsField options_coding{{21 * 8, 80}, 9, {}};

    // opens the Data frame screen; shows the worst state in its colour
    Button button_frame{{0 * 8, 100, 30 * 8, 18}, "", false};

    FrequencyField field_frequency{{10 * 8, 120}, {1000000, 6000000000}};

    // why the frequency stopped, or why TX will refuse it
    Text text_frequency_tag{{21 * 8, 120, 8 * 8, 16}};

    OptionsField options_payload{{8 * 8, 140}, 4, {}};
    NumberField field_repeat{{27 * 8, 140}, 2, {1, 20}, 1, ' ', false};

    Button button_payload{{0 * 8, 160, 30 * 8, 20}, "", false};

    NumberField field_gain{{5 * 8, 182}, 2, {0, 0}, 1, ' ', false};
    Checkbox check_amp{{12 * 8, 182}, 6, "RF amp", true};

    // opens the Doppler screen: green on, red off, grey where the
    // modulation has none
    Button button_doppler{{21 * 8, 182, 8 * 8, 18}, "Doppler", false};

    // bits, airtime, occupied bandwidth
    Text text_summary{{0 * 8, 202, 30 * 8, 16}};

    Button button_tx{{7 * 8, 222, 16 * 8, 22}, "TX", false};

    ProgressBar tx_progress{{1 * 8, 246, 28 * 8, 4}};

    Text text_status{{0 * 8, 252, 30 * 8, 16}, "ready"};

    Text text_hint{{0 * 8, 268, 30 * 8, 16}};

    MessageHandlerRegistration message_handler_tx_progress{
        Message::ID::TXProgress,
        [this](const Message* const p) {
            const auto message = *reinterpret_cast<const TXProgressMessage*>(p);
            this->on_tx_progress(message.progress, message.done);
        }};

    MessageHandlerRegistration message_handler_frame_sync{
        Message::ID::DisplayFrameSync,
        [this](const Message* const) {
            this->check_tx_timeout();
        }};
};

}  // namespace ui::external_app::satellite_tx

#endif  // __UI_SATELLITE_TX_H__
