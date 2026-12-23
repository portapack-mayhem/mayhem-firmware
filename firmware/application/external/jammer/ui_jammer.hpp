/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2025 RocketGod - Added modes from my Flipper Zero RF Jammer App - https://betaskynet.com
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

#include "ui.hpp"
#include "ui_language.hpp"
#include "ui_widget.hpp"
#include "ui_navigation.hpp"
#include "ui_tabview.hpp"
#include "transmitter_model.hpp"
#include "message.hpp"
#include "jammer.hpp"
#include "lfsr_random.hpp"
#include "radio_state.hpp"
#include "app_settings.hpp"

using namespace jammer;

namespace ui::external_app::jammer {

class RangeView : public View {
   public:
    RangeView(NavigationView& nav);

    void focus() override;
    void paint(Painter& painter) override;

    jammer_range_t frequency_range{false, 0, 0};
    uint32_t width{};
    rf::Frequency center{};

    Checkbox check_enabled{
        {1 * 8, 4},
        12,
        "Enable range"};

    Button button_load_range{
        {18 * 8, 4, 12 * 8, 24},
        "Load range"};

    Button button_start{
        {UI_POS_X(0), 11 * 8, 11 * 8, 28},
        ""};

    Button button_stop{
        {19 * 8, 11 * 8, 11 * 8, 28},
        ""};

    Button button_center{
        {76, 4 * 15 - 4, 11 * 8, 28},
        ""};

    Button button_width{
        {76, 8 * 15, 11 * 8, 28},
        ""};

    void update_start(rf::Frequency f);
    void update_stop(rf::Frequency f);
    void update_center(rf::Frequency f);
    void update_width(uint32_t w);

   private:
    const Style& style_info = *Theme::getInstance()->fg_medium;

    Labels labels{
        {{2 * 8, 8 * 8 + 4}, LanguageHelper::currentMessages[LANG_START], Theme::getInstance()->fg_light->foreground},
        {{23 * 8, 8 * 8 + 4}, LanguageHelper::currentMessages[LANG_STOP], Theme::getInstance()->fg_light->foreground},
        {{12 * 8, 5 * 8 - 4}, "Center", Theme::getInstance()->fg_light->foreground},
        {{12 * 8 + 4, 13 * 8}, "Width", Theme::getInstance()->fg_light->foreground}};
};

class JammerView : public View {
   public:
    JammerView(NavigationView& nav);
    ~JammerView();

    JammerView(const JammerView&) = delete;
    JammerView(JammerView&&) = delete;
    JammerView& operator=(const JammerView&) = delete;
    JammerView& operator=(JammerView&&) = delete;

    void focus() override;

    std::string title() const override { return "Jammer TX"; };

   private:
    NavigationView& nav_;
    TxRadioState radio_state_{
        0 /* frequency */,
        3500000 /* bandwidth */,
        3072000 /* sampling rate */
    };

    void start_tx();
    void on_timer();
    void stop_tx();
    bool update_config();
    void set_jammer_channel(uint32_t i, uint32_t width, uint64_t center, uint32_t duration);
    void on_retune(const rf::Frequency freq, const uint32_t range);

    JammerChannel* jammer_channels = (JammerChannel*)shared_memory.bb_data.data;
    bool jamming{false};
    bool cooling{false};
    uint16_t seconds{0};
    int16_t mscounter{0};
    lfsr_word_t lfsr_v{1};

    // Persisted settings (#2881). Defaults mirror the app's original defaults,
    // so a first run (no settings file) behaves exactly as before. These must
    // be declared before settings_ so they are constructed before it loads
    // into them, and are written back from the widgets in the destructor.
    int32_t setting_type_{3};
    int32_t setting_speed_{3};
    int32_t setting_hop_{0};
    int32_t setting_timetx_{30};
    int32_t setting_timepause_{0};
    int32_t setting_jitter_{0};
    bool setting_range_en_[3]{true, false, false};
    int64_t setting_range_center_[3]{315'000'000, 0, 0};
    uint32_t setting_range_width_[3]{1'000'000, 0, 0};

    app_settings::SettingsManager settings_{
        "tx_jammer",
        app_settings::Mode::TX,
        {{"type", &setting_type_},
         {"speed", &setting_speed_},
         {"hop", &setting_hop_},
         {"timetx", &setting_timetx_},
         {"timepause", &setting_timepause_},
         {"jitter", &setting_jitter_},
         {"r1_en", &setting_range_en_[0]},
         {"r2_en", &setting_range_en_[1]},
         {"r3_en", &setting_range_en_[2]},
         {"r1_center", &setting_range_center_[0]},
         {"r2_center", &setting_range_center_[1]},
         {"r3_center", &setting_range_center_[2]},
         {"r1_width", &setting_range_width_[0]},
         {"r2_width", &setting_range_width_[1]},
         {"r3_width", &setting_range_width_[2]}}};

