/*
 * Copyright (C) 2026 Mayhem firmware contributors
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

/* M17 half-duplex digital voice (Codec 2 3200 bps) and SMS transceiver UI.
 * Coordinates the PM17 baseband image for RF I/O while presenting link
 * status, RSSI/audio meters, activity console, and persistent settings. */

#ifndef __UI_M17_H__
#define __UI_M17_H__

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_freq_field.hpp"
#include "ui_rssi.hpp"
#include "ui_widget.hpp"
#include "app_settings.hpp"
#include "radio_state.hpp"
#include "irq_controls.hpp"
#include "message.hpp"
#include "m17_common.hpp"

#include <string>

namespace ui::external_app::m17 {

constexpr const char* DEFAULT_SRC_CALL = "N0CALL";
constexpr const char* DEFAULT_DST_CALL = "@ALL";

struct M17Settings {
    std::string my_call{DEFAULT_SRC_CALL};
    std::string dst_call{DEFAULT_DST_CALL};
    std::string meta{};
    uint8_t can{0};
    uint8_t tx_gain{20};
    bool tx_amp{false};
    uint8_t mic_gain_x10{10};
    uint8_t rx_boost{4};
    bool filter_dst{false};
};

class M17ConfigView : public View {
   public:
    M17ConfigView(NavigationView& nav, M17Settings& settings);

    std::string title() const override { return "M17 Config"; }
    void focus() override { button_save.focus(); }
    void paint(Painter& painter) override;

   private:
    enum class FieldKind : uint8_t { SrcCall,
                                     DstCall,
                                     Meta };

    struct TextBind {
        Button M17ConfigView::*btn;
        std::string M17Settings::*dst;
        const char* fallback;
        uint8_t max_len;
        FieldKind kind;
    };

    static const TextBind BINDS[3];

    NavigationView& nav_;
    M17Settings& settings_;
    std::string draft_text_[3]{};
    std::string edit_buf_{};

    void apply_text_field(size_t idx);
    void on_button(Button& btn);

    Button button_src{
        {UI_POS_X(11), UI_POS_Y(0) + 4, UI_POS_WIDTH(12), UI_POS_HEIGHT(1) + 8},
        std::string{},
        false};
    Button button_dst{
        {UI_POS_X(11), UI_POS_Y(2) + 2, UI_POS_WIDTH(12), UI_POS_HEIGHT(1) + 8},
        std::string{},
        false};
    Button button_meta{
        {UI_POS_X(11), UI_POS_Y(4), UI_POS_WIDTH(18), UI_POS_HEIGHT(1) + 8},
        std::string{},
        false};
    NumberField field_can{
        {UI_POS_X(11), UI_POS_Y(6) - 2},
        2,
        {0, 15},
        1,
        ' '};
    Checkbox check_filter_dst{
        {UI_POS_X(1), UI_POS_Y(7) + 4},
        14,
        "RX Call Filter"};
    NumberField field_tx_gain{
        {UI_POS_X(11), UI_POS_Y(9) + 4},
        2,
        {0, 47},
        1,
        ' '};
    Checkbox check_tx_amp{
        {UI_POS_X(15), UI_POS_Y(9)},
        6,
        "TX Amp"};
    OptionsField options_mic_gain{
        {UI_POS_X(11), UI_POS_Y(11)},
        4,
        {{"x0.5", 5},
         {"x1.0", 10},
         {"x1.5", 15},
         {"x2.0", 20}}};
    OptionsField options_rx_boost{
        {UI_POS_X(11), UI_POS_Y(12) + 8},
        2,
        {{"x1", 1},
         {"x2", 2},
         {"x4", 4},
         {"x8", 8}}};
    Button button_save{
        {UI_POS_X_CENTER(10), UI_POS_Y_BOTTOM(3), UI_POS_WIDTH(10), UI_POS_HEIGHT(2)},
        "Save",
        false};
};

class M17Console : public Widget {
   public:
    explicit M17Console(Rect parent_rect)
        : Widget{parent_rect} {}

    void push(const char* text, bool active);
    void deactivate();
    void paint(Painter& painter) override;

   private:
    static constexpr size_t ROWS = 13;
    static constexpr size_t COLS = 30;
    uint8_t count_{0};
    uint8_t active_rows_{0};
    uint8_t head_{0};
    char lines_[ROWS][COLS]{};
};

class M17View : public View {
   public:
    explicit M17View(NavigationView& nav);
    ~M17View();

    M17View(const M17View&) = delete;
    M17View& operator=(const M17View&) = delete;

    void focus() override;
    std::string title() const override { return "M17"; }

   private:
    enum class RadioMode : uint8_t {
        Rx,
        TxVoice,
        TxVoiceStopping,
        TxSms,
    };

    static constexpr uint32_t RF_FS = 1536000;
    static constexpr uint32_t RF_BW = 1750000;
    static constexpr uint32_t FREQ_STEP_HZ = 12500;
    static constexpr uint32_t SMS_SETTLE_MS = 20;
    static constexpr uint32_t TX_VOICE_STOP_TIMEOUT_MS = 1500;
    static constexpr uint32_t TX_SMS_TIMEOUT_MS = 4000;
    static constexpr uint8_t META_UNLOGGED = 0xFF;
    static constexpr size_t SMS_FRAMING_BYTES = 3;  // 1 B PROTO_SMS + 2 B CRC16

