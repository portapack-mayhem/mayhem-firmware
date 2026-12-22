#ifndef __UI_TEMPEST_RX_HPP__
#define __UI_TEMPEST_RX_HPP__

#include <cstddef>
#include <cstdint>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::tempest_rx {

class TempestCanvasWidget : public Widget {
   public:
    explicit TempestCanvasWidget(Rect parent_rect)
        : Widget{parent_rect} {}

    TempestCanvasWidget(const TempestCanvasWidget&) = delete;
    TempestCanvasWidget& operator=(const TempestCanvasWidget&) = delete;

    void paint(Painter& painter) override;
    void render_slice(uint8_t slice_idx, const uint8_t* data_4x128, uint8_t pal_idx, int32_t skew);
};

class TempestRxView : public View {
   public:
    explicit TempestRxView(NavigationView& nav);
    ~TempestRxView();

    TempestRxView(const TempestRxView&) = delete;
    TempestRxView& operator=(const TempestRxView&) = delete;

    void focus() override;
    void on_show() override;
    void on_hide() override;
    std::string title() const override { return "TEMPEST RX"; }

   private:
    static constexpr uint32_t kFs = 6000000u;
    static constexpr uint32_t kBw = 6000000u;
    static constexpr size_t kPresetCount = 10u;

    enum class ScanMode : uint8_t {
        Off = 0,
        Harmonics = 1,
        Band = 2,
    };

    void populate_options();
    void send_baseband_msg(const Message& msg);
    void apply_preset_harmonic(bool tune_rf);
    void send_rx_config(bool clear_fb, bool reset_scan);
    void tune_frequency(rf::Frequency f);
    void start_scan(ScanMode mode);
    void stop_scan(bool apply_best);
    void step_scan();
    void on_frame_sync();
    void refresh_info();

    NavigationView& nav_;

    RxRadioState radio_state_{
        445500000u,
        kBw,
        kFs};

    uint8_t mode_idx_{6u};
    uint8_t harm_num_{3u};
    uint8_t avg_idx_{2u};
    uint8_t pal_idx_{0u};
    int32_t h_off_dhz_{0};
    int32_t v_off_chz_{0};
    int32_t x_shift_{0};
    int32_t y_shift_{0};
    int32_t skew_{0};
    uint8_t skew_step_idx_{0u};

    app_settings::SettingsManager settings_{
        "rx_tempest",
        app_settings::Mode::RX,
        {
            {"mode"sv, &mode_idx_},
            {"harm"sv, &harm_num_},
            {"avg"sv, &avg_idx_},
            {"pal"sv, &pal_idx_},
            {"xsh"sv, &x_shift_},
            {"ysh"sv, &y_shift_},
            {"skew"sv, &skew_},
        }};

    rf::Frequency cur_freq_{445500000u};
    uint8_t slice_cursor_{0u};
    uint16_t live_score_{0u};
    bool syncing_{false};
    bool visible_{false};

    ScanMode scan_mode_{ScanMode::Off};
    uint8_t scan_dwell_{0u};
    uint8_t scan_harm_{1u};
    uint32_t scan_freq_hz_{100000000u};
    rf::Frequency best_freq_{445500000u};
    uint16_t best_score_{0u};

