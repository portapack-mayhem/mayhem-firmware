/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2018 Furrtek
 * Copyright (C) 2026 gullradriel, Nilorea Studio Inc.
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

#ifndef __ANALOG_AUDIO_APP_H__
#define __ANALOG_AUDIO_APP_H__

#include "receiver_model.hpp"

#include "ui_receiver.hpp"
#include "ui_freq_field.hpp"
#include "ui_spectrum.hpp"
#include "ui_record_view.hpp"
#include "app_settings.hpp"
#include "radio_state.hpp"
#include "tone_key.hpp"
#include "spec_an_sweep.hpp"

#include <array>
#include <memory>

namespace ui {

class AnalogAudioView;

#ifdef PRALINE
class PralineOptionsView : public View {
   public:
    PralineOptionsView(Rect parent_rect, const Style* style);

    // Called after SR changed the sampling rate.
    std::function<void()> on_sampling_rate_changed{};

   private:
    // Layout: SR (Sample Rate), DC (DC Block), QI (Q-Invert), QS (Quarter Shift), D (Decim)
    Text label_sr{{UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "SR"};

    // Parameters: Position, Length (in chars), Range, Step, and default value
    NumberField options_sr{
        {UI_POS_X(3), UI_POS_Y(0)},
        8,              // Number of digits to show
        {0, 40000000},  // Range: 0 to 40,000 kHz
        100,            // Step: 100 Hz
        ' '             // Fix: Single quotes for char
    };

    Text label_dc{{UI_POS_X(14), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "DC"};
    OptionsField options_dc{{UI_POS_X(16), UI_POS_Y(0)}, 2, {{"Of", 0}, {"On", 1}}};

    Text label_qi{{UI_POS_X(20), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "QI"};
    OptionsField options_qi{{UI_POS_X(22), UI_POS_Y(0)}, 2, {{"Of", 0}, {"On", 1}}};

    Text label_qs{{UI_POS_X(26), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "QS"};
    OptionsField options_qs{{UI_POS_X(28), UI_POS_Y(0)}, 2, {{"Of", 0}, {"On", 1}}};

    uint8_t fpga_reg_1{0x00};  // Tracks DC, QI, QS bits
    void update_fpga_ctrl();
};
#endif

enum class AMSpectrumZoomOption : int32_t {
    X1 = 0,
    X2 = 6,
    X3 = 12,
    X4 = 18,
};

class AMOptionsView : public View {
   public:
    AMOptionsView(AnalogAudioView* view, Rect parent_rect, const Style* style);

   private:
    Text label_config{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "BW",
    };

    OptionsField options_config{
        {UI_POS_X(3), UI_POS_Y(0)},
        6,  // Max option length
        {
            // Using common messages from freqman_ui.cpp
        }};

    OptionsField zoom_config{
        {UI_POS_X_RIGHT(7), UI_POS_Y(0)},
        7,
        {{"ZOOM x1", (int)AMSpectrumZoomOption::X1},
         {"ZOOM x2", (int)AMSpectrumZoomOption::X2},
         {"ZOOM x3", (int)AMSpectrumZoomOption::X3},
         {"ZOOM x4", (int)AMSpectrumZoomOption::X4}}};

    Text label_squelch{
        {UI_POS_X(10), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "SQ"};
    NumberField field_squelch{
        {UI_POS_X(13), UI_POS_Y(0)},
        2,
        {0, 99},
        1,
        ' ',
    };
};

class AMFMAptOptionsView : public View {
   public:
    AMFMAptOptionsView(AnalogAudioView* view, Rect parent_rect, const Style* style);

   private:
    Text label_config{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "BW",
    };

    OptionsField options_config{
        {UI_POS_X(3), UI_POS_Y(0)},
        17,  // Max option length chars   "USB+FM(Wefax Apt)"
        {
            // Using common messages from freqman_ui.cpp In HF USB , Here  we only need USB Audio demod, + post-FM demod fsubcarrier FM tone to get APT signal.
        }};

    OptionsField zoom_config{
        {UI_POS_X_RIGHT(7), UI_POS_Y(0)},
        7,
        {{"ZOOM x1", (int)AMSpectrumZoomOption::X1},
         {"ZOOM x2", (int)AMSpectrumZoomOption::X2},
         {"ZOOM x3", (int)AMSpectrumZoomOption::X3},
         {"ZOOM x4", (int)AMSpectrumZoomOption::X4}}};
};

class NBFMOptionsView : public View {
   public:
    NBFMOptionsView(Rect parent_rect, const Style* style);

   private:
    Text label_config{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "BW",
    };
    OptionsField options_config{
        {UI_POS_X(3), UI_POS_Y(0)},
        3,  // Max option length
        {
            // Using common messages from freqman_ui.cpp
        }};

    Text text_squelch{
        {UI_POS_X(7), UI_POS_Y(0), UI_POS_WIDTH(8), UI_POS_HEIGHT(1)},
        "SQ   /99"};
    NumberField field_squelch{
        {UI_POS_X(10), UI_POS_Y(0)},
        2,
        {0, 99},
        1,
        ' ',
    };
};

class WFMOptionsView : public View {
   public:
    WFMOptionsView(AnalogAudioView* view, Rect parent_rect, const Style* style);
    void update_stereo_status(bool enabled, bool locked, uint8_t blend_pct);
    void update_rds_ps(const std::string& ps);

   private:
    Text label_config{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "BW",
    };
    OptionsField options_config{
        {UI_POS_X(3), UI_POS_Y(0)},
        4,  // Max option length
        {
            // Using common messages from freqman_ui.cpp
        }};
    OptionsField options_stereo{
        {UI_POS_X(8), UI_POS_Y(0)},
        4,
        {
            {"MONO", 0},
            {"ST  ", 1},
        }};
    Text text_stereo_status{
        {UI_POS_X(13), UI_POS_Y(0), UI_POS_WIDTH(7), UI_POS_HEIGHT(1)},
        ""};
    Text text_rds_ps{
        {UI_POS_X(21), UI_POS_Y(0), UI_POS_WIDTH(9), UI_POS_HEIGHT(1)},
        ""};
};

class WFMAMAptOptionsView : public View {
   public:
    WFMAMAptOptionsView(Rect parent_rect, const Style* style);

   private:
    Text label_config{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "BW",
    };
    OptionsField options_config{
        {UI_POS_X(3), UI_POS_Y(0)},
        16,  // Max option char length "80k-NOAA Apt LPF" , example.
        {
            // Using common messages from freqman_ui.cpp
        }};
};

class SPECOptionsView : public View {
   public:
    SPECOptionsView(AnalogAudioView* view, Rect parent_rect, const Style* style);

   private:
    Text label_config{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "BW",
    };
    OptionsField options_config{
        {UI_POS_X(3), UI_POS_Y(0)},
        4,
        {
            {"20m ", 20000000},
            {"10m ", 10000000},
            {" 5m ", 5000000},
            {" 2m ", 2000000},
            {" 1m ", 1000000},
            {"500k", 500000},
            {"100k", 100000},
        }};

    Text text_speed{
        {UI_POS_X(9), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)},
        "SP"};
    NumberField field_speed{
        {UI_POS_X(12), UI_POS_Y(0)},
        2,
        {0, 63},
        1,
        ' ',
    };
    // CLS: classic spectrum. FST: the spectrum analyzer engine (windowed,
    // power averaged FFT, no DC spike on H1), SP sets the speed as in CLS
    // and the averaging.
    OptionsField options_sweep{
        {UI_POS_X(15), UI_POS_Y(0)},
        3,
        {
            {"CLS", 0},
            {"FST", 1},
        }};
    Text text_rx_cal{
        {UI_POS_X(19), UI_POS_Y(0), UI_POS_WIDTH(11), UI_POS_HEIGHT(1)},  // 18 (x col.) x char_size,  12 (length) x 8 blanking space to delete previous chars.
        "Rx_IQ_CAL  "};
    NumberField field_rx_iq_phase_cal{
        {screen_width - 2 * 8, UI_POS_Y(0)},
        2,
        {0, 63},  // 5 or 6 bits IQ CAL phase adjustment (range updated later)
        1,
        ' ',
    };
};

class AnalogAudioView : public View {
   public:
    AnalogAudioView(NavigationView& nav);
    AnalogAudioView(NavigationView& nav, ReceiverModel::settings_t override);
    AnalogAudioView(const AnalogAudioView&) = delete;
    AnalogAudioView& operator=(const AnalogAudioView&) = delete;
    ~AnalogAudioView();

    void set_parent_rect(Rect new_parent_rect) override;
    void focus() override;

    std::string title() const override { return "Audio RX"; };

    size_t get_spec_bw_index();
    void set_spec_bw(size_t index, uint32_t bw);

    uint16_t get_spec_trigger();
    void set_spec_trigger(uint16_t trigger);

    uint8_t get_spec_sweep();
    void set_spec_sweep(uint8_t sweep);

    uint8_t get_spec_iq_phase_calibration_value();
    void set_spec_iq_phase_calibration_value(uint8_t cal_value);

    bool get_wfm_stereo() const { return wfm_stereo != 0; }
    void set_wfm_stereo(bool enabled);

    uint8_t get_zoom_factor(uint8_t mode);
    void set_zoom_factor(uint8_t mode, uint8_t zoom);

    uint8_t get_previous_AM_mode_option();
    void set_previous_AM_mode_option(uint8_t mode);

    uint8_t get_previous_zoom_option();
    void set_previous_zoom_option(uint8_t zoom);

#ifdef PRALINE
    Button button_pro{{UI_POS_X(12), UI_POS_Y(2), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)}, "PRO"};
    void on_show_options_praline();
#endif

   private:
    static constexpr ui::Dim header_height = 4 * 16;
    static constexpr size_t kStepButtonCount = 7;

    NavigationView& nav_;
    RxRadioState radio_state_{};
    uint8_t iq_phase_calibration_value{15};  // initial default RX IQ phase calibration value , used for both max2837 & max2839
    uint8_t zoom_factor_am{0};
    uint8_t zoom_factor_amfm{0};
    uint8_t previous_AM_mode_option{0};
    uint8_t previous_zoom{0};
    uint8_t wfm_stereo{1};
    bool stereo_locked{false};
    uint8_t stereo_blend_pct{0};
    WFMOptionsView* wfm_options_view{nullptr};

    // WFM RDS decoded state (cleared on frequency/mode change)
    bool rds_active{false};
    bool rds_ps_valid{false};
    bool rds_rt_valid{false};
    uint16_t rds_pi{0};
    uint32_t rds_generation{0};
    int8_t rds_last_ab{-1};
    char rds_ps[9]{};
    char rds_rt[65]{};
    static constexpr int32_t sliding_limit_zoom_x1 = 70000;
    static constexpr int32_t sliding_limit_zoom_x2 = 35000;
    static constexpr int32_t sliding_limit_zoom_x3 = 17500;
    static constexpr int32_t sliding_limit_zoom_x4 = 8500;
    rf::Frequency sliding_center_frequency{0};
    bool sliding_enabled{false};

    app_settings::SettingsManager settings_{
        "rx_audio",
        app_settings::Mode::RX,
        {
            {"iq_phase_calibration"sv, &iq_phase_calibration_value},  // we are saving and restoring that CAL from Settings.
            {"zoom_factor_am"sv, &zoom_factor_am},                    // we are saving and restoring AM ZOOM factor from Settings.
            {"zoom_factor_amfm"sv, &zoom_factor_amfm},                // we are saving and restoring AMFM ZOOM factor from Settings.
            {"previous_AM_mode_option"sv, &previous_AM_mode_option},  // we are saving and restoring AMFM ZOOM factor from Settings.
            {"previous_zoom"sv, &previous_zoom},                      // we are saving and restoring AMFM ZOOM factor from Settings.
            {"spec_sweep"sv, &spec_sweep},                            // SPEC: 0 classic spectrum, 1 spectrum analyzer engine
            {"wfm_stereo"sv, &wfm_stereo},                            // WFM: 0 mono, 1 stereo
        }};

    const Rect options_view_rect{UI_POS_X(0), UI_POS_Y(1), UI_POS_MAXWIDTH, UI_POS_HEIGHT(1)};
    const Rect nbfm_view_rect{UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH(18), UI_POS_HEIGHT(1)};

    size_t spec_bw_index = 0;
    uint32_t spec_bw = 20000000;
    uint16_t spec_trigger = 63;
    uint8_t spec_sweep = 0;

    // SPEC with the spectrum analyzer engine (see spec_an_shared.hpp), only
    // allocated while in use. Lines go to the waterfall at the classic rate
    // for the BW and SP, each the average of its own whole sweeps, in the
    // classic 256 bin layout.
    static constexpr uint16_t spec_points = 256;
    static constexpr uint32_t spec_lines = 4;  // per frame at most, as the classic FIFO
    struct SpecSweep {
        spec_an::Sweep sweep{};
        std::array<uint8_t, spec_points> power{};                         // the sweep in progress, by point
        std::array<int16_t, spec_points> bin_point{};                     // display bin to nearest swept point, -1 if not swept
        std::array<std::array<uint16_t, spec_points>, spec_lines> sum{};  // whole sweeps, by display bin
        std::array<uint16_t, spec_lines> sweeps{};                        // in each sum
        uint8_t next_acc{0};                                              // sum the next sweep goes into
        int16_t level_offset{0};                                          // to the classic noise level at this SP
        uint32_t line_samples{0};                                         // the classic takes (SP + 1) DMA buffers per line
        uint32_t samples{0};                                              // received since the last line
        systime_t frame_at{0};
        ChannelSpectrum line{};
    };
    std::unique_ptr<SpecSweep> spec_an_sweep{};

    RSSI rssi{
        {UI_POS_X(21), 0, UI_POS_WIDTH_REMAINING(21) - UI_POS_WIDTH(2), 4}};

    Channel channel{
        {UI_POS_X(21), 5, UI_POS_WIDTH_REMAINING(21) - UI_POS_WIDTH(2), 4}};

    Audio audio{
        {UI_POS_X(21), 10, UI_POS_WIDTH_REMAINING(21) - UI_POS_WIDTH(2), 4}};

    RxFrequencyField field_frequency{
        {UI_POS_X(5), UI_POS_Y(0)},
        nav_};

    LNAGainField field_lna{
        {UI_POS_X(15), UI_POS_Y(0)}};

    VGAGainField field_vga{
        {UI_POS_X(18), UI_POS_Y(0)}};

    OptionsField options_modulation{
        {UI_POS_X(0), UI_POS_Y(0)},
        4,
        {
            {" AM ", toUType(ReceiverModel::Mode::AMAudio)},
            {"NFM ", toUType(ReceiverModel::Mode::NarrowbandFMAudio)},
            {"WFM ", toUType(ReceiverModel::Mode::WidebandFMAudio)},
            {"SPEC", toUType(ReceiverModel::Mode::SpectrumAnalysis)},
            {"AMFM", toUType(ReceiverModel::Mode::AMAudioFMApt)},  // Added to handle  HF  WeatherFax , SSB (USB demod) + Tone_Subcarrier FM demod
            {"FMAM", toUType(ReceiverModel::Mode::WFMAudioAMApt)}  // Added to handle  SAT NOAA APT
        }};

    AudioVolumeField field_volume{
        {screen_width - 2 * 8, UI_POS_Y(0)}};

    Text text_ctcss{
        {UI_POS_X(16), UI_POS_Y(1), UI_POS_WIDTH(14), UI_POS_HEIGHT(1)},
        ""};

    std::unique_ptr<Widget> options_widget{};

    RecordView record_view{
        {UI_POS_X(0), UI_POS_Y(2), UI_POS_MAXWIDTH, UI_POS_HEIGHT(1)},
        u"AUD",
        u"AUDIO",
        RecordView::FileType::WAV,
        4096,
        4};

    std::array<Button, kStepButtonCount> step_buttons{};
    uint8_t step_alt_mask{0};

    Text text_rds_bar{
        {UI_POS_X(0), header_height, UI_POS_MAXWIDTH, UI_POS_HEIGHT(1)},
        ""};

    spectrum::WaterfallView waterfall{true};

    void update_step_buttons(rf::Frequency step);
    void reset_rds_state();
    void update_rds_ui();
    void update_waterfall_layout();

    void on_baseband_bandwidth_changed(uint32_t bandwidth_hz);
    void on_modulation_changed(ReceiverModel::Mode modulation);
    void on_show_options_frequency();
    void on_show_options_rf_gain();
    void on_show_options_modulation();
    void on_frequency_step_changed(rf::Frequency f);
    void on_reference_ppm_correction_changed(int32_t v);

    void remove_options_widget();
    void set_options_widget(std::unique_ptr<Widget> new_widget);

    void update_modulation(ReceiverModel::Mode modulation);

    bool spec_sweep_wanted() const;
    void start_spec_sweep();
    void stop_spec_sweep();
    void on_spec_slice(const SpecAnSliceMessage& message);
    void on_waterfall_frame();

    void handle_coded_squelch(uint32_t value);
    void handle_stereo_status(bool locked, uint8_t blend_pct);
    void handle_rds_group(const RDSGroupMessage& message);

    void on_freqchg(int64_t freq);
    bool on_frequency_changed(rf::Frequency frequency);
    void set_frequency_absolute(rf::Frequency frequency);
    int32_t sliding_limit() const;
    int32_t sliding_flip_offset() const;
    void reset_sliding_frequency(ReceiverModel::Mode modulation);

    MessageHandlerRegistration message_handler_coded_squelch{
        Message::ID::CodedSquelch,
        [this](const Message* p) {
            const auto message = *reinterpret_cast<const CodedSquelchMessage*>(p);
            this->handle_coded_squelch(message.value);
        }};

    MessageHandlerRegistration message_handler_stereo_status{
        Message::ID::WFMStereoStatus,
        [this](const Message* p) {
            const auto message = *reinterpret_cast<const WFMStereoStatusMessage*>(p);
            this->handle_stereo_status(message.locked, message.blend_pct);
        }};

    MessageHandlerRegistration message_handler_rds{
        Message::ID::RdsData,
        [this](const Message* p) {
            const auto message = *reinterpret_cast<const RDSGroupMessage*>(p);
            this->handle_rds_group(message);
        }};

    MessageHandlerRegistration message_handler_spec_captured{
        Message::ID::SpecAnCaptured,
        [this](const Message* const p) {
            if (this->spec_an_sweep)
                this->spec_an_sweep->sweep.on_captured(*reinterpret_cast<const SpecAnCapturedMessage*>(p));
        }};

    MessageHandlerRegistration message_handler_spec_slice{
        Message::ID::SpecAnSlice,
        [this](const Message* const p) {
            this->on_spec_slice(*reinterpret_cast<const SpecAnSliceMessage*>(p));
        }};

    MessageHandlerRegistration message_handler_freqchg{
        Message::ID::FreqChangeCommand,
        [this](Message* const p) {
            const auto message = static_cast<const FreqChangeCommandMessage*>(p);
            this->on_freqchg(message->freq);
        }};
};

} /* namespace ui */

#endif /*__ANALOG_AUDIO_APP_H__*/