    const Style& style_val = *Theme::getInstance()->fg_green;
    const Style& style_cancel = *Theme::getInstance()->fg_red;

    RangeView view_range_a{nav_};
    RangeView view_range_b{nav_};
    RangeView view_range_c{nav_};

    std::array<RangeView*, 3> range_views{{&view_range_a, &view_range_b, &view_range_c}};

    TabView tab_view{
        {"Range 1", Theme::getInstance()->bg_darkest->foreground, range_views[0]},
        {"Range 2", Theme::getInstance()->bg_darkest->foreground, range_views[1]},
        {"Range 3", Theme::getInstance()->bg_darkest->foreground, range_views[2]},
    };

    Labels labels{
        {{2 * 8, 23 * 8}, "Type:", Theme::getInstance()->fg_light->foreground},
        {{1 * 8, 25 * 8}, "Speed:", Theme::getInstance()->fg_light->foreground},
        {{3 * 8, 27 * 8}, "Hop:", Theme::getInstance()->fg_light->foreground},
        {{4 * 8, 29 * 8}, "TX:", Theme::getInstance()->fg_light->foreground},
        {{1 * 8, 31 * 8}, "Sleep:", Theme::getInstance()->fg_light->foreground},
        {{UI_POS_X(0), 33 * 8}, "Jitter:", Theme::getInstance()->fg_light->foreground},
        {{11 * 8, 29 * 8}, "Secs.", Theme::getInstance()->fg_light->foreground},
        {{11 * 8, 31 * 8}, "Secs.", Theme::getInstance()->fg_light->foreground},
        {{11 * 8, 33 * 8}, "/60", Theme::getInstance()->fg_light->foreground},
        {{2 * 8, 35 * 8}, "Gain:", Theme::getInstance()->fg_light->foreground},
        {{11 * 8, 35 * 8}, "A:", Theme::getInstance()->fg_light->foreground}};

    OptionsField options_type{
        {7 * 8, 23 * 8},
        8,
        {{"Rand FSK", 0},
         {"FM tone", 1},
         {"CW sweep", 2},
         {"Noise", 3},
         {"Sine", 4},
         {"Square", 5},
         {"Sawtooth", 6},
         {"Triangle", 7},
         {"Chirp", 8},
         {"Gauss", 9},
         {"Brute", 10}}};

    Text text_range_number{
        {16 * 8, 23 * 8, 2 * 8, 16},
        "--"};
    Text text_range_total{
        {18 * 8, 23 * 8, 3 * 8, 16},
        "/--"};

    OptionsField options_speed{
        {7 * 8, 25 * 8},
        6,
        {{"10Hz  ", 10},
         {"100Hz ", 100},
         {"1kHz  ", 1000},
         {"10kHz ", 10000},
         {"100kHz", 100000}}};

    OptionsField options_hop{
        {7 * 8, 27 * 8},
        5,
        {{"Off   ", 0},
         {"10ms ", 1},
         {"50ms ", 5},
         {"100ms", 10},
         {"1s   ", 100},
         {"2s   ", 200},
         {"5s   ", 500},
         {"10s  ", 1000}}};

    NumberField field_timetx{
        {7 * 8, 29 * 8},
        3,
        {1, 180},
        1,
        ' ',
    };

    NumberField field_timepause{
        {8 * 8, 31 * 8},
        2,
        {0, 60},
        1,
        ' ',
    };

    NumberField field_jitter{
        {8 * 8, 33 * 8},
        2,
        {0, 60},
        1,
        ' ',
    };

    NumberField field_gain{
        {8 * 8, 35 * 8},
        2,
        {0, 47},
        1,
        ' ',
    };

    NumberField field_amp{
        {13 * 8, 35 * 8},
        1,
        {0, 1},
        1,
        ' ',
    };

    Button button_transmit{
        {148, 216, 80, 80},
        LanguageHelper::currentMessages[LANG_START]};

    MessageHandlerRegistration message_handler_retune{
        Message::ID::Retune,
        [this](Message* const p) {
            const auto message = static_cast<const RetuneMessage*>(p);
            this->on_retune(message->freq, message->range);
        }};

    MessageHandlerRegistration message_handler_frame_sync{
        Message::ID::DisplayFrameSync,
        [this](const Message* const) {
            this->on_timer();
        }};
};

}  // namespace ui::external_app::jammer