    FrequencyField field_freq{
        {UI_POS_X(0), UI_POS_Y(0)},
        {10000000, 2400000000}};
    Text lbl_lna{{UI_POS_X(11), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "L:"};
    NumberField field_lna{
        {UI_POS_X(13), UI_POS_Y(0)},
        2,
        {0, 40},
        8,
        ' '};
    Text lbl_vga{{UI_POS_X(16), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "V:"};
    NumberField field_vga{
        {UI_POS_X(18), UI_POS_Y(0)},
        2,
        {0, 62},
        2,
        ' '};
    Text lbl_amp{{UI_POS_X(21), UI_POS_Y(0), UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "A:"};
    OptionsField field_amp{
        {UI_POS_X(23), UI_POS_Y(0)},
        3,
        {}};

    OptionsField field_mode{
        {UI_POS_X(0), UI_POS_Y(1) + 1},
        11,
        {}};
    Text lbl_x{{UI_POS_X(11), UI_POS_Y(1) + 1, UI_POS_WIDTH(1), UI_POS_HEIGHT(1)}, "x"};
    NumberField field_harm{
        {UI_POS_X(12), UI_POS_Y(1) + 1},
        2,
        {1, 12},
        1,
        ' '};
    Text lbl_avg{{UI_POS_X(15), UI_POS_Y(1) + 1, UI_POS_WIDTH(4), UI_POS_HEIGHT(1)}, "Avg:"};
    OptionsField field_avg{
        {UI_POS_X(19), UI_POS_Y(1) + 1},
        3,
        {}};
    OptionsField field_pal{
        {UI_POS_X(23), UI_POS_Y(1) + 1},
        5,
        {}};

    Text lbl_h{{UI_POS_X(0), UI_POS_Y(2) + 2, UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "H:"};
    NumberField field_h_off{
        {UI_POS_X(2), UI_POS_Y(2) + 2},
        6,
        {-9999, 9999},
        1,
        ' '};
    Text lbl_v{{UI_POS_X(9), UI_POS_Y(2) + 2, UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "V:"};
    NumberField field_v_off{
        {UI_POS_X(11), UI_POS_Y(2) + 2},
        5,
        {-999, 999},
        1,
        ' '};
    Text lbl_xs{{UI_POS_X(17), UI_POS_Y(2) + 2, UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "X:"};
    NumberField field_x_shift{
        {UI_POS_X(19), UI_POS_Y(2) + 2},
        3,
        {0, 127},
        1,
        ' '};
    Text lbl_ys{{UI_POS_X(23), UI_POS_Y(2) + 2, UI_POS_WIDTH(2), UI_POS_HEIGHT(1)}, "Y:"};
    NumberField field_y_shift{
        {UI_POS_X(25), UI_POS_Y(2) + 2},
        3,
        {0, 127},
        1,
        ' '};

    Text lbl_skew{{UI_POS_X(0), UI_POS_Y(3) + 3, UI_POS_WIDTH(5), UI_POS_HEIGHT(1)}, "Skew:"};
    NumberField field_skew{
        {UI_POS_X(5), UI_POS_Y(3) + 3},
        5,
        {-1024, 1024},
        1,
        ' '};
    Text lbl_skew_step{{UI_POS_X(12), UI_POS_Y(3) + 3, UI_POS_WIDTH(5), UI_POS_HEIGHT(1)}, "Step:"};
    OptionsField field_skew_step{
        {UI_POS_X(17), UI_POS_Y(3) + 3},
        3,
        {}};

    Button button_scan_harm{
        {UI_POS_X(0), UI_POS_Y(4) + 5, UI_POS_WIDTH(10), 20},
        "Scan Harm"};
    Button button_scan_band{
        {UI_POS_X(11), UI_POS_Y(4) + 5, UI_POS_WIDTH(10), 20},
        "Scan Band"};
    Button button_zero{
        {UI_POS_X(22), UI_POS_Y(4) + 5, UI_POS_WIDTH_REMAINING(22), 20},
        "Zero"};

    Text text_info{{UI_POS_X(0), UI_POS_Y(6), UI_POS_MAXWIDTH, 16}, ""};

    TempestCanvasWidget canvas{
        {UI_POS_X(0), UI_POS_Y(7), UI_POS_MAXWIDTH, UI_POS_HEIGHT_REMAINING(8)}};

    MessageHandlerRegistration message_handler_frame_sync{
        Message::ID::DisplayFrameSync,
        [this](const Message* const) {
            on_frame_sync();
        }};
};

}  // namespace ui::external_app::tempest_rx

#endif
