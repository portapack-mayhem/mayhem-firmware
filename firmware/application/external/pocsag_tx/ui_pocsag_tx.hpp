/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#ifndef __POCSAG_TX_H__
#define __POCSAG_TX_H__

#include "ui.hpp"
#include "ui_widget.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_transmitter.hpp"
#include "bch_code.hpp"
#include "message.hpp"
#include "transmitter_model.hpp"
#include "app_settings.hpp"
#include "radio_state.hpp"
#include "pocsag.hpp"
#include "file.hpp"

using namespace pocsag;

namespace ui::external_app::pocsag_tx {

class POCSAGTXView : public View {
   public:
    POCSAGTXView(NavigationView& nav);
    ~POCSAGTXView();

    POCSAGTXView(const POCSAGTXView&) = delete;
    POCSAGTXView(POCSAGTXView&&) = delete;
    POCSAGTXView& operator=(const POCSAGTXView&) = delete;
    POCSAGTXView& operator=(POCSAGTXView&&) = delete;

    void focus() override;
    void paint(Painter&) override;

    std::string title() const override { return "POCSAG TX"; };

   private:
    std::string buffer{"PORTAPACK"};
    std::string message{};
    NavigationView& nav_;

    TxRadioState radio_state_{
        466175000 /* frequency */,
        1750000 /* bandwidth */,
        2280000 /* sampling rate */
    };

    // Last entered values, kept in the settings file together with the message (buffer).
    uint32_t address_{0};
    uint8_t bitrate_{1};   // 1200 bps
    uint8_t type_{2};      // Alphanumeric
    uint8_t function_{0};  // Function A
    uint8_t polarity_{0};  // Standard (CCIR Rec. 584)

    app_settings::SettingsManager settings_{
        "tx_pocsag",
        app_settings::Mode::TX,
        {
            {"address"sv, &address_},
            {"bitrate"sv, &bitrate_},
            {"type"sv, &type_},
            {"function"sv, &function_},
            {"polarity"sv, &polarity_},
            {"message"sv, &buffer},
        }};

    std::string preset_name{};

    BCHCode BCH_code{
        {1, 0, 1, 0, 0, 1},
        5,
        31,
        21,
        2};

    void on_set_text(NavigationView& nav);
    void on_tx_progress(const uint32_t progress, const bool done);
    void on_remete(const PocsagTosendMessage data);
    bool start_tx();

    void store_fields();
    void save_settings();

    void on_load_preset();
    void on_save_preset();
    void load_preset(const std::filesystem::path& path);
    void save_preset(const std::filesystem::path& path);

    Labels labels{
        {{3 * 8, 4 * 8}, "Bitrate:", Theme::getInstance()->fg_light->foreground},
        {{3 * 8, 6 * 8}, "Address:", Theme::getInstance()->fg_light->foreground},
        {{6 * 8, 8 * 8}, "Type:", Theme::getInstance()->fg_light->foreground},
        {{2 * 8, 10 * 8}, "Function:", Theme::getInstance()->fg_light->foreground},
        {{2 * 8, 12 * 8}, "Polarity:", Theme::getInstance()->fg_light->foreground},
        {{UI_POS_X(0), 14 * 8}, "Message:", Theme::getInstance()->fg_light->foreground}};

    OptionsField options_bitrate{
        {11 * 8, 4 * 8},
        8,
        {{"512 bps ", 0},
         {"1200 bps", 1},
         {"2400 bps", 2}}};

    SymField field_address{
        {11 * 8, 6 * 8},
        7};

    OptionsField options_type{
        {11 * 8, 8 * 8},
        12,
        {{"Address only", MessageType::ADDRESS_ONLY},
         {"Numeric only", MessageType::NUMERIC_ONLY},
         {"Alphanumeric", MessageType::ALPHANUMERIC}}};

    OptionsField options_function{
        {11 * 8, 10 * 8},
        1,
        {{"A", 0},
         {"B", 1},
         {"C", 2},
         {"D", 3}}};

    /*
     * TX polarity (CCIR Rec. 584):
     *   "Standard" (value 0): bit 1 = negative deviation (CCIR Rec. 584 standard).
     *              Codewords are bitwise-inverted before the FSK modulator
     *              because the modulator maps bit 1 to positive deviation.
     *   "Inverted" (value 1): bit 1 = positive deviation (non-standard).
     *              Codewords are sent as-is to the modulator.
     */
    OptionsField options_polarity{
        {11 * 8, 12 * 8},
        8,
        {
            {"Standard", 0},
            {"Inverted", 1},
        }};

    Text text_message{
        {UI_POS_X(0), 16 * 8, screen_width, 16},
        ""};
    Text text_message_l2{
        {UI_POS_X(0), 18 * 8, screen_width, 16},
        ""};

    Button button_message{
        {UI_POS_X(0), 20 * 8, 14 * 8, 32},
        "Set message"};

    Button button_load{
        {15 * 8, 20 * 8, 7 * 8, 32},
        "Load"};

    Button button_save{
        {23 * 8, 20 * 8, 7 * 8, 32},
        "Save"};

    Text text_preset{
        {UI_POS_X(0), 24 * 8, screen_width, 16},
        ""};

    ProgressBar progressbar{
        {16, 210, UI_POS_WIDTH_REMAINING(4), 16}};

    TransmitterView tx_view{
        (int16_t)UI_POS_Y_BOTTOM(4),
        10000,
        9};

    MessageHandlerRegistration message_handler_tx_remete{
        Message::ID::PocsagTosend,
        [this](const Message* const p) {
            const auto message = *reinterpret_cast<const PocsagTosendMessage*>(p);
            this->on_remete(message);
        }};

    MessageHandlerRegistration message_handler_tx_progress{
        Message::ID::TXProgress,
        [this](const Message* const p) {
            const auto message = *reinterpret_cast<const TXProgressMessage*>(p);
            this->on_tx_progress(message.progress, message.done);
        }};
};

} /* namespace ui::external_app::pocsag_tx */

#endif /*__POCSAG_TX_H__*/