    struct RxSession {
        bool voice_active;
        uint8_t meta_last_len;
        uint8_t meta_total;
        uint8_t meta_got;
        uint8_t hdr[::m17::LSF_HEADER_BYTES];  // DST/SRC/TYPE of the call shown in the status row
        char src[::m17::CALLSIGN_BUF_SIZE];
        char dst[::m17::CALLSIGN_BUF_SIZE];
        char meta[::m17::MAX_META_TEXT];
        char meta_last[::m17::MAX_META_TEXT];
    };

    NavigationView& nav_;
    RxRadioState radio_state_{433475000 /* M17 70cm simplex */, RF_BW, RF_FS};
    SwitchesState initial_switch_config_{};

    M17Settings cfg_{};
    app_settings::SettingsManager settings_{
        std::string_view{"trx_m17", 7},
        app_settings::Mode::RX,
        {
            {"my_call"sv, &cfg_.my_call},
            {"dst_call"sv, &cfg_.dst_call},
            {"meta"sv, &cfg_.meta},
            {"can"sv, &cfg_.can},
            {"tx_gain"sv, &cfg_.tx_gain},
            {"tx_amp"sv, &cfg_.tx_amp},
            {"mic_gain"sv, &cfg_.mic_gain_x10},
            {"rx_boost"sv, &cfg_.rx_boost},
            {"filter_dst"sv, &cfg_.filter_dst},
        }};

    RadioMode radio_mode_{RadioMode::Rx};
    bool applied_filter_{false};
    uint8_t applied_rx_boost_{4};
    uint8_t applied_call_[::m17::CALLSIGN_BYTES]{};
    systime_t tx_deadline_{0};
    std::string sms_draft_{};
    RxSession rx_{};

    // Row 0: Frequency + RF Gains + stacked RSSI / Audio (RX voice & TX mic) + Volume
    RxFrequencyField field_frequency{
        {UI_POS_X(0), UI_POS_Y(0)},
        nav_};
    RFAmpField field_rf_amp{
        {UI_POS_X(11), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(13), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(16), UI_POS_Y(0)}};
    RSSI rssi{
        {UI_POS_X(19), 1, UI_POS_WIDTH_REMAINING(21) - 4, 6}};
    Audio audio{
        {UI_POS_X(19), 9, UI_POS_WIDTH_REMAINING(21) - 4, 5}};
    AudioVolumeField field_volume{
        {UI_POS_X_RIGHT(2), UI_POS_Y(0)}};

    // Rows 1..2: Link status + callsigns (top) and CAN/FN/TX info (bottom)
    Text text_status{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_MAXWIDTH, UI_POS_HEIGHT(1)}};
    Text text_info{
        {UI_POS_X(0), UI_POS_Y(2), UI_POS_MAXWIDTH, UI_POS_HEIGHT(1)}};

    // Rows 3..4: PTT + SMS + Config buttons (88 + 4 + 80 + 4 + 64 = 240 px, 8 px margin around each label)
    Button button_ptt{
        {UI_POS_X(0), UI_POS_Y(3) + 2, UI_POS_WIDTH(11), UI_POS_HEIGHT(2) - 4},
        "PTT Voice",
        true};
    Button button_sms{
        {UI_POS_X(11) + 4, UI_POS_Y(3) + 2, UI_POS_WIDTH(10), UI_POS_HEIGHT(2) - 4},
        "Send SMS",
        false};
    Button button_cfg{
        {UI_POS_X_RIGHT(8), UI_POS_Y(3) + 2, UI_POS_WIDTH(8), UI_POS_HEIGHT(2) - 4},
        "Config",
        false};

    // Rows 5..bottom: Activity & SMS log (top separator line; active entry white, history light grey)
    M17Console console{
        {UI_POS_X(0), UI_POS_Y(5), UI_POS_MAXWIDTH, UI_POS_HEIGHT_REMAINING(6)}};

    void start_rx();
    void set_rx_idle();
    void apply_rx_config(bool force_rx = true);
    void start_tx(const std::string* sms = nullptr);
    void stop_tx_voice();
    void sanitize_settings();
    void set_status(const char* state, const char* src, const char* dst, const Style* style, bool log = false);
    void update_info_bar();
    void log_rx_voice(size_t meta_len);
    void log_sms(const char* prefix, const char* src, const char* dst, const uint8_t* text, size_t max_len, bool active);
    void flush_unlogged_voice();
    void handle_rx_meta(const uint8_t lsf[::m17::LSF_BYTES]);
    void on_rx_lsf(const M17RxEventMessage& msg);
    void on_rx_packet(const M17RxEventMessage& msg);
    void on_m17_event(const M17RxEventMessage& msg);
    void on_frame_sync();
    void on_button(Button& btn);
    void on_message(const Message& msg);

    struct MsgDispatch {
        M17View* self;
        void operator()(Message* const p) const { self->on_message(*p); }
    };

    MessageHandlerRegistration msg_handlers_[3]{
        {Message::ID::M17RxEvent, MsgDispatch{this}},
        {Message::ID::TXProgress, MsgDispatch{this}},
        {Message::ID::DisplayFrameSync, MsgDispatch{this}},
    };
};

}  // namespace ui::external_app::m17

#endif /* __UI_M17_H__ */
