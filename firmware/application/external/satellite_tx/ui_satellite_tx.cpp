/*
 * Copyright (C) 2026 radon
 * GPL-3.0-or-later
 */

#include "ui_satellite_tx.hpp"

#include "baseband_api.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "string_format.hpp"
#include "ui_textentry.hpp"

#include <ch.h>

using namespace portapack;

namespace ui::external_app::satellite_tx {

// Append only - the index is what ends up in the settings file.
const Modulation SatelliteTxView::modulations[modulation_count] = {
    {"FSK 1200 AX.25", Framing::Ax25, Mod::FSK, 1200, 600, false},
    {"GFSK 9600 G3RUH", Framing::Ax25, Mod::GFSK_BT05, 9600, 3000, true},
    {"BPSK 1200 AX.25", Framing::Ax25, Mod::BPSK, 1200, 0, false},
    {"BPSK 9600 G3RUH", Framing::Ax25, Mod::BPSK, 9600, 0, true},
    {"AFSK 1200 AX.25", Framing::Ax25, Mod::AFSK, 1200, 3000, false},
    {"MSK 1200 AX.25", Framing::Ax25, Mod::FSK, 1200, 300, false},
    {"GMSK 4800 BT0.3", Framing::Ax25, Mod::GFSK_BT03, 4800, 1200, false},
    {"GMSK 9600 BT0.5", Framing::Ax25, Mod::GFSK_BT05, 9600, 2400, false},
    {"GMSK 19200 BT0.5", Framing::Ax25, Mod::GFSK_BT05, 19200, 4800, false},
    {"QPSK 9600 AX.25", Framing::Ax25, Mod::QPSK, 9600, 0, false},
    {"OQPSK 9600 AX.25", Framing::Ax25, Mod::OQPSK, 9600, 0, false},
    {"CW ID 20 Bd", Framing::Morse, Mod::CW, 20, 0, false},
    // 100 units of key-down at 20 Bd = 5 s of plain carrier, for checking
    // frequency and level on a receiver
    {"Carrier 5 s", Framing::Carrier, Mod::CW, 20, 0, false},
};

namespace {

bool is_fsk(Mod m) {
    return m == Mod::FSK || m == Mod::GFSK_BT05 || m == Mod::GFSK_BT03;
}

const char* mod_name(Mod m) {
    switch (m) {
        case Mod::FSK:
            return "FSK";
        case Mod::GFSK_BT05:
        case Mod::GFSK_BT03:
            return "GFSK";
        case Mod::AFSK:
            return "AFSK/FM";
        case Mod::BPSK:
            return "BPSK";
        case Mod::QPSK:
            return "QPSK";
        case Mod::OQPSK:
            return "OQPSK";
        default:
            return "CW";
    }
}

}  // namespace

const Modulation& SatelliteTxView::modulation() const {
    return modulations[modulation_setting < modulation_count ? modulation_setting : 0];
}

uint8_t SatelliteTxView::region_index() const {
    return region_setting < guard::region_count ? (uint8_t)region_setting : 0;
}

bool SatelliteTxView::lab_region() const {
    return guard::regions[region_index()].cable;
}

bool SatelliteTxView::sends_file() const {
    return payload_source == 1 && modulation().framing == Framing::Ax25;
}

// Ballpark occupied bandwidth. Errs wide, it only feeds the band-edge check.
uint32_t SatelliteTxView::occupied_bw_hz() const {
    const Modulation& m = modulation();
    if (is_fsk(m.mod)) return 2u * m.deviation_hz + m.baud;        // Carson
    if (m.mod == Mod::AFSK) return 2u * (m.deviation_hz + 2200);   // Carson, top tone 2200 Hz
    if (m.mod == Mod::QPSK || m.mod == Mod::OQPSK) return m.baud;  // main lobe, 2 x symbol rate
    if (m.mod == Mod::CW) return 500;
    return 2u * m.baud;  // BPSK main lobe
}

uint32_t SatelliteTxView::repeat() const {
    return modulation().framing == Framing::Carrier ? 1 : repeat_setting;
}

uint32_t SatelliteTxView::airtime_ms() const {
    const uint64_t bits = (uint64_t)stream_bits * repeat();
    return (uint32_t)((bits * 1000u + modulation().baud - 1) / modulation().baud);
}

size_t SatelliteTxView::build_stream() {
    const Modulation& m = modulation();
    uint8_t* const out = shared_memory.bb_data.data;
    const size_t out_size = sizeof(shared_memory.bb_data.data);

    if (m.framing == Framing::Carrier) {
        for (size_t i = 0; i < 13; i++) out[i] = 0xFF;
        return 100;
    }
    if (m.framing == Framing::Morse)
        return satcore::morse_encode(payload.data(), payload.size(), out, out_size);

    const uint8_t* data = file_data;
    size_t data_len = file_len;
    if (!sends_file()) {
        data = (const uint8_t*)payload.data();
        data_len = payload.size() < payload_max ? payload.size() : payload_max;
    }
    const size_t frame_len = satcore::ax25_ui_frame(
        "CQ", 0, "N0CALL", 0,
        data, data_len,
        frame, sizeof(frame));
    if (frame_len == 0) return 0;

    // ~50 ms of flags up front so the far end can find the clock (and, with
    // G3RUH, get its descrambler in step)
    const satcore::HdlcConfig cfg{
        (uint16_t)(m.baud / 160),
        2,
        true,
        m.g3ruh};
    return satcore::hdlc_encode(frame, frame_len, cfg, out, out_size);
}

// Reads the start of the file. On failure there is no file picked any more.
bool SatelliteTxView::load_file(const std::filesystem::path& path) {
    file_len = 0;
    file_size = 0;
    payload_file.clear();

    File file;
    if (file.open(path)) return false;
    const auto result = file.read(file_data, sizeof(file_data));
    if (result.is_error()) return false;

    file_len = result.value();
    file_size = (uint32_t)file.size();
    payload_file = path.string();
    return true;
}

void SatelliteTxView::pick_payload() {
    if (payload_source == 0) {
        text_prompt(nav_, payload, payload_max, ENTER_KEYBOARD_MODE_ALPHA, [this](std::string&) {
            refresh();
        });
        return;
    }

    auto open_view = nav_.push<FileLoadView>("");  // no filter: show every file
    open_view->on_changed = [this](std::filesystem::path path) {
        const bool ok = load_file(path);
        refresh();
        if (!ok) text_status.set("cannot read the file");
    };
}

std::string SatelliteTxView::payload_label() const {
    if (payload_source == 0)
        return payload.empty() ? "<empty>" : payload.substr(0, 28);
    if (payload_file.empty()) return "<pick a file>";
    const std::string name = std::filesystem::path{payload_file}.filename().string();
    return name.size() > 28 ? name.substr(0, 25) + "..." : name;
}

std::string SatelliteTxView::airtime_label() const {
    std::string label = to_string_dec_uint(stream_bits) + " bit";
    if (repeat() > 1) label += " x" + to_string_dec_uint(repeat());
    return label + " " + to_string_dec_uint(airtime_ms()) + " ms bw " + to_string_dec_uint(occupied_bw_hz());
}

void SatelliteTxView::update_payload_note() {
    const Style* note_style = Theme::getInstance()->fg_light;
    std::string note;

    if (modulation().framing == Framing::Carrier) {
        note = "Carrier: payload not used";
    } else if (payload_source == 1 && !sends_file()) {
        note = "CW sends the text, not a file";
    } else if (payload_source == 0) {
        note = to_string_dec_uint(payload.size()) + " of max " + to_string_dec_uint(payload_max) + " characters";
    } else if (payload_file.empty()) {
        note = "Any file, first " + to_string_dec_uint(file_payload_max) + " B are sent";
    } else if (file_size > file_len) {
        note = "CUT: first " + to_string_dec_uint(file_len) + " of " + to_string_dec_uint(file_size) + " B";
        note_style = Theme::getInstance()->fg_yellow;
    } else {
        note = "Whole file, " + to_string_dec_uint(file_len) + " of max " + to_string_dec_uint(file_payload_max) + " B";
    }
    text_payload_note.set_style(note_style);
    text_payload_note.set(note);
}

void SatelliteTxView::update_hint() {
    if (check_amp.value())
        text_hint.set("RF AMP ON: use attenuator");
    else
        text_hint.set("Satellite modulation lab tool");

    text_region_tag.set(region_name == "CUSTOM" ? "unlimited" : "");
}

void SatelliteTxView::refresh() {
    if (!ready || tx_active) return;

    const rf::Frequency frequency = field_frequency.value();
    const uint32_t bw = occupied_bw_hz();
    const uint8_t region = region_index();
    const guard::Verdict verdict = guard::check_frequency(frequency, bw, region);

    // Outside the region's bands: pull it back in. A denied frequency inside a
    // band (CUSTOM) stays as typed and only gets refused.
    if (verdict != guard::Verdict::Allowed && guard::clamp_to_region(frequency, bw, region) != frequency) {
        field_frequency.set_value(guard::snap_to_region(frequency, bw, region));  // calls refresh() again through on_change
        text_frequency_tag.set("LIMIT");
        return;
    }
    text_frequency_tag.set(verdict == guard::Verdict::Denied ? "BLOCKED" : "");
    frequency_setting = frequency;

    stream_bits = build_stream();

    const Modulation& m = modulation();
    std::string chain = mod_name(m.mod);
    chain += " " + to_string_dec_uint(m.baud);
    if (m.deviation_hz) chain += " dev " + to_string_dec_uint(m.deviation_hz);
    if (m.framing == Framing::Carrier)
        chain = "plain carrier";
    else if (m.framing == Framing::Morse)
        chain += payload_source == 1 ? " Morse, text only" : " Morse";
    else
        chain += m.g3ruh ? " AX25 G3RUH" : " AX25";
    text_chain.set(chain);
    text_airtime.set(airtime_label());
    button_payload.set_text(payload_label());
    update_payload_note();

    if (verdict != guard::Verdict::Allowed)
        show_verdict(verdict);
    else if (sends_file() && payload_file.empty())
        text_status.set("pick a file first");
    else if (stream_bits == 0)
        text_status.set("REFUSED: frame too long");
    else
        text_status.set("ready");
}

void SatelliteTxView::show_verdict(guard::Verdict verdict) {
    switch (verdict) {
        case guard::Verdict::Allowed:
            text_status.set("ready");
            break;
        case guard::Verdict::Denied:
            text_status.set("REFUSED: protected band");
            break;
        case guard::Verdict::OutOfBand:
            text_status.set("REFUSED: outside region band");
            break;
        case guard::Verdict::TooWide:
            text_status.set("REFUSED: bandwidth > class");
            break;
        case guard::Verdict::TooLong:
            text_status.set("REFUSED: max " + to_string_dec_uint(guard::max_tx_ms(region_index())) + " ms per TX");
            break;
        case guard::Verdict::DutyCycle:
            text_status.set("REFUSED: duty-cycle limit");
            break;
        default:
            text_status.set("REFUSED: bad region");
            break;
    }
}

void SatelliteTxView::start_tx() {
    if (tx_active) return;

    refresh();
    // refresh() has already put the reason in the status line
    if (stream_bits == 0 || (sends_file() && payload_file.empty())) return;

    const uint8_t region = region_index();
    const rf::Frequency frequency = field_frequency.value();
    const uint32_t airtime = airtime_ms();

    const guard::Verdict verdict = guard::check_tx(frequency, occupied_bw_hz(), region, airtime);
    if (verdict != guard::Verdict::Allowed) {
        show_verdict(verdict);
        return;
    }

    const uint32_t now = chTimeNow();  // CH_FREQUENCY is 1000: ticks are ms
    const uint32_t wait = account_.wait_ms(now, airtime, region);
    if (wait != 0) {
        // either the hourly duty budget is spent or the region wants a pause
        // between bursts (US/CA 433)
        if (wait >= 120000)
            text_status.set("REFUSED: wait " + to_string_dec_uint((wait + 59999) / 60000) + " min");
        else
            text_status.set("REFUSED: wait " + to_string_dec_uint((wait + 999) / 1000) + " s");
        return;
    }
    account_.add(now, airtime, region);

    // Don't trust whatever the last app left in the radio model.
    transmitter_model.set_target_frequency(frequency);
    transmitter_model.set_rf_amp(false);
    if (check_amp.value() && lab_region()) transmitter_model.set_rf_amp(true);
    const uint8_t cap = guard::tx_gain_cap_db(region);
    transmitter_model.set_tx_gain(gain_setting > cap ? cap : (uint8_t)gain_setting);
    transmitter_model.set_sampling_rate(sampling_rate);
    transmitter_model.set_baseband_bandwidth(1750000);
    transmitter_model.enable();

    const uint32_t total_bits = stream_bits * repeat();
    const uint32_t notice = total_bits / 64 + 1;
    tx_progress.set_max(total_bits / notice);
    tx_progress.set_value(0);
    tx_active = true;
    // what the radio really got - Mayhem's global settings can still cut the
    // gain down or keep the amp off
    text_status.set("TX " + to_string_short_freq(frequency) + " " + to_string_dec_uint(transmitter_model.tx_gain()) + " dB" + (transmitter_model.rf_amp() ? " +amp" : ""));

    const Modulation& m = modulation();
    baseband::set_satellite_tx_config(SatelliteTxConfigureMessage{m.baud, m.deviation_hz, (uint8_t)m.mod, stream_bits, notice, (uint16_t)repeat()});
}

void SatelliteTxView::stop_tx() {
    transmitter_model.disable();
    baseband::set_satellite_tx_config(SatelliteTxConfigureMessage{0, 0, 0, 0, 0});
    tx_active = false;
}

void SatelliteTxView::on_tx_progress(const uint32_t progress_value, const bool done) {
    if (!tx_active) return;
    tx_progress.set_value(progress_value);
    if (done) {
        stop_tx();
        text_status.set("TX done, " + to_string_dec_uint(airtime_ms()) + " ms, " + to_string_dec_uint(transmitter_model.tx_gain()) + " dB");
    }
}

SatelliteTxView::SatelliteTxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_satellite_tx);

    add_children({&labels,
                  &options_region,
                  &text_region_tag,
                  &options_modulation,
                  &field_frequency,
                  &text_frequency_tag,
                  &options_payload,
                  &field_repeat,
                  &button_payload,
                  &text_payload_note,
                  &field_gain,
                  &check_amp,
                  &text_chain,
                  &text_airtime,
                  &button_tx,
                  &tx_progress,
                  &text_status,
                  &text_hint});

    OptionsField::options_t region_options;
    for (uint8_t i = 0; i < guard::region_count; i++)
        region_options.emplace_back(guard::regions[i].name, i);
    options_region.set_options(std::move(region_options));

    OptionsField::options_t modulation_options;
    for (uint8_t i = 0; i < modulation_count; i++)
        modulation_options.emplace_back(modulations[i].name, i);
    options_modulation.set_options(std::move(modulation_options));

    if (payload.size() > payload_max) payload.resize(payload_max);

    for (uint8_t i = 0; i < guard::region_count; i++)
        if (region_name == guard::regions[i].name) region_setting = i;
    options_region.set_selected_index(region_index(), false);
    options_modulation.set_selected_index(modulation_setting < modulation_count ? modulation_setting : 0, false);

    text_hint.set_style(Theme::getInstance()->fg_yellow);
    text_region_tag.set_style(Theme::getInstance()->fg_yellow);
    text_frequency_tag.set_style(Theme::getInstance()->fg_red);

    if (payload_source > 1) payload_source = 0;
    if (payload_source == 1 && !load_file(payload_file)) payload_source = 0;
    options_payload.set_selected_index(payload_source, false);

    // Digit editing is fine: whatever gets typed, refresh() pulls it back into
    // the region band.
    field_frequency.set_allow_digit_mode(true);
    field_frequency.set_step(25000);
    field_frequency.set_value(frequency_setting);

    // The gain range follows the region: lower ERP limit, lower cap.
    auto update_gain_range = [this]() {
        const uint8_t cap = guard::tx_gain_cap_db(region_index());
        if (gain_setting > cap) gain_setting = cap;
        field_gain.set_range(0, cap);
        field_gain.set_value(gain_setting, false);
    };
    update_gain_range();
    field_gain.on_change = [this](int32_t v) {
        gain_setting = v;
    };

    if (repeat_setting < 1 || repeat_setting > 20) repeat_setting = 1;
    field_repeat.set_value(repeat_setting, false);
    field_repeat.on_change = [this](int32_t v) {
        repeat_setting = v;
        refresh();
    };

    options_region.on_change = [this, update_gain_range](size_t index, OptionsField::value_t) {
        region_setting = index;
        region_name = guard::regions[region_index()].name;
        update_gain_range();
        if (!lab_region()) check_amp.set_value(false);
        update_hint();
        refresh();
    };
    options_modulation.on_change = [this](size_t index, OptionsField::value_t) {
        modulation_setting = index;
        refresh();
    };
    field_frequency.on_change = [this](rf::Frequency) {
        refresh();
    };
    field_frequency.on_edit = [this]() {
        if (tx_active) return;
        auto keypad = nav_.push<FrequencyKeypadView>(field_frequency.value());
        keypad->on_changed = [this](rf::Frequency f) {
            field_frequency.set_value(f);
        };
    };

    options_payload.on_change = [this](size_t index, OptionsField::value_t) {
        payload_source = index;
        refresh();
    };

    check_amp.on_select = [this](Checkbox&, bool on) {
        if (on && !lab_region()) {
            check_amp.set_value(false);
            text_status.set("RF amp: CABLE/CUSTOM only");
            return;
        }
        update_hint();
    };

    button_payload.on_select = [this](Button&) {
        if (tx_active) return;
        pick_payload();
    };

    button_tx.on_select = [this](Button&) {
        start_tx();
    };

    ready = true;
    update_hint();
    refresh();
}

SatelliteTxView::~SatelliteTxView() {
    transmitter_model.disable();
    transmitter_model.set_rf_amp(false);  // don't leave it on for the next app
    baseband::shutdown();
}

void SatelliteTxView::focus() {
    button_tx.focus();
}

}  // namespace ui::external_app::satellite_tx
