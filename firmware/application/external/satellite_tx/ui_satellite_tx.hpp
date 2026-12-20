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

using Mod = SatelliteTxConfigureMessage::Mod;

// What a modulation picks: the modem and whether G3RUH scrambling is on. The
// payload always goes out as an AX.25 UI frame - except CW, which keys the
// text as Morse.
enum class Framing : uint8_t {
    Ax25,     // AX.25 UI frame in HDLC
    Morse,    // text payload keyed as Morse
    Carrier,  // no data, key down for the whole burst
};

struct Modulation {
    char name[18];
    Framing framing;
    Mod mod;
    uint16_t baud;
    uint16_t deviation_hz;  // FSK family; FM deviation for AFSK
    bool g3ruh;
};

class SatelliteTxView : public View {
   public:
    SatelliteTxView(NavigationView& nav);
    ~SatelliteTxView() override;

    void focus() override;
    std::string title() const override { return "Satellite TX"; };

   private:
    static constexpr uint32_t sampling_rate = 2280000;  // proc_satellite_tx
    static constexpr size_t payload_max = 64;           // text
    static constexpr size_t file_payload_max = 256;     // first bytes of a file
    static constexpr rf::Frequency default_frequency = 433920000;

    static constexpr uint8_t modulation_count = 13;
    static const Modulation modulations[modulation_count];

    const Modulation& modulation() const;
    uint8_t region_index() const;
    bool lab_region() const;
    bool sends_file() const;  // file payload selected and the modulation uses it
    uint32_t occupied_bw_hz() const;
    uint32_t repeat() const;
    uint32_t airtime_ms() const;

    size_t build_stream();  // fills shared_memory.bb_data, returns the bit count
    void refresh();         // clamp the frequency, build the stream, update the texts
    void start_tx();
    void stop_tx();
    void on_tx_progress(const uint32_t progress, const bool done);
    void show_verdict(guard::Verdict verdict);
    bool load_file(const std::filesystem::path& path);
    void pick_payload();
    void update_hint();
    void update_payload_note();
    std::string payload_label() const;
    std::string airtime_label() const;

    NavigationView& nav_;

    // Saved between runs. The radio model is not (NO_RF below): start_tx()
    // sets frequency, gain and amp itself, and clamps the gain again.
    uint32_t region_setting{0};           // index into guard::regions, not saved
    std::string region_name{"EU433-LP"};  // saved: indexes move when the table changes
    uint32_t modulation_setting{1};
    uint32_t gain_setting{0};
    uint32_t repeat_setting{1};
    rf::Frequency frequency_setting{default_frequency};
    std::string payload{"hello from HackRF"};
    uint32_t payload_source{0};  // 0 = text, 1 = file
    std::string payload_file{};

    TxRadioState radio_state_{
        default_frequency,
        1750000 /* bandwidth */,
        sampling_rate};
    app_settings::SettingsManager settings_{
        "tx_satellite",
        app_settings::Mode::NO_RF,
        {
            {"region"sv, &region_name},
            {"profile"sv, &modulation_setting},
            {"tx_gain"sv, &gain_setting},
            {"repeat"sv, &repeat_setting},
            {"frequency"sv, &frequency_setting},
            {"payload"sv, &payload},
            {"payload_source"sv, &payload_source},
            {"payload_file"sv, &payload_file},
        }};

    guard::TxAccount account_{};
    uint8_t file_data[file_payload_max]{};
    size_t file_len{0};
    uint32_t file_size{0};
    uint8_t frame[satcore::ax25_ui_overhead + file_payload_max]{};
    size_t stream_bits{0};
    bool tx_active{false};
    bool ready{false};

    Labels labels{
        {{0 * 8, 4}, "Region", Theme::getInstance()->fg_light->foreground},
        {{0 * 8, 24}, "Modulation", Theme::getInstance()->fg_light->foreground},
        {{0 * 8, 44}, "Frequency", Theme::getInstance()->fg_light->foreground},
        {{0 * 8, 64}, "Payload", Theme::getInstance()->fg_light->foreground},
        {{20 * 8, 64}, "Repeat", Theme::getInstance()->fg_light->foreground},
        {{0 * 8, 136}, "Gain", Theme::getInstance()->fg_light->foreground},
        {{14 * 8, 136}, "dB", Theme::getInstance()->fg_light->foreground},
    };

    OptionsField options_region{
        {11 * 8, 4},
        8,
        {}};

    // right of the region: CUSTOM has no band to stay in
    Text text_region_tag{
        {20 * 8, 4, 10 * 8, 16},
        ""};

    OptionsField options_modulation{
        {11 * 8, 24},
        17,
        {}};

    FrequencyField field_frequency{
        {11 * 8, 44},
        {1000000, 6000000000}};

    // right of the frequency: why it stopped, or why TX will refuse it
    Text text_frequency_tag{
        {22 * 8, 44, 8 * 8, 16},
        ""};

    OptionsField options_payload{
        {11 * 8, 64},
        4,
        {{"Text", 0}, {"File", 1}}};

    NumberField field_repeat{
        {27 * 8, 64},
        2,
        {1, 20},
        1,
        ' ',
        false};

    Button button_payload{
        {0 * 8, 84, 30 * 8, 24},
        ""};

    // how much of the payload goes out
    Text text_payload_note{
        {0 * 8, 111, 30 * 8, 16},
        ""};

    NumberField field_gain{
        {11 * 8, 136},
        2,
        {0, 0},
        1,
        ' ',
        false};

    Checkbox check_amp{
        {18 * 8, 132},
        6,
        "RF amp"};

    Text text_chain{
        {0 * 8, 160, 30 * 8, 16},
        ""};

    Text text_airtime{
        {0 * 8, 176, 30 * 8, 16},
        ""};

    Button button_tx{
        {7 * 8, 198, 16 * 8, 34},
        "TX ONCE"};

    ProgressBar tx_progress{
        {1 * 8, 238, 28 * 8, 12}};

    Text text_status{
        {0 * 8, 256, 30 * 8, 16},
        "ready"};

    Text text_hint{
        {0 * 8, 284, 30 * 8, 16},
        ""};

    MessageHandlerRegistration message_handler_tx_progress{
        Message::ID::TXProgress,
        [this](const Message* const p) {
            const auto message = *reinterpret_cast<const TXProgressMessage*>(p);
            this->on_tx_progress(message.progress, message.done);
        }};
};

}  // namespace ui::external_app::satellite_tx

#endif  // __UI_SATELLITE_TX_H__
