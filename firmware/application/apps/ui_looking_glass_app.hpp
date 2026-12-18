/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2020 euquiq
 * Copyright (C) 2023 gullradriel, Nilorea Studio Inc.
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

#ifndef _UI_GLASS
#define _UI_GLASS

#include "ui.hpp"
#include "portapack.hpp"
#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "radio_state.hpp"
#include "receiver_model.hpp"
#include "ui_widget.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "string_format.hpp"
#include "analog_audio_app.hpp"
#include "gradient.hpp"
#include "spec_an_sweep.hpp"

namespace ui {

#define MHZ_DIV 1000000
#define LOOKING_GLASS_MAX_FREQ_MHZ 7250  // HackRF upper tuning limit (band_high top), in MHz

// auto resolution: the coarsest FFT that still gives at least one bin per pixel
#define LOOKING_GLASS_FASTSCAN 0
// finest resolution (2048 point FFT): narrow signals stand out better from the noise
#define LOOKING_GLASS_SLOWSCAN 1

class GlassView : public View {
   public:
    GlassView(NavigationView& nav);

    GlassView(const GlassView&) = delete;
    GlassView& operator=(const GlassView&) = delete;

    ~GlassView();
    std::string title() const override { return "Looking Glass"; };

    void on_show() override;
    void on_hide() override;
    void focus() override;
    bool on_touch(const TouchEvent event) override;

   private:
    NavigationView& nav_;
    Gradient gradient{};
    RxRadioState radio_state_{ReceiverModel::Mode::SpectrumAnalysis};
    // Settings
    rf::Frequency f_min = 260 * MHZ_DIV;  // Default to 315/433 remote range.
    rf::Frequency f_max = 500 * MHZ_DIV;
    uint8_t preset_index = 0;  // Manual
    uint8_t filter_index = 0;  // OFF (SNR gate in dB)
    uint8_t trigger = 32;
    uint8_t mode = LOOKING_GLASS_FASTSCAN;
    uint8_t live_frequency_view = 0;       // Spectrum
    uint8_t live_frequency_integrate = 3;  // Default (3 * old value + new_value) / 4
    int32_t beep_squelch = 12;             // SNR threshold in dB (3..45)
    bool beep_enabled = false;             // activate on bip button click
    app_settings::SettingsManager settings_{
        "rx_glass"sv,
        app_settings::Mode::RX,
        {
            {"min"sv, &f_min},
            {"max"sv, &f_max},
            {"preset"sv, &preset_index},
            {"filter"sv, &filter_index},
            {"trigger"sv, &trigger},
            {"scan_mode"sv, &mode},
            {"freq_view"sv, &live_frequency_view},
            {"freq_integrate"sv, &live_frequency_integrate},
            {"beep_squelch"sv, &beep_squelch},
            {"beep_enabled"sv, &beep_enabled},
        }};

    struct preset_entry {
        rf::Frequency min{};
        rf::Frequency max{};
        std::string label{};
    };

    struct PeakEntry {
        uint16_t x{0};
        int16_t snr_cdb{0};
        rf::Frequency freq{0};
    };

    static constexpr uint8_t kMaxPeaks = 10;
    static constexpr uint8_t kPeakMinSep = 4;
    static constexpr int32_t kDisplaySpanCdb = 4500;  // 45 dB above noise floor -> full scale

    void on_freqchg(int64_t freq);
    // Function to map the value from one range to another
    int32_t map(int32_t value, int32_t fromLow, int32_t fromHigh, int32_t toLow, int32_t toHigh);
    std::vector<preset_entry> presets_db{};
    void manage_beep_audio();
    void update_display_beep();
    void update_min(int32_t v);
    void update_max(int32_t v);
    void update_range_field();
    rf::Frequency get_freq_from_bin_pos(uint16_t pos);
    rf::Frequency get_peak_freq(uint16_t pos);
    void set_marker_pos(uint16_t pos, rf::Frequency exact_freq = 0);
    void on_marker_change(int8_t delta);
    void select_next_peak();
    void update_marker_snr_text();
    void update_peak_stats_text();
    void compute_snr_and_peaks();
    uint8_t cdb_to_level(int16_t cdb, int16_t local_snr_cdb) const;
    void start_sweep();
    void clear_peak_state();
    void on_slice(const SpecAnSliceMessage& message);
    void on_frame_sync();
    void draw_line();
    void on_range_changed();
    void reset_live_view();
    void plot_marker(uint16_t pos);
    void load_presets();
    void populate_presets();
    void launch_audio(rf::Frequency center_freq);

