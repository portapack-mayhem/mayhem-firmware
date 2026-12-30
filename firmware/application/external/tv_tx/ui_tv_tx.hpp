#ifndef __UI_TV_TX_HPP__
#define __UI_TV_TX_HPP__

#include <cstddef>
#include <cstdint>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "file.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::tv_tx {

class TvPreviewWidget : public Widget {
   public:
    explicit TvPreviewWidget(Rect parent_rect)
        : Widget{parent_rect} {}

    TvPreviewWidget(const TvPreviewWidget&) = delete;
    TvPreviewWidget& operator=(const TvPreviewWidget&) = delete;

    void set_source(const std::filesystem::path* path, bool use_bars, bool color_mode);
    void paint(Painter& painter) override;

   private:
    const std::filesystem::path* bmp_path_{nullptr};
    bool use_bars_{true};
    bool color_mode_{true};
};

class TvTxView : public View {
   public:
    explicit TvTxView(NavigationView& nav);
    ~TvTxView();

    TvTxView(const TvTxView&) = delete;
    TvTxView& operator=(const TvTxView&) = delete;

    void focus() override;
    std::string title() const override { return "TV TX"; }

   private:
    static constexpr uint32_t kTvFs = 10000000u;
    static constexpr uint32_t kTvBw = 10000000u;
    static constexpr size_t kImgW = 168u;
    static constexpr size_t kImgH = 126u;
    static constexpr size_t kChromaW = kImgW / 2u;

    void populate_options();
    void apply_channel_range(bool reset_default);
    void sync_freq_from_channel();
    bool inspect_bmp(const std::filesystem::path& path);
    bool upload_bmp_to_m4();
    void send_baseband_msg(const Message& msg);
    void send_tx_config(bool enable, bool load_bars);
    void start_tx();
    void stop_tx();
    void on_tx_progress(const TXProgressMessage* msg);
    void refresh_status();
    void refresh_ui();

    NavigationView& nav_;

    TxRadioState radio_state_{
        591250000u,
        kTvBw,
        kTvFs};

    uint8_t std_idx_{0u};
    uint8_t band_idx_{0u};
    uint8_t color_idx_{1u};
    int32_t ch_num_{36};

    app_settings::SettingsManager settings_{
        "tx_tv",
        app_settings::Mode::TX,
        {
            {"std"sv, &std_idx_},
            {"band"sv, &band_idx_},
            {"ch"sv, &ch_num_},
            {"color"sv, &color_idx_},
        }};

    std::filesystem::path bmp_path_{};
    uint32_t bmp_w_{0u};
    uint32_t bmp_h_{0u};
    uint16_t bmp_bpp_{0u};
    bool use_bars_{true};
    bool custom_freq_{false};

    rf::Frequency cur_freq_{591250000u};
    uint32_t frames_sent_{0u};
    bool transmitting_{false};
    bool syncing_{false};

    Text lbl_std{{UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)}, "Std:"};
    OptionsField field_std{
        {UI_POS_X(4), UI_POS_Y(0)},
        4,
        {}};
    Text lbl_gain{{UI_POS_X(10), UI_POS_Y(0), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)}, "TX:"};
    NumberField field_tx_gain{
        {UI_POS_X(13), UI_POS_Y(0)},
        2,
        {0, 47},
        1,
        ' '};
    Text lbl_amp{{UI_POS_X(17), UI_POS_Y(0), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)}, "AMP:"};
    OptionsField field_rf_amp{
        {UI_POS_X(21), UI_POS_Y(0)},
        3,
        {}};

    Text lbl_band{{UI_POS_X(0), UI_POS_Y(1) + 2, UI_POS_WIDTH(5), UI_POS_HEIGHT(1)}, "Band:"};
    OptionsField field_band{
        {UI_POS_X(5), UI_POS_Y(1) + 2},
        3,
        {}};
    Text lbl_ch{{UI_POS_X(10), UI_POS_Y(1) + 2, UI_POS_WIDTH(3), UI_POS_HEIGHT(1)}, "Ch:"};
    NumberField field_ch{
        {UI_POS_X(13), UI_POS_Y(1) + 2},
        2,
        {21, 69},
        1,
        '0'};
    Text lbl_col{{UI_POS_X(17), UI_POS_Y(1) + 2, UI_POS_WIDTH(4), UI_POS_HEIGHT(1)}, "Col:"};
    OptionsField field_color{
        {UI_POS_X(21), UI_POS_Y(1) + 2},
        3,
        {}};

    Text lbl_freq{{UI_POS_X(0), UI_POS_Y(2) + 4, UI_POS_WIDTH(5), UI_POS_HEIGHT(1)}, "Freq:"};
    FrequencyField field_freq{
        {UI_POS_X(5), UI_POS_Y(2) + 4},
        {30000000, 2400000000}};
    Text text_ch_info{{UI_POS_X(17), UI_POS_Y(2) + 4, UI_POS_WIDTH_REMAINING(17), UI_POS_HEIGHT(1)}, ""};

    Button button_load{
        {UI_POS_X(0), UI_POS_Y(4), UI_POS_WIDTH(14), 24},
        "Load BMP"};
    Button button_bars{
        {UI_POS_X(15), UI_POS_Y(4), UI_POS_WIDTH_REMAINING(15), 24},
        "Color Bars"};

    Text text_source{{UI_POS_X(0), UI_POS_Y(5) + 12, UI_POS_MAXWIDTH, 16}, ""};

    TvPreviewWidget preview{
        {UI_POS_X(0), UI_POS_Y(7), UI_POS_MAXWIDTH, UI_POS_HEIGHT_REMAINING(13)}};

    Text text_status{{UI_POS_X(0), UI_POS_Y_BOTTOM(6) + 4, UI_POS_MAXWIDTH, 16}, ""};

    Button button_tx{
        {UI_POS_X(4), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH_REMAINING(8), 32},
        "START"};

    MessageHandlerRegistration message_handler_tx_progress{
        Message::ID::TXProgress,
        [this](const Message* const p) {
            on_tx_progress(static_cast<const TXProgressMessage*>(p));
        }};
};

}  // namespace ui::external_app::tv_tx

#endif
