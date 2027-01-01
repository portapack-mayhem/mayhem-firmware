/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#ifndef _UI_RECON_SETTINGS
#define _UI_RECON_SETTINGS

#include "operacake_manager.hpp"
#include "serializer.hpp"
#include "ui.hpp"
#include "ui_widget.hpp"
#include "ui_tabview.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "string_format.hpp"

// 1Mhz helper
#ifdef OneMHz
#undef OneMHz
#endif
#define OneMHz 1000000

// main app mode
#define RECON_MATCH_CONTINUOUS 0
#define RECON_MATCH_SPARSE 1

// repeater mode
#define RECON_REPEAT_AND_DELETE 0
#define RECON_REPEAT_AND_KEEP 1

// steps of the wait and lock times in ms, not shorter than the longest level measurement (see level_time_options())
#define STATS_UPDATE_INTERVAL 100

// default time to measure the level of a frequency in ms: 50 still catches a pulsed signal (DMR) at each pass
#define RECON_DEF_LEVEL_TIME 50

// maximum lock duration
#define RECON_MAX_LOCK_DURATION 9900
#define RECON_DEF_SQUELCH -14

// default number of match to have a lock
#define RECON_DEF_NB_MATCH 3
#define RECON_MIN_LOCK_DURATION 100   // have to be >= and a multiple of STATS_UPDATE_INTERVAL
#define RECON_DEF_WAIT_DURATION 1000  // will be incremented/decremented by STATS_UPDATE_INTERVAL steps

// recon settings nb params
#define RECON_SETTINGS_NB_PARAMS 7

namespace ui {

/* The antennas an Opera Cake selects in repeater mode. */
struct ReconOperaCake {
    bool enabled{false};
    uint8_t board{0};
    uint8_t rx_port{operacake::PA1};
    uint8_t tx_port{operacake::PA2};
};

class ReconSetupViewMain : public View {
   public:
    ReconSetupViewMain(NavigationView& nav, Rect parent_rect, std::string input_file, std::string output_file);
    void save(std::string& input_file, std::string& output_file);
    void focus() override;

   private:
    std::string _input_file{"RECON"};
    std::string _output_file{"RECON_RESULTS"};

    Button button_input_file{
        {1 * 8, 12, 18 * 8, 22},
        "select input file"};
    Text text_input_file{
        {1 * 8, 4 + 2 * 16, 18 * 8, 22},
        "RECON"};

    Button button_choose_output_file{
        {1 * 8, 4 * 16 - 8, 18 * 8, 22},
        "select output file"};

    Button button_choose_output_name{
        {1 * 8, 5 * 16 - 2, 18 * 8, 22},
        "RECON_RESULTS"};

    Checkbox checkbox_autosave_freqs{
        {1 * 8, 7 * 16 - 4},
        3,
        "autosave freqs"};

    Checkbox checkbox_autostart_recon{
        {1 * 8, 9 * 16 - 4},
        3,
        "autostart recon"};

    Checkbox checkbox_clear_output{
        {1 * 8, 11 * 16 - 4},
        3,
        "clear output at start"};
};

class ReconSetupViewMore : public View {
   public:
    ReconSetupViewMore(NavigationView& nav, Rect parent_rect, uint32_t level_time);

    void save(uint32_t& level_time);

    void focus() override;

   private:
    Checkbox checkbox_load_freqs{
        {1 * 8, 4},
        3,
        "load freq",
        true};

    Checkbox checkbox_load_repeaters{
        {14 * 8, 4},
        3,
        "load repeater",
        true};

    Checkbox checkbox_load_ranges{
        {1 * 8, 34},
        3,
        "load range",
        true};

    Checkbox checkbox_load_hamradios{
        {14 * 8, 34},
        3,
        "load hamradio",
        true};

    Checkbox checkbox_update_ranges_when_recon{
        {1 * 8, 62},
        3,
        "auto update m-ranges"};