    bool paused{false};

    rf::Frequency search_span{0};

    rf::Frequency marker{0};
    uint16_t marker_pixel_index{0};

    rf::Frequency looking_glass_range{0};
    int32_t bin_hz{0};
    int16_t snr_gate_cdb{0};  // Minimum local SNR in centi-dB to display (0 = OFF)

    // Swept on the M4 by the spectrum analyzer engine, see spec_an_shared.hpp.
    spec_an::Sweep sweep{};
    uint16_t points{0};                     // display points across the screen
    std::unique_ptr<int16_t[]> cdb_buf_{};  // 4 contiguous slices: sweep, line, smooth, snr
    int16_t* sweep_cdb{nullptr};            // current sweep in centi-dBFS
    int16_t* line_cdb{nullptr};             // max hold of complete sweeps since last drawn frame
    int16_t* smooth_cdb{nullptr};           // IIR-smoothed centi-dBFS for SNR / level view
    int16_t* snr_cdb{nullptr};              // per-bin local SNR in centi-dB (peak-held in PEAK-V)
    bool line_ready{false};                 // line_cdb holds at least one whole sweep
    systime_t last_beep{0};
    bool sweep_enabled{false};  // set once the constructor has set up the fields

    int16_t noise_floor_cdb{spec_an::kPowerFloorCdb};
    bool noise_floor_valid{false};

    std::array<PeakEntry, kMaxPeaks> peaks{};
    uint8_t peak_count{0};
    uint8_t peak_cycle_index{0};
    bool peak_cycle_started{false};

    int16_t last_marker_snr_db{-1};
    uint8_t last_peak_idx{0xFF};
    int16_t last_peak_snr_db{-1};
    rf::Frequency last_peak_freq{0};

    std::vector<Color> spectrum_row{};

    int32_t steps = 1;
    bool locked_range = false;

    bool show_snr_guides = false;

    // Marker bar and spectrum/waterfall area (screen coordinates, consistent across all views)
    static constexpr int marker_bar_y = 113;
    static constexpr int marker_bar_height = 10;
    static constexpr int spectrum_y = (108 + 16);

    Labels labels{
        {{0, UI_POS_Y(0)}, "MIN:     MAX:     LNA   VGA  ", Theme::getInstance()->fg_light->foreground},
        {{0, UI_POS_Y(1)}, "RANGE:        SNR:      AMP: ", Theme::getInstance()->fg_light->foreground},
        {{0, UI_POS_Y(2)}, "P:", Theme::getInstance()->fg_light->foreground},
        {{0, UI_POS_Y(3)}, "MKR( / ):", Theme::getInstance()->fg_light->foreground},
        {{0, UI_POS_Y(4)}, "RES:     VOL:", Theme::getInstance()->fg_light->foreground}};

    NumberField field_frequency_min{
        {UI_POS_X(4), UI_POS_Y(0)},
        4,
        {0, LOOKING_GLASS_MAX_FREQ_MHZ - 1},
        1,  // number of steps by encoder delta
        ' '};

    NumberField field_frequency_max{
        {UI_POS_X(13), UI_POS_Y(0)},
        4,
        {1, LOOKING_GLASS_MAX_FREQ_MHZ},
        1,  // number of steps by encoder delta
        ' '};

    LNAGainField field_lna{
        {UI_POS_X(21), UI_POS_Y(0)}};

    VGAGainField field_vga{
        {UI_POS_X(27), UI_POS_Y(0)}};

    TextField field_range{
        {UI_POS_X(6), UI_POS_Y(1), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)},
        ""};

    OptionsField filter_config{
        {UI_POS_X(18), UI_POS_Y(1)},
        5,
        {
            {"OFF  ", 0},
            {"+6dB ", 600},
            {"+10dB", 1000},
            {"+15dB", 1500},
            {"+20dB", 2000},
        }};

