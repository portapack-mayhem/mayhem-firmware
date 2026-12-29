// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef __WFM_RX_VIEW_H__
#define __WFM_RX_VIEW_H__

#include "standalone_app.hpp"
#include "ui_standalone_receiver.hpp"
#include "wfm_rx_ipc.hpp"

#include "ui/ui_widget.hpp"
#include "ui/theme.hpp"
#include "ui/string_format.hpp"

#include <cstdint>

extern const standalone_application_api_t* _api;
extern uint16_t screen_height;
extern uint16_t screen_width;

class WfmRxView : public ui::View {
   public:
    WfmRxView(ui::Context& context, const ui::Rect parent_rect, WfmRxIPC& ipc);
    ~WfmRxView() override;

    ui::Context& context() const override { return context_; }
    void focus() override;

    void on_baseband_event();

   private:
    static constexpr const char* kBasebandPath = "/APPS/wfm_rx.ppbb";
    static constexpr rf::Frequency kDefaultFrequencyHz = 103'300'000LL;  // 103.3 MHz
    static constexpr uint32_t kDefaultBandwidthHz = 1'750'000U;

    ui::Context& context_;
    WfmRxIPC& ipc_;

    bool bb_running_{false};
    bool radio_running_{false};
    bool audio_muted_{false};
    bool rf_amp_{false};
    int8_t lna_db_{32};
    int8_t vga_db_{32};
    uint8_t bw_index_{0};
    bool stereo_en_{true};

    void start_receiver();
    void stop_receiver();
    void tune_frequency(rf::Frequency target_hz);
    void apply_gains();
    void push_baseband_config();
    void update_station_banner();
    void update_telemetry_ui();

    // Row 0: Classic Mayhem receiver top bar (Frequency, Amp, LNA, VGA, Vol)
    ui::FrequencyField field_frequency{{0, 0}};
    ui::Labels top_labels{
        {{11 * 8, 0}, "A", ui::Color::light_grey()},
        {{14 * 8, 0}, "L", ui::Color::light_grey()},
        {{18 * 8, 0}, "V", ui::Color::light_grey()},
        {{22 * 8, 0}, "Vol", ui::Color::light_grey()},
    };
    ui::RFAmpField field_rf_amp{{12 * 8, 0}};
    ui::LNAGainField field_lna{{15 * 8, 0}};
    ui::VGAGainField field_vga{{19 * 8, 0}};
    ui::AudioVolumeField field_volume{{26 * 8, 0}};

    // Row 1: Step, WFM Bandwidth, Stereo/Mono mode
    ui::Labels opt_labels{
        {{0 * 8, 22}, "Step", ui::Color::light_grey()},
        {{10 * 8, 22}, "BW", ui::Color::light_grey()},
        {{18 * 8, 22}, "Mode", ui::Color::light_grey()},
    };
    ui::OptionsField field_step{
        {5 * 8, 22},
        4,
        {{"10k", 10'000},
         {"50k", 50'000},
         {"100k", 100'000},
         {"200k", 200'000},
         {"1M", 1'000'000}}};
    ui::OptionsField field_bw{
        {13 * 8, 22},
        4,
        {{"200k", 0},
         {"180k", 1},
         {"80k", 2}}};
    ui::OptionsField field_stereo{
        {23 * 8, 22},
        6,
        {{"Stereo", 1},
         {"Mono", 0}}};

    // Row 2: Tuned frequency & stereo lock indicator
    ui::Text text_banner{{8, 48, 19 * 8, 16}, "WFM 103.3000 MHz"};
    ui::Text text_stereo_state{{21 * 8, 48, 8 * 8, 16}, "MONO"};

    // Row 3 & 4: Signal & Audio level bars
    ui::Text label_rf{{8, 74, 10 * 8, 16}, "Signal"};
    ui::LevelBar bar_rf{{8, 92, 224, 12}, ui::Color::green()};

    ui::Text label_audio{{8, 112, 10 * 8, 16}, "Audio"};
    ui::LevelBar bar_audio{{8, 130, 224, 12}, ui::Color::cyan()};

    // Row 5: Quick tuning & mute controls
    ui::Button btn_step_down{{8, 156, 52, 28}, "-0.1"};
    ui::Button btn_default_freq{{66, 156, 60, 28}, "103.3"};
    ui::Button btn_step_up{{132, 156, 52, 28}, "+0.1"};
    ui::Button btn_mute{{190, 156, 42, 28}, "Mute"};

    // Row 6: Baseband status & live M4 IPC telemetry
    ui::Text text_bb_status{{8, 200, 224, 16}, "BB: loading..."};
    ui::Text text_telemetry{{8, 220, 224, 16}, "Audio: 0  Blend: 0%"};
    ui::Text text_hint{{8, 250, 224, 16}, "SEL on freq: digit edit"};
};

#endif /* __WFM_RX_VIEW_H__ */