    Checkbox checkbox_auto_record_locked{
        {1 * 8, 92},
        3,
        "record locked periods"};

    Checkbox checkbox_repeat_recorded{
        {1 * 8, 122},
        0,
        ""};

    OptionsField field_repeat_file_mode{
        {4 * 8 + 3, 125},
        13,
        {{"repeat,delete", RECON_REPEAT_AND_DELETE},
         {"repeat,keep  ", RECON_REPEAT_AND_KEEP}}};

    Text text_repeat_nb{
        {20 * 8, 125, 3 * 8, 22},
        "nb:"};

    NumberField field_repeat_nb{
        {23 * 8, 125},
        2,
        {1, 99},
        1,
        ' ',
    };

    Checkbox checkbox_repeat_amp{
        {1 * 8, 152},
        3,
        "AMP,"};

    Text text_repeat_gain{
        {9 * 8, 156, 5 * 8, 22},
        "GAIN:"};

    NumberField field_repeat_gain{
        {14 * 8, 156},
        2,
        {0, 47},
        1,
        ' ',
    };

    Text text_repeat_delay{
        {16 * 8, 156, 8 * 8, 22},
        ", delay:"};

    NumberField field_repeat_delay{
        {24 * 8, 156},
        3,
        {0, 254},
        1,
        ' ',
    };

    Text text_level_time{
        {1 * 8, 182, 22 * 8, 16},
        "measure each freq for:"};

    OptionsField field_level_time;

    LevelTimeHelp help_level_time{
        {1 * 8, 198, UI_POS_WIDTH_REMAINING(1), 2 * 16}};
};

class ReconSetupViewOpera : public View {
   public:
    ReconSetupViewOpera(Rect parent_rect, const ReconOperaCake& opera);

    void save(ReconOperaCake& opera);

    void focus() override;

   private:
    Checkbox checkbox_enabled{
        {1 * 8, 12},
        3,
        "use Opera Cake"};

    Labels labels{
        {{1 * 8, 52}, "Board:", Theme::getInstance()->fg_light->foreground},
        {{1 * 8, 76}, "Receive on:", Theme::getInstance()->fg_light->foreground},
        {{1 * 8, 100}, "Repeat on:", Theme::getInstance()->fg_yellow->foreground},
        {{1 * 8, 140}, "Works with \"repeat\" in More.", Theme::getInstance()->fg_light->foreground},
        {{1 * 8, 160}, "When off, the Opera Cake app", Theme::getInstance()->fg_light->foreground},
        {{1 * 8, 176}, "settings select the antenna.", Theme::getInstance()->fg_light->foreground}};

    OptionsField options_board{
        {13 * 8, 52},
        5,
        {}};

    OptionsField options_rx;
    OptionsField options_tx;
};

class ReconSetupView : public View {
   public:
    ReconSetupView(NavigationView& nav, std::string _input_file, std::string _output_file, uint32_t& level_time, ReconOperaCake& opera);

    std::function<void(std::vector<std::string> messages)> on_changed{};

    void focus() override;

    std::string title() const override { return "Recon setup"; };

   private:
    NavigationView& nav_;

    std::string input_file{"RECON"};
    std::string output_file{"RECON_RESULTS"};

    Rect view_rect{0, 3 * 8, screen_width, 230};

    ReconSetupViewMain viewMain{nav_, view_rect, input_file, output_file};
    ReconSetupViewMore viewMore;
    ReconSetupViewOpera viewOpera;

    TabView tab_view{
        {"Main", Theme::getInstance()->fg_cyan->foreground, &viewMain},
        {"More", Theme::getInstance()->fg_green->foreground, &viewMore},
        {"Opera", Theme::getInstance()->fg_yellow->foreground, &viewOpera}};

    Button button_save{
        {UI_POS_X_CENTER(18), 255, UI_POS_WIDTH(18), 40},
        "SAVE"};
};

} /* namespace ui */

#endif