    RFAmpField field_rf_amp{
        {UI_POS_X(28), UI_POS_Y(1)}};

    OptionsField range_presets{
        {UI_POS_X(2), UI_POS_Y(2)},
        20,
        {}};

    ButtonWithEncoder button_beep_squelch{
        {UI_POS_X_RIGHT(8), UI_POS_Y(2.25), UI_POS_WIDTH(8), UI_POS_HEIGHT(0.5)},
        ""};

    ImageButton button_play{
        {UI_POS_X_RIGHT(2), UI_POS_Y(3.25) - 2, UI_POS_WIDTH(2), UI_POS_HEIGHT(0.5)},
        &bitmap_stop,
        Theme::getInstance()->fg_green->foreground,
        Theme::getInstance()->fg_green->background};

    TextField field_marker{
        {UI_POS_X(9), UI_POS_Y(3), UI_POS_WIDTH(9), UI_POS_HEIGHT(1)},
        ""};

    Text text_marker_snr{
        {UI_POS_X(19), UI_POS_Y(3), UI_POS_WIDTH(7), UI_POS_HEIGHT(1)},
        ""};

    Button button_marker_minus{
        {UI_POS_X(4), UI_POS_Y(3.25), UI_POS_WIDTH(1), UI_POS_HEIGHT(0.5)},
        "-"};

    Button button_marker_plus{
        {UI_POS_X(6), UI_POS_Y(3.25), UI_POS_WIDTH(1), UI_POS_HEIGHT(0.5)},
        "+"};

    NumberField field_trigger{
        {UI_POS_X(4), UI_POS_Y(4)},
        3,
        {2, 128},
        2,
        ' '};

    AudioVolumeField field_volume{
        {UI_POS_X(13), UI_POS_Y(4)}};

    OptionsField scan_type{
        {UI_POS_X(17), UI_POS_Y(4)},
        2,
        {
            {"F-", LOOKING_GLASS_FASTSCAN},
            {"S-", LOOKING_GLASS_SLOWSCAN},
        }};

    OptionsField view_config{
        {UI_POS_X(19), UI_POS_Y(4)},
        7,
        {
            {"SPCTR-V", 0},
            {"LEVEL-V", 1},
            {"PEAK-V", 2},
        }};

    OptionsField level_integration{
        {UI_POS_X(27), UI_POS_Y(4)},
        2,
        {
            {"x0", 0},
            {"x1", 1},
            {"x2", 2},
            {"x3", 3},
            {"x4", 4},
            {"x5", 5},
            {"x6", 6},
            {"x7", 7},
            {"x8", 8},
            {"x9", 9},
        }};

    Button button_jump{
        {UI_POS_X_RIGHT(4), UI_POS_Y(5), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)},
        "JMP"};

    Button button_rst{
        {UI_POS_X_RIGHT(7), UI_POS_Y(5), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)},
        "RST"};

    Button button_rssi{
        {UI_POS_X_RIGHT(11), UI_POS_Y(5), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)},
        "GRD"};

    Button button_peak{
        {UI_POS_X_RIGHT(14), UI_POS_Y(5), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)},
        "PK"};

    Text freq_stats{
        {UI_POS_X(0), UI_POS_Y(5), UI_POS_WIDTH(16), UI_POS_HEIGHT(1)},
        ""};

    MessageHandlerRegistration message_handler_captured{
        Message::ID::SpecAnCaptured,
        [this](const Message* const p) {
            this->sweep.on_captured(*reinterpret_cast<const SpecAnCapturedMessage*>(p));
        }};

    MessageHandlerRegistration message_handler_slice{
        Message::ID::SpecAnSlice,
        [this](const Message* const p) {
            this->on_slice(*reinterpret_cast<const SpecAnSliceMessage*>(p));
        }};

    MessageHandlerRegistration message_handler_frame_sync{
        Message::ID::DisplayFrameSync,
        [this](const Message* const) {
            this->on_frame_sync();
        }};

    MessageHandlerRegistration message_handler_freqchg{
        Message::ID::FreqChangeCommand,
        [this](Message* const p) {
            const auto message = static_cast<const FreqChangeCommandMessage*>(p);
            this->on_freqchg(message->freq);
        }};
};
}  // namespace ui
#endif
