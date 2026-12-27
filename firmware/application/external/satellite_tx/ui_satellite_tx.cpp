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
#include <cstdlib>

using namespace portapack;

namespace ui::external_app::satellite_tx {

namespace flag = ::satellite_tx::flag;
using satcore::LinkError;

// Append only - the index is what ends up in the settings file. Files from
// before "bitrate" still count pi/4-DQPSK (6) and 32APSK (10), see the
// constructor. An empty name is a removed modulation (4FSK, for space).
const ModEntry SatelliteTxView::modulation_table[modulation_count] = {
    {"FSK", Mod::FSK, 0},
    {"", Mod::FSK, 0},
    {"AFSK", Mod::AFSK, 0},
    {"BPSK", Mod::BPSK, 0},
    {"QPSK", Mod::QPSK, 0},
    {"DQPSK", Mod::QPSK, flag::diff},
    {"OQPSK", Mod::OQPSK, 0},
    {"8PSK", Mod::PSK8, 0},
    {"16APSK", Mod::APSK16, 0},
    {"16QAM", Mod::QAM16, 0},
    {"PCM/PM", Mod::PM, 0},
    {"", Mod::PM, 0},  // PCM/PSK/PM, removed for space; saved indexes keep the slot
    {"CW", Mod::CW, 0},
};

// The first one is what a fresh install starts with. Names give the bit
// rate, the table the symbol rate.
const Preset SatelliteTxView::presets[preset_count] = {
    {"BPSK 9600 CCSDS TM", 3, 9600, (uint8_t)Shape::RRC035, 0, Framing::CcsdsTm, Coding::Rs, LineCode::NrzL},
    {"QPSK 38k4 CCSDS RS+CC", 4, 19200, (uint8_t)Shape::RRC035, 0, Framing::CcsdsTm, Coding::RsConv, LineCode::NrzL},
    {"OQPSK 19k2 CCSDS", 6, 9600, (uint8_t)Shape::RRC035, 0, Framing::CcsdsTm, Coding::Rs, LineCode::NrzL},
    {"GMSK 9600 CCSDS", 0, 9600, (uint8_t)Shape::GaussBT05, 2400, Framing::CcsdsTm, Coding::Rs, LineCode::NrzL},
    {"PCM/PM 2000 BPL", 10, 2000, (uint8_t)Shape::Plain, 1000, Framing::CcsdsTm, Coding::Rs, LineCode::BiphaseL},
    {"AX.25 AFSK 1200", 2, 1200, (uint8_t)Shape::Plain, 3000, Framing::Ax25, Coding::None, LineCode::NrzL},
    {"AX.25 GFSK 9600 G3RUH", 0, 9600, (uint8_t)Shape::GaussBT05, 3000, Framing::Ax25, Coding::None, LineCode::NrzL},
    {"BER PRBS-15 BPSK 9600", 3, 9600, (uint8_t)Shape::RRC035, 0, Framing::Prbs15, Coding::None, LineCode::NrzL},
    {"CW ID 20 Bd", 12, 20, (uint8_t)Shape::Plain, 0, Framing::Morse, Coding::None, LineCode::NrzL},
    {"Carrier 5 s", 12, 20, (uint8_t)Shape::Plain, 0, Framing::Carrier, Coding::None, LineCode::NrzL},
};

namespace {

// symbol rates; the Bitrate field offers these x bits per symbol
const uint32_t data_rates[] = {1000, 1200, 2000, 2400, 4000, 4800, 8000, 9600, 16000, 19200,
                               32000, 38400, 57600, 64000, 100000, 200000};
const uint32_t cw_rates[] = {5, 10, 15, 20, 25, 30, 40, 50};

const char* const framing_names[] = {"Raw", "PRBS-9", "PRBS-15", "PRBS-23", "AX.25 UI",
                                     "CCSDS TM", "", "", "Morse", "Carrier"};
const char* const coding_names[] = {"None", "CRC", "RS", "Conv", "RS+Conv"};
const char* const line_names[] = {"NRZ-L", "NRZ-M", "Bi-phase"};
const char* const shape_names[] = {"None", "Gauss 0.5", "Half-cos", "RRC 0.35"};
const Shape shape_values[] = {Shape::Plain, Shape::GaussBT05, Shape::Plain, Shape::RRC035};

const uint8_t frame_patterns[] = {0x55, 0xAA, 0x00, 0x7E, 0x33, 0x0F};  // append only: the index is saved
const char* const error_names[satcore::error_choices] = {"Off", "N bits", "Burst", "BER 1e-4", "BER 1e-3", "BER 1e-2"};
const uint32_t ber_thresholds[] = {429497, 4294967, 42949673};  // x 2^-32
const char* const crc_names[] = {"None", "CRC-16 CCITT", "CRC-16 X.25", "CRC-32", "Wrong"};
const char* const scrambler_names[] = {"None", "CCSDS", "G3RUH"};
const char* const row_labels[] = {"Profile", "Errors", "Error bits", "Preamble", "Pattern", "CRC", "Polarity",
                                  "Bit order", "Sync word", "SCID", "VCID", "Start count", "Dest", "Source",
                                  "Scrambler", "Line code", "Mode", "Offset", "Drift", "Pass"};
const char* const level_words[] = {"standard", "custom", "non-standard", "CORRUPTED"};
const char* const outcome_words[] = {"expect: decode", "expect: edge", "expect: reject", "expect: reject (no FEC)"};
static_assert(sizeof(row_labels) / sizeof(row_labels[0]) == (size_t)Row::COUNT, "a label per row");

constexpr uint8_t find_region(const char* name) {
    for (uint8_t i = 0; i < guard::region_count; i++) {
        size_t k = 0;
        while (name[k] != 0 && guard::regions[i].name[k] == name[k]) k++;
        if (name[k] == 0 && guard::regions[i].name[k] == 0) return i;
    }
    return guard::region_count;
}

static_assert(guard::airtime_cap_ms == ::satellite_tx::max_airtime_s * 1000, "the baseband checks the same cap");

// a fresh install, and a settings file with an unknown region, land here
constexpr uint8_t fallback_region = find_region("CUSTOM");
static_assert(fallback_region < guard::region_count, "CUSTOM is missing from the region table");

bool is_fsk(Mod m) {
    return m == Mod::FSK;
}

bool uses_deviation(Mod m) {
    return is_fsk(m) || m == Mod::AFSK || m == Mod::PM;
}

bool has_conv(Coding c) {
    return c == Coding::Conv || c == Coding::RsConv;
}

bool is_prbs(Framing f) {
    return f == Framing::Prbs9 || f == Framing::Prbs15 || f == Framing::Prbs23;
}

uint32_t default_deviation(Mod m, uint32_t rate) {
    switch (m) {
        case Mod::FSK:
            return rate / 4 < 100 ? 100 : rate / 4;  // MSK
        case Mod::AFSK:
            return 3000;
        default:
            return 1000;  // PM: 1 rad
    }
}

// The one place that grows an option list: each argument type of
// emplace_back() would be a template copy of its own.
__attribute__((noinline)) void add(OptionsField::options_t& list, std::string text, int32_t value) {
    list.resize(list.size() + 1);
    list.back().first.swap(text);
    list.back().second = value;
}

// Rebuilds an option list and keeps the wanted value if it is still there,
// else the first entry (or the nearest one for numbers).
uint32_t set_list(OptionsField& field, OptionsField::options_t options, uint32_t wanted, bool nearest = false) {
    size_t pick = 0;
    uint32_t best = 0xFFFFFFFFu;
    for (size_t i = 0; i < options.size(); i++) {
        const uint32_t v = options[i].second;
        const uint32_t distance = v > wanted ? v - wanted : wanted - v;
        if (distance == 0 || (nearest && distance < best)) {
            pick = i;
            best = distance;
            if (distance == 0) break;
        }
    }
    const uint32_t value = options.empty() ? wanted : options[pick].second;
    field.set_options(std::move(options));
    field.set_selected_index(pick, false);
    return value;
}

void show(Widget& widget, bool on) {
    widget.hidden(!on);
}

// Every "%" in the pattern takes the next number. One function instead of
// a chain of std::string temporaries at each message.
__attribute__((noinline)) std::string fmt(const char* pattern, uint32_t a, uint32_t b = 0) {
    std::string out;
    bool first = true;
    for (; *pattern; pattern++) {
        if (*pattern == '%') {
            out += to_string_dec_uint(first ? a : b);
            first = false;
        } else {
            out += *pattern;
        }
    }
    return out;
}

const Style* level_style(uint8_t level) {
    const auto* theme = Theme::getInstance();
    // fg_light is grey in Mayhem's theme; standard is plain white text
    const Style* const styles[] = {theme->bg_darkest, theme->fg_cyan, theme->fg_yellow, theme->fg_red};
    return styles[level & 3];
}

std::string hex(uint32_t value, uint8_t digits) {
    std::string text(digits, '0');
    while (digits) {
        text[--digits] = "0123456789ABCDEF"[value & 15];
        value >>= 4;
    }
    return text;
}

// "CALL-SSID" from the settings file or the keyboard: call cut to 6
// characters, upper case, SSID 0-15.
std::string clean_callsign(const std::string& text, char* call, uint8_t& ssid) {
    size_t n = 0;
    size_t i = 0;
    for (; i < text.size() && text[i] != '-'; i++) {
        char c = text[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (n < 6 && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) call[n++] = c;
    }
    call[n] = 0;
    uint32_t v = 0;
    for (i++; i < text.size() && text[i] >= '0' && text[i] <= '9' && v < 16; i++) v = v * 10 + (uint32_t)(text[i] - '0');
    ssid = v > 15 ? 15 : (uint8_t)v;
    if (n == 0) {  // nothing usable: the standard call
        call[0] = 'C';
        call[1] = 'Q';
        call[2] = 0;
    }
    return std::string{call} + fmt("-%", ssid);
}

// +12.5 kHz from Hz, or +120 Hz/s
__attribute__((noinline)) std::string signed_text(int32_t value, bool khz) {
    const uint32_t a = value < 0 ? -value : value;
    return (value < 0 ? "-" : "+") + (khz ? fmt("%.% kHz", a / 1000, a % 1000 / 100) : fmt("% Hz/s", a));
}

__attribute__((noinline)) int32_t limit(int32_t value, int32_t max, int32_t step) {
    value = value / step * step;
    return value > max ? max : (value < -max ? -max : value);
}

}  // namespace

const ModEntry& SatelliteTxView::modulation() const {
    return modulation_table[modulation_setting < modulation_count ? modulation_setting : 3];
}

Shape SatelliteTxView::shape() const {
    const Mod m = modulation().mod;
    if (m == Mod::AFSK || m == Mod::PM || m == Mod::CW) return Shape::Plain;
    return shape_setting < (uint32_t)Shape::COUNT ? (Shape)shape_setting : Shape::Plain;  // the constructor maps removed ones
}

uint8_t SatelliteTxView::flags() const {
    const Framing framing = (Framing)framing_setting;
    uint8_t f = modulation().flags;
    if (framing == Framing::Prbs9) f |= flag::prbs9;
    if (framing == Framing::Prbs15) f |= flag::prbs15;
    if (framing == Framing::Prbs23) f |= flag::prbs23;
    if (has_conv((Coding)coding_setting)) f |= flag::conv;
    if (line_setting == (uint32_t)LineCode::NrzM) f |= flag::diff;
    if (line_setting == (uint32_t)LineCode::BiphaseL) f |= flag::manchester;
    // in the flags check_link() sees, so app and baseband agree on it
    if (polarity_setting && can_invert()) f |= flag::invert;
    return f;
}

// AFSK tones and CW keying have no polarity to flip.
bool SatelliteTxView::can_invert() const {
    return modulation().mod != Mod::AFSK && modulation().mod != Mod::CW;
}

// The linear modulations have no Doppler in this version: rows hidden, values
// kept but not sent.
bool SatelliteTxView::can_doppler() const {
    return (::satellite_tx::doppler_mods >> (int)modulation().mod) & 1;
}

uint8_t SatelliteTxView::bits() const {
    return satcore::bits_per_symbol(modulation().mod);
}

satcore::Link SatelliteTxView::link() const {
    const Mod m = modulation().mod;
    return {m, shape(), rate_setting, uses_deviation(m) ? deviation_setting : 0, flags(),
            can_doppler() && (doppler_mode == doppler_linear ? doppler_setting || drift_setting
                                                             : doppler_mode == doppler_leo && continuous() && doppler_setting)};
}

uint8_t SatelliteTxView::region_index() const {
    return region_setting < guard::region_count ? (uint8_t)region_setting : fallback_region;
}

bool SatelliteTxView::lab_region() const {
    return guard::regions[region_index()].lab;
}

bool SatelliteTxView::uses_payload() const {
    const Framing f = (Framing)framing_setting;
    return f != Framing::Carrier && !is_prbs(f);
}

bool SatelliteTxView::sends_file() const {
    return payload_source == 1 && uses_payload() && (Framing)framing_setting != Framing::Morse;
}

uint32_t SatelliteTxView::repeat() const {
    return (Framing)framing_setting == Framing::Carrier || !repeat_setting ? 1 : repeat_setting;
}

uint32_t SatelliteTxView::airtime_ms(const satcore::Link& l) const {
    return satcore::airtime_ms(l, stream_bits, repeat(), repeat_from);
}

bool SatelliteTxView::continuous() const {
    return !repeat_setting && lab_region();
}

size_t SatelliteTxView::payload_length() const {
    const size_t have = sends_file() ? file_len : payload.size();
    const size_t cap = satcore::payload_capacity((Framing)framing_setting, (Coding)coding_setting, frame_params());
    return have < cap ? have : cap;
}

void SatelliteTxView::apply_preset(uint32_t index) {
    if (index >= preset_count) return;
    const Preset& p = presets[index];
    modulation_setting = p.modulation;
    rate_setting = p.rate;
    bitrate_setting = p.rate * bits();
    shape_setting = p.shape;
    if (p.deviation) deviation_setting = p.deviation;
    framing_setting = (uint32_t)p.framing;
    coding_setting = (uint32_t)p.coding;
    line_setting = (uint32_t)p.line;
    preset_setting = index;
    frame_defaults();  // a preset is a standard frame
}

bool SatelliteTxView::matches_preset(uint32_t index) const {
    if (index >= preset_count) return false;
    const Preset& p = presets[index];
    if (modulation_setting != p.modulation || rate_setting != p.rate || framing_setting != (uint32_t)p.framing ||
        coding_setting != (uint32_t)p.coding || line_setting != (uint32_t)p.line)
        return false;
    if (shape() != (Shape)p.shape) return false;
    return !p.deviation || deviation_setting == p.deviation;
}

void SatelliteTxView::bind(OptionsField& field, uint32_t& setting) {
    field.on_change = [this, &setting](size_t, OptionsField::value_t v) {
        if (updating) return;
        // a new shape keeps the bitrate on the screen, not one that only
        // another modulation could reach
        if (&setting == &shape_setting) bitrate_setting = rate_setting * bits();
        setting = v;
        changed();
    };
}

void SatelliteTxView::changed() {
    if (updating) return;
    rebuild();
    preset_setting = custom_preset;
    for (uint32_t i = 0; i < preset_count; i++)
        if (matches_preset(i)) preset_setting = i;
    updating = true;
    options_preset.set_selected_index(preset_setting < preset_count ? preset_setting : preset_count, false);
    updating = false;
}

// Each list is built from what the fields above it allow, so only valid
// combinations can be picked. A value that is still valid stays.
void SatelliteTxView::rebuild() {
    updating = true;
    const ModEntry& m = modulation();
    const Mod mod = m.mod;
    const uint32_t probe_deviation = (mod == Mod::AFSK) ? 3000 : 1000;
    auto ok = [&](uint32_t rate, Shape s, uint8_t f) {
        return satcore::check_link({mod, s, rate, probe_deviation, f}) == LinkError::None;
    };
    OptionsField::options_t list;

    // Bitrate = symbol rate x bits per symbol; the one nearest to the picked
    // bitrate is used
    // a function of the shape too: RRC and Gauss cap the rate (M4 time)
    const uint32_t bps = bits();
    Shape probe = shape();
    if (!ok(data_rates[0], probe, m.flags)) probe = Shape::Plain;
    if (mod == Mod::CW) {
        for (uint32_t r : cw_rates) add(list, to_string_dec_uint(r), r);
    } else {
        for (uint32_t r : data_rates)
            if (ok(r, probe, m.flags)) add(list, to_string_dec_uint(r * bps), r * bps);
    }
    const uint32_t old_rate = rate_setting;
    // bitrate_setting stays as picked: AFSK only has 1200, and the way back
    // from it has to find the old bitrate
    rate_setting = set_list(options_rate, std::move(list), bitrate_setting, true) / bps;
    list.clear();

    // Shaping. FSK: the first two, AFSK the first one, PM and CW Half-cos
    // only, the rest Half-cos and RRC
    uint8_t first = 2, last = 4;
    if (is_fsk(mod)) first = 0, last = 2;
    if (mod == Mod::AFSK) first = 0, last = 1;
    if (mod == Mod::PM || mod == Mod::CW) last = 3;
    for (uint8_t i = first; i < last; i++)
        if (ok(rate_setting, shape_values[i], m.flags)) add(list, shape_names[i], (int32_t)shape_values[i]);
    shape_setting = set_list(options_shape, std::move(list), shape_setting);
    list.clear();

    // Framing
    const bool cw = mod == Mod::CW;
    for (uint8_t f = cw ? (uint8_t)Framing::Morse : 0; f <= (uint8_t)(cw ? Framing::Carrier : Framing::CcsdsTm); f++)
        add(list, framing_names[f], f);
    framing_setting = set_list(options_framing, std::move(list), framing_setting);
    list.clear();
    const Framing framing = (Framing)framing_setting;

    // Coding
    const uint8_t base = m.flags;
    auto add_coding = [&](Coding c) {
        if (!has_conv(c) || ok(rate_setting, shape(), base | flag::conv))
            add(list, coding_names[(int)c], (int32_t)c);
    };
    switch (framing) {
        case Framing::CcsdsTm:
            add_coding(Coding::Crc);
            add_coding(Coding::Rs);
            add_coding(Coding::Conv);
            add_coding(Coding::RsConv);
            break;
        case Framing::Raw:
        case Framing::Prbs9:
        case Framing::Prbs15:
        case Framing::Prbs23:
            add_coding(Coding::None);
            add_coding(Coding::Conv);
            break;
        default:
            add_coding(Coding::None);
            break;
    }
    coding_setting = set_list(options_coding, std::move(list), coding_setting);
    list.clear();

    // A new framing starts from its standard frame.
    if (framing_setting != frame_framing) {
        frame_framing = framing_setting;
        frame_defaults();
    }

    // Line code (on the Data frame screen): only where the stream is not
    // already line coded, and only on one bit per symbol
    line_mask = 1;
    const bool one_bit = mod == Mod::FSK || mod == Mod::BPSK || mod == Mod::PM;
    const bool line_coded = framing == Framing::Ax25 || framing == Framing::Morse || framing == Framing::Carrier;
    if (one_bit && !line_coded) {
        const uint8_t coded = base | (has_conv((Coding)coding_setting) ? flag::conv : 0);
        if (ok(rate_setting, shape(), coded | flag::diff)) line_mask |= 2;
        if (ok(rate_setting, shape(), coded | flag::manchester)) line_mask |= 4;
    }
    if (!(line_mask & (1u << line_setting))) line_setting = 0;

    // Deviation / modulation index
    const bool deviation = uses_deviation(mod);
    show(text_deviation_label, deviation);
    show(field_deviation, deviation);
    show(text_deviation_unit, deviation);
    field_deviation.set_focusable(deviation);
    if (deviation) {
        int32_t lo = 100, hi = 200000, step = 100;
        if (mod == Mod::AFSK) {
            lo = 500;
            hi = 10000;
        } else if (mod == Mod::PM) {
            hi = 1500;
            step = 50;
        }
        // keep an MSK / GMSK style index when only the rate moves
        if (is_fsk(mod) && deviation_setting == default_deviation(mod, old_rate))
            deviation_setting = default_deviation(mod, rate_setting);
        if ((int32_t)deviation_setting < lo || (int32_t)deviation_setting > hi)
            deviation_setting = default_deviation(mod, rate_setting);
        text_deviation_label.set(mod == Mod::PM ? "Idx" : "Dev");
        text_deviation_unit.set(mod == Mod::PM ? "mrad" : "Hz");
        field_deviation.set_range(lo, hi);
        field_deviation.set_step(step);
        field_deviation.set_value(deviation_setting, false, false);
    }

    updating = false;
    set_dirty();  // hidden widgets leave their old pixels otherwise
    refresh();
}

size_t SatelliteTxView::build_stream() {
    uint8_t* const out = shared_memory.bb_data.data;
    const size_t out_size = sizeof(shared_memory.bb_data.data);
    const Framing framing = (Framing)framing_setting;
    const Coding coding = (Coding)coding_setting;

    const uint8_t* data = sends_file() ? file_data : (const uint8_t*)payload.data();
    const size_t len = payload_length();

    switch (framing) {
        case Framing::Carrier: {
            // 5 s of key-down, for checking frequency and level on a receiver
            const size_t bits = 5 * rate_setting;
            for (size_t i = 0; i < (bits + 7) / 8; i++) out[i] = 0xFF;
            return bits;
        }
        case Framing::Morse:
            return satcore::morse_encode(payload.data(), payload.size(), out, out_size);
        case Framing::Prbs9:
            return 4088;  // 8 periods, so repeats line up
        case Framing::Prbs15:
        case Framing::Prbs23:
            return ::satellite_tx::max_buffer_bits;
        case Framing::Raw:
        case Framing::CcsdsTm:
        case Framing::Ax25:
            return satcore::build_frames(framing, coding, frame_params(), data, len, frame, out, out_size);
        default:
            return 0;
    }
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
    return_focus = &button_payload;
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
        if (!ok) status("cannot read the file");
    };
}

std::string SatelliteTxView::payload_label() const {
    if (payload_source == 0)
        return payload.empty() ? "<empty>" : payload.substr(0, 28);
    if (payload_file.empty()) return "<pick a file>";
    const std::string name = std::filesystem::path{payload_file}.filename().string();
    return name.size() > 28 ? name.substr(0, 25) + "..." : name;
}

// "9600 Bd 213ms bw 12k x2": the symbol rate behind the Bitrate field,
// then the burst; Conv adds the data rate when it fits.
std::string SatelliteTxView::summary_label() const {
    const satcore::Link l = link();
    const uint32_t bw = satcore::occupied_bw_hz(l);
    std::string label = fmt(continuous() ? "% Bd CONT bw " : "% Bd %ms bw ", l.rate * ((l.flags & flag::manchester) ? 2 : 1),
                            airtime_ms(l));
    label += bw >= 10000 ? fmt("%k", bw / 1000) : fmt("%", bw);
    if (repeat() > 1) label += fmt(" x%", repeat());
    const std::string data = fmt(" data %", rate_setting * bits() / 2);
    if ((l.flags & flag::conv) && label.size() + data.size() <= 30) label += data;
    return label;
}

// The gain range follows the region: lower ERP limit, lower cap. So does
// Repeat: 0 (continuous) only in CUSTOM.
void SatelliteTxView::update_gain_range() {
    const uint8_t cap = guard::tx_gain_cap_db(region_index());
    if (gain_setting > cap) gain_setting = cap;
    field_gain.set_range(0, cap);
    field_gain.set_value(gain_setting, false);
    field_repeat.set_range(!lab_region(), 20);  // clamps a 0 up to 1
    repeat_setting = field_repeat.value();
}

void SatelliteTxView::update_hint() {
    text_hint.set(check_amp.value() ? "RF AMP ON: use attenuator" : "Satellite modulation lab tool");
    text_region_tag.set(lab_region() ? "unlimited" : "");
}

void SatelliteTxView::refresh(bool keep_status) {
    if (!ready || tx_active) return;
    update_hint();

    const satcore::Link l = link();
    const rf::Frequency frequency = field_frequency.value();
    const uint8_t region = region_index();
    stream_bits = build_stream();
    repeat_from = satcore::repeat_from_bits((Framing)framing_setting, frame_params());
    const guard::Sweep sw = sweep(frequency, l);
    const guard::Verdict verdict = guard::check_frequency(sw.freq_hz, sw.bw_hz, region);

    // Outside the region's bands: pull it back in, with all of the Doppler
    // walk. A denied frequency inside a band (CUSTOM) stays as typed and only
    // gets refused.
    if (verdict != guard::Verdict::Allowed && guard::clamp_to_region(sw.freq_hz, sw.bw_hz, region) != sw.freq_hz) {
        // calls refresh() again through on_change
        field_frequency.set_value(guard::snap_to_region(sw.freq_hz, sw.bw_hz, region) - (sw.freq_hz - frequency));
        text_frequency_tag.set("LIMIT");
        return;
    }
    text_frequency_tag.set(verdict == guard::Verdict::Denied ? "BLOCKED" : "");
    frequency_setting = frequency;

    text_summary.set(summary_label());
    const Level level = frame_level();
    // Morse and Carrier have nothing to change
    const bool frame_screen = framed() || is_prbs((Framing)framing_setting);
    button_frame.set_text(frame_screen ? "Frame: " + row_value(Row::Profile) : "Data frame: n/a");
    // fg_medium is the button face colour: n/a text in fg_dark stays readable
    const auto* theme = Theme::getInstance();
    button_frame.set_style(frame_screen ? level_style(level) : theme->fg_dark);
    const bool can = can_doppler();
    button_doppler.set_focusable(can);
    // yellow: a mode is set but nothing goes out (LEO without continuous TX,
    // Linear with offset and drift 0)
    button_doppler.set_style(!can ? theme->fg_dark : (l.doppler ? theme->fg_green : (doppler_mode ? theme->fg_yellow : theme->fg_red)));
    // yellow when not all of it goes out: cut to the frame, or a file in CW.
    // Morse has no frame capacity; its text always goes out whole.
    const size_t have = sends_file() ? file_len : payload.size();
    const bool cut = (Framing)framing_setting == Framing::Morse ? payload_source == 1
                                                                : payload_length() < have || (sends_file() && file_size > file_len);
    button_payload.set_style(level_style(cut && uses_payload() ? nonstandard : standard));
    button_payload.set_text(uses_payload() ? payload_label() : "-");
    if (keep_status) return;

    const LinkError error = satcore::check_link(l);
    if (error == LinkError::RateHigh)
        status("REFUSED: rate too high");
    else if (error == LinkError::RateLow)
        status("REFUSED: rate too low");
    else if (error != LinkError::None)
        status("REFUSED: invalid settings");
    else if (verdict != guard::Verdict::Allowed)
        show_verdict(verdict);
    else if (sends_file() && payload_file.empty())
        status("pick a file first");
    else if (stream_bits == 0 && uses_payload() && payload_length() == 0)
        status("payload is empty");
    else if (stream_bits == 0)
        status("REFUSED: frame too long");
    else
        status("ready");
}

// The span the carrier walks during the TX, with the signal around it. A
// pass stays within +-peak: checked as a walk from -peak to +peak. A drift
// walks for the burst, or the whole 15 minutes of a continuous TX, and stops
// at the range limit as the baseband does.
guard::Sweep SatelliteTxView::sweep(rf::Frequency frequency, const satcore::Link& l) const {
    int32_t from = l.doppler ? (int32_t)doppler_setting : 0;
    int32_t to = from;
    if (doppler_mode == doppler_leo) {
        from = -to;
    } else if (l.doppler) {
        uint32_t ms = continuous() ? guard::continuous_cap_ms : airtime_ms(l);
        if (ms > guard::continuous_cap_ms) ms = guard::continuous_cap_ms;  // 2000 Hz/s x 900 s still fits 32 bits
        to = limit(from + (int32_t)drift_setting * (int32_t)ms / 1000, ::satellite_tx::max_doppler_offset_hz, 1);
    }
    return guard::sweep(frequency, satcore::occupied_bw_hz(l), from, to - from, 1000);
}

void SatelliteTxView::show_verdict(guard::Verdict verdict) {
    static const char* const reasons[] = {"ready", "REFUSED: bad region", "REFUSED: protected band",
                                          "REFUSED: outside region band", "REFUSED: bandwidth > class", "",
                                          "REFUSED: duty-cycle limit"};
    if (verdict == guard::Verdict::TooLong)
        text_status.set(fmt("REFUSED: max % ms per TX", guard::max_tx_ms(region_index())));
    else
        status(reasons[(uint8_t)verdict <= 6 ? (uint8_t)verdict : 1]);
}

// One call site per message instead of a std::string built at each.
__attribute__((noinline)) void SatelliteTxView::status(const char* text) {
    text_status.set(text);
}

void SatelliteTxView::start_tx() {
    if (tx_active) return;

    refresh();
    // refresh() has already put the reason in the status line
    const satcore::Link l = link();
    if (satcore::check_link(l) != LinkError::None || stream_bits == 0 || (sends_file() && payload_file.empty())) return;

    const uint8_t region = region_index();
    const rf::Frequency frequency = field_frequency.value();
    const bool cont = continuous();
    // continuous: charged and timed as the whole 15 minutes
    const uint32_t airtime = cont ? guard::continuous_cap_ms : airtime_ms(l);

    const guard::Sweep sw = sweep(frequency, l);
    const guard::Verdict verdict = guard::check_tx(sw.freq_hz, sw.bw_hz, region, airtime, cont);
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
            text_status.set(fmt("REFUSED: wait % min", (wait + 59999) / 60000));
        else
            text_status.set(fmt("REFUSED: wait % s", (wait + 999) / 1000));
        return;
    }
    // charged before the baseband accepts: a refused burst costs budget, never the other way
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

    const uint32_t total_bits = stream_bits + (stream_bits - repeat_from) * (repeat() - 1);
    // continuous: no bit notices, the bar shows the time against the cap
    const uint32_t notice = cont ? 0 : total_bits / 64 + 1;
    tx_progress.set_max(cont ? ::satellite_tx::max_continuous_s : total_bits / notice);
    tx_progress.set_value(0);
    tx_active = true;
    tx_continuous = cont;
    tx_answered = false;
    tx_start_ms = now;
    tx_airtime_ms = airtime;
    tx_gain_db = transmitter_model.tx_gain();
    button_tx.set_text("STOP");
    // what the radio really got - Mayhem's global settings can still cut the
    // gain down or keep the amp off
    text_status.set("TX " + to_string_short_freq(frequency) + fmt(" % dB", transmitter_model.tx_gain()) + (transmitter_model.rf_amp() ? " +amp" : ""));

    // Channel bit errors keep off the preamble and the first sync word.
    const uint8_t e = error_setting;
    const uint8_t mode = e == 0 ? 0 : (e < 3 ? e : (uint8_t)::satellite_tx::ErrorMode::Ber);
    baseband::set_satellite_tx_config(SatelliteTxConfigureMessage{
        l.rate, l.deviation, (uint8_t)l.mod, (uint8_t)l.shape, l.flags,
        0, (uint32_t)stream_bits, notice, (uint16_t)repeat(), mode, error_bits,
        e >= 3 ? ber_thresholds[e - 3] : 0, now * 2654435761u + frame_count,
        framed() ? satcore::protected_bits((Framing)framing_setting, frame_params()) : 0, l.doppler ? (int32_t)doppler_setting : 0,
        (int16_t)(l.doppler && doppler_mode == doppler_linear ? (int32_t)drift_setting : 0), (uint8_t)cont,
        (uint16_t)(l.doppler && doppler_mode == doppler_leo ? pass_setting : 0), (uint16_t)repeat_from});
}

void SatelliteTxView::stop_tx() {
    transmitter_model.disable();
    baseband::set_satellite_tx_config(SatelliteTxConfigureMessage{0, 0, 0, 0, 0, 0, 0, 0});
    account_.end(chTimeNow());  // a STOP gives back the time not sent
    tx_active = false;
    button_tx.set_text("TX");
    frame_count++;
}

void SatelliteTxView::on_tx_progress(const uint32_t progress_value, const bool done) {
    if (!tx_active) return;
    // The baseband took it: save the settings once per TX, now that the
    // answer timeout is off and the M4 sends on during the SD write.
    if (!tx_answered) {
        tx_answered = true;
        save_now();
    }
    if (!done) {
        tx_progress.set_value(progress_value);
        return;
    }
    stop_tx();
    refresh(true);  // settings changed during the TX, and the next frame count
    // with errors on, the baseband reports the bits it flipped
    if (tx_continuous)
        status("TX stopped: 15 min cap");
    else if (error_setting)
        text_status.set(fmt("TX done, % bits flipped", progress_value));
    else
        text_status.set(fmt("TX done, % ms, % dB", tx_airtime_ms, tx_gain_db));
}

// The baseband's "done" can be lost in a full queue. Never stay keyed up
// much past the airtime the burst was allowed.
void SatelliteTxView::check_tx_timeout() {
    if (!tx_active) return;
    const uint32_t now = chTimeNow();
    if (tx_continuous) tx_progress.set_value((now - tx_start_ms) / 1000);  // seconds against the cap
    const bool refused = guard::tx_unanswered(now, tx_start_ms, tx_answered);
    if (!refused && !guard::tx_overdue(now, tx_start_ms, tx_airtime_ms)) return;
    stop_tx();
    refresh(true);
    status(refused ? "TX stopped: baseband refused" : "TX stopped: baseband silent");
}

// Saved between runs, under these keys. Red Data frame settings are not
// in here on purpose.
SettingBindings SatelliteTxView::bindings() {
    struct Number {
        const char* key;
        uint32_t SatelliteTxView::*value;
    };
    static const Number numbers[] = {
        {"preset", &SatelliteTxView::preset_setting},
        {"modulation", &SatelliteTxView::modulation_setting},
        {"rate", &SatelliteTxView::rate_setting},  // symbol rate, what files before "bitrate" have
        {"bitrate", &SatelliteTxView::bitrate_setting},
        {"shape", &SatelliteTxView::shape_setting},
        {"deviation", &SatelliteTxView::deviation_setting},
        {"framing", &SatelliteTxView::framing_setting},
        {"coding", &SatelliteTxView::coding_setting},
        {"scrambler", &SatelliteTxView::scrambler_setting},
        {"line_code", &SatelliteTxView::line_setting},
        {"repeat", &SatelliteTxView::repeat_setting},
        {"payload_source", &SatelliteTxView::payload_source},
        {"frame_profile", &SatelliteTxView::profile_setting},
        {"preamble", &SatelliteTxView::preamble_setting},
        {"preamble_pattern", &SatelliteTxView::pattern_setting},
        {"crc", &SatelliteTxView::crc_setting},
        {"bit_order", &SatelliteTxView::bit_order_setting},
        {"polarity", &SatelliteTxView::polarity_setting},
        {"scid", &SatelliteTxView::scid_setting},
        {"vcid", &SatelliteTxView::vcid_setting},
        {"start_counter", &SatelliteTxView::counter_setting},
        {"doppler_mode", &SatelliteTxView::doppler_mode},
        {"doppler_offset", &SatelliteTxView::doppler_setting},
        {"doppler_drift", &SatelliteTxView::drift_setting},
        {"doppler_pass", &SatelliteTxView::pass_setting},
    };
    struct Text {
        const char* key;
        std::string SatelliteTxView::*value;
    };
    static const Text texts[] = {
        {"region", &SatelliteTxView::region_name},
        {"payload", &SatelliteTxView::payload},
        {"payload_file", &SatelliteTxView::payload_file},
        {"sync_word", &SatelliteTxView::sync_setting},
        {"ax25_dest", &SatelliteTxView::dst_setting},
        {"ax25_source", &SatelliteTxView::src_setting},
    };
    constexpr size_t count = sizeof(numbers) / sizeof(numbers[0]) + sizeof(texts) / sizeof(texts[0]);
    // filled in place: push_back() would pull in the vector's grow code
    SettingBindings list(count + 1, BoundSetting{"frequency", &frequency_setting});
    for (size_t i = 0; i < count; i++) {
        const bool number = i < sizeof(numbers) / sizeof(numbers[0]);
        const Text& t = texts[number ? 0 : i - sizeof(numbers) / sizeof(numbers[0])];
        list[i] = number ? BoundSetting{numbers[i].key, &(this->*numbers[i].value)} : BoundSetting{t.key, &(this->*t.value)};
    }
    return list;
}

void SatelliteTxView::paint(Painter& painter) {
    View::paint(painter);
    struct Label {
        uint8_t column;
        uint8_t y;
        const char* text;
    };
    static const Label labels[] = {
        {0, 0, "Region"},
        {0, 20, "Preset"},
        {0, 40, "Mod"},
        {0, 60, "Bitrate"},
        {15, 60, "Shape"},
        {0, 80, "Frame"},
        {16, 80, "Code"},
        {0, 120, "Frequency"},
        {0, 140, "Payload"},
        {20, 140, "Repeat"},
        {0, 182, "Gain"},
        {8, 182, "dB"},
    };
    const auto* theme = Theme::getInstance();
    for (const Label& l : labels)
        painter.draw_string(screen_pos() + Point{l.column * 8, l.y}, theme->fg_light->font, theme->fg_light->foreground,
                            theme->bg_darkest->background, l.text);
}

SatelliteTxView::SatelliteTxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_satellite_tx);

    add_children({&options_region,
                  &text_region_tag,
                  &options_preset,
                  &options_modulation,
                  &text_deviation_label,
                  &field_deviation,
                  &text_deviation_unit,
                  &options_rate,
                  &options_shape,
                  &options_framing,
                  &options_coding,
                  &button_frame,
                  &field_frequency,
                  &text_frequency_tag,
                  &options_payload,
                  &field_repeat,
                  &button_payload,
                  &field_gain,
                  &check_amp,
                  &button_doppler,
                  &text_summary,
                  &button_tx,
                  &tx_progress,
                  &text_status,
                  &text_hint});

    OptionsField::options_t list;
    for (uint8_t i = 0; i < guard::region_count; i++) add(list, guard::regions[i].name, i);
    options_region.set_options(std::move(list));
    list.clear();
    for (uint8_t i = 0; i < preset_count; i++) add(list, presets[i].name, i);
    add(list, "Custom", custom_preset);
    options_preset.set_options(std::move(list));
    list.clear();
    for (uint8_t i = 0; i < modulation_count; i++)
        if (modulation_table[i].name[0]) add(list, modulation_table[i].name, i);
    options_modulation.set_options(std::move(list));
    list.clear();
    add(list, "Text", 0);
    add(list, "File", 1);
    options_payload.set_options(std::move(list));

    // Whatever the settings file says, it goes through the same checks as a
    // change on the screen. Old files only have "profile", which is ignored.
    if (payload.size() > payload_max) payload.resize(payload_max);
    // A name the table no longer has (CABLE, a corrupt file) lands on CUSTOM.
    bool region_found = false;
    for (uint8_t i = 0; i < guard::region_count; i++) {
        if (region_name == guard::regions[i].name) {
            region_setting = i;
            region_found = true;
        }
    }
    if (!region_found) {
        region_setting = fallback_region;
        region_name = guard::regions[fallback_region].name;
    }
    if (!bitrate_setting) {
        // A file from before "bitrate": its modulation numbers still count
        // pi/4-DQPSK and 32APSK, which are gone; those two get preset 1.
        const uint32_t m = modulation_setting;
        modulation_setting = (m == 6 || m == 10) ? modulation_count : m - (m > 6) - (m > 10);
        bitrate_setting = rate_setting ? rate_setting * bits() : 9600;
    }
    // a modulation or framing that was removed for space: the first preset
    if (modulation_setting >= modulation_count || !modulation_table[modulation_setting].name[0] || framing_setting == (uint32_t)Framing::RemovedTc ||
        framing_setting == (uint32_t)Framing::RemovedAx100)
        apply_preset(0);
    if (framing_setting >= (uint32_t)Framing::COUNT) framing_setting = (uint32_t)Framing::Raw;
    // shapes removed for space: the one left in the same family
    if (shape_setting == (uint32_t)Shape::GaussBT03) shape_setting = (uint32_t)Shape::GaussBT05;
    if (shape_setting == (uint32_t)Shape::RRC020 || shape_setting == (uint32_t)Shape::RRC050) shape_setting = (uint32_t)Shape::RRC035;
    frame_framing = framing_setting;
    check_frame_settings();
    options_region.set_selected_index(region_index(), false);
    options_modulation.set_by_value(modulation_setting);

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

    // continuous is never saved, see the destructor; before
    // update_gain_range(), which reads Repeat back from the field
    if (repeat_setting < 1 || repeat_setting > 20) repeat_setting = 1;
    field_repeat.set_value(repeat_setting, false);
    update_gain_range();
    field_gain.on_change = [this](int32_t v) {
        gain_setting = v;
    };

    field_repeat.on_change = [this](int32_t v) {
        repeat_setting = v;
        refresh();
    };

    options_region.on_change = [this](size_t index, OptionsField::value_t) {
        // The radio still has the old region's frequency, gain and amp.
        const bool stopped = tx_active;
        if (stopped) stop_tx();
        region_setting = index;
        region_name = guard::regions[region_index()].name;
        update_gain_range();
        if (!lab_region()) check_amp.set_value(false);
        refresh();
        if (stopped) status("TX stopped: region changed");
    };
    options_preset.on_change = [this](size_t, OptionsField::value_t v) {
        if (updating || (uint32_t)v >= preset_count) return;  // "Custom" keeps the fields
        apply_preset(v);
        updating = true;
        options_modulation.set_by_value(modulation_setting);
        updating = false;
        rebuild();
    };
    options_modulation.on_change = [this](size_t, OptionsField::value_t v) {
        if (updating) return;
        const Mod before = modulation().mod;
        modulation_setting = v;
        const Mod now = modulation().mod;
        // another family: its own default deviation
        if (uses_deviation(now) && (is_fsk(before) != is_fsk(now) || (before == Mod::PM) != (now == Mod::PM) || (before == Mod::AFSK) != (now == Mod::AFSK)))
            deviation_setting = default_deviation(now, rate_setting);
        changed();
    };
    // One handler shape for all the plain option fields: one copy of the code.
    // rebuild() works out rate_setting: it needs the old one for the deviation
    bind(options_rate, bitrate_setting);
    bind(options_framing, framing_setting);
    bind(options_coding, coding_setting);
    bind(options_shape, shape_setting);
    // OK or a tap; a tap reaches it even when n/a (not focusable)
    button_doppler.on_select = [this](Button&) {
        if (tx_active || !can_doppler()) return;
        return_focus = &button_doppler;
        nav_.push<DataFrameView>(*this, true);
    };
    button_frame.on_select = [this](Button&) {
        if (tx_active || modulation().mod == Mod::CW) return;
        return_focus = &button_frame;
        nav_.push<DataFrameView>(*this, false);
    };
    field_deviation.on_change = [this](int32_t v) {
        if (updating) return;
        deviation_setting = v;
        changed();
    };
    field_frequency.on_change = [this](rf::Frequency) {
        refresh();
    };
    field_frequency.on_edit = [this]() {
        if (tx_active) return;
        return_focus = &field_frequency;  // not the TX button: a second press would transmit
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
            status("RF amp: CUSTOM region only");
            return;
        }
        update_hint();
    };

    button_payload.on_select = [this](Button&) {
        if (tx_active || !uses_payload()) return;
        pick_payload();
    };

    button_tx.on_select = [this](Button&) {
        if (tx_active) {
            stop_tx();
            refresh(true);
            status("stopped");
            return;
        }
        start_tx();
    };

    ready = true;
    rebuild();
    // a file edited by hand, or values that did not survive the checks
    if (!matches_preset(preset_setting)) {
        preset_setting = custom_preset;
        for (uint32_t i = 0; i < preset_count; i++)
            if (matches_preset(i)) preset_setting = i;
    }
    updating = true;
    options_preset.set_selected_index(preset_setting < preset_count ? preset_setting : preset_count, false);
    updating = false;
}

// What a settings file may hold. A profile with red settings is not kept:
// the next start sends a valid frame.
void SatelliteTxView::clean_for_file() {
    if (profile_setting < satcore::profile_count && !(satcore::profiles[profile_setting].changes & satcore::profile_saved)) frame_defaults(true);
    if (row_level(Row::Sync) == corrupted) sync_setting.clear();  // red, even when typed by hand
    if (!repeat_setting) repeat_setting = 1;                      // continuous: never by surprise
}

// The file as leaving the app now would write it, so pulling the cable
// loses nothing. The live settings, red ones included, stay as they are.
void SatelliteTxView::save_now() {
    const uint32_t profile = profile_setting;
    const uint32_t repeat = repeat_setting;
    std::string sync = sync_setting;
    clean_for_file();
    settings_.save();
    // A red profile is the standard frame plus its own changes (any edit
    // makes it Manual), so applying it again brings every row back.
    if (profile_setting != profile) apply_profile(profile);
    repeat_setting = repeat;
    sync_setting.swap(sync);
}

SatelliteTxView::~SatelliteTxView() {
    clean_for_file();  // before settings_ writes the file
    transmitter_model.disable();
    transmitter_model.set_rf_amp(false);  // don't leave it on for the next app
    baseband::shutdown();
}

void SatelliteTxView::focus() {
    // Back from the keypad or the payload editor: stay where the user was.
    // Never the TX button by default, so a stray OK does not transmit.
    if (return_focus) {
        // The Data frame screen and the text keyboard edit the settings in
        // place, also when the user leaves with Back.
        if (return_focus == &button_frame || (return_focus == &button_payload && payload_source == 0)) refresh();
        return_focus->focus();
        return_focus = nullptr;
        return;
    }
    options_preset.focus();
}

// Mayhem moves the focus to the nearest widget by a distance score, and the
// full-width buttons beat the narrow fields beside them: Payload, Repeat,
// Gain and RF amp could not be reached with the arrows. The children are
// added in reading order, so walk them instead: left and right to the next
// field, up and down to the nearest field of the next row.
bool SatelliteTxView::on_key(const KeyEvent key) {
    const auto& list = children();
    const int n = list.size();
    int at = 0;
    while (at < n && !list[at]->has_focus()) at++;
    const bool vertical = key == KeyEvent::Up || key == KeyEvent::Down;
    if (at == n || (!vertical && key != KeyEvent::Left && key != KeyEvent::Right)) return false;
    const int step = (key == KeyEvent::Up || key == KeyEvent::Left) ? -1 : 1;
    const Rect here = list[at]->parent_rect();
    Widget* pick = nullptr;
    for (int i = at + step; i >= 0 && i < n; i += step) {
        Widget* const w = list[i];
        if (w->hidden() || !w->focusable()) continue;
        const Rect r = w->parent_rect();
        if (!vertical) {
            pick = w;
            break;
        }
        if (r.top() == here.top()) continue;
        if (pick && r.top() != pick->parent_rect().top()) break;  // past that row
        if (!pick || std::abs(r.left() - here.left()) < std::abs(pick->parent_rect().left() - here.left())) pick = w;
    }
    if (pick) {
        pick->focus();
        return true;
    }
    // before the first field Mayhem goes on to the back button
    return step > 0;
}

// The encoder on the Frame button steps the profile, as on the Data frame screen.
bool SatelliteTxView::on_encoder(const EncoderEvent delta) {
    if (!button_frame.has_focus() || tx_active || !(framed() || is_prbs((Framing)framing_setting))) return false;
    row_step(Row::Profile, delta);
    return true;
}

// Data frame

bool SatelliteTxView::framed() const {
    const Framing f = (Framing)framing_setting;
    return f == Framing::Raw || f == Framing::Ax25 || f == Framing::CcsdsTm;
}

satcore::FrameParams SatelliteTxView::standard_params() const {
    return satcore::standard_frame((Framing)framing_setting, rate_setting, bits(), has_conv((Coding)coding_setting));
}

satcore::FrameParams SatelliteTxView::frame_params() const {
    const Framing framing = (Framing)framing_setting;
    satcore::FrameParams fp = standard_params();
    const satcore::Crc standard_crc = fp.crc;
    if (preamble_setting != standard_value) fp.preamble = (uint8_t)preamble_setting;
    if (pattern_setting != standard_value) fp.pattern = frame_patterns[pattern_setting];
    if (crc_setting != standard_value) fp.crc = (satcore::Crc)crc_setting;
    if (wrong_crc && standard_crc != satcore::Crc::None) {
        fp.crc = standard_crc;
        fp.wrong_crc = true;
    }
    fp.lsb_first ^= bit_order_setting != 0;
    if (!sync_setting.empty()) {
        fp.sync_bits = (uint8_t)(sync_setting.size() * 4);
        fp.sync = 0;
        for (char c : sync_setting) fp.sync = (fp.sync << 4) | (uint32_t)(c <= '9' ? c - '0' : c - 'A' + 10);
    }
    if (scrambler_setting != 1) fp.scrambler = scrambler_setting ? (satcore::Scrambler)(scrambler_setting - 1) : satcore::Scrambler::None;
    const uint8_t least = satcore::min_preamble(framing, fp.scrambler);
    if (fp.preamble < least) fp.preamble = least;
    fp.scid = (uint16_t)scid_setting;
    fp.vcid = (uint8_t)vcid_setting;
    fp.counter = (uint8_t)(counter_setting + frame_count);
    clean_callsign(dst_setting, fp.dst, fp.dst_ssid);
    clean_callsign(src_setting, fp.src, fp.src_ssid);
    return fp;
}

uint8_t SatelliteTxView::frame_rows(Row* rows, bool doppler) const {
    const Framing f = (Framing)framing_setting;
    const bool ccsds = f == Framing::CcsdsTm;
    const bool data = framed() || is_prbs(f);  // Morse and Carrier have no rows
    uint8_t n = 0;
    for (uint8_t i = 0; i < (uint8_t)Row::COUNT; i++) {
        const Row r = (Row)i;
        if ((r >= Row::Mode) != doppler) continue;
        bool on;
        switch (r) {
            case Row::Profile:
            case Row::Errors:
                on = data;
                break;
            case Row::Polarity:
                on = can_invert();
                break;
            case Row::ErrorBits:
                on = data && (error_setting == 1 || error_setting == 2);
                break;
            case Row::Mode:
                on = true;
                break;
            case Row::Doppler:
                on = doppler_mode != doppler_off;
                break;
            case Row::Drift:
                on = doppler_mode == doppler_linear;
                break;
            case Row::Pass:
                on = doppler_mode == doppler_leo;
                break;
            case Row::Sync:
                on = framed() && f != Framing::Ax25;
                break;
            case Row::Scid:
            case Row::Vcid:
            case Row::Counter:
                on = ccsds;
                break;
            case Row::Dest:
            case Row::Source:
                on = f == Framing::Ax25;
                break;
            case Row::Line:
                on = line_mask > 1;
                break;
            default:
                on = framed();
                break;
        }
        if (on) rows[n++] = r;
    }
    return n;
}

std::string SatelliteTxView::row_value(Row row) const {
    const satcore::FrameParams fp = frame_params();
    switch (row) {
        case Row::Profile:
            return profile_setting < satcore::profile_count ? satcore::profiles[profile_setting].name : "Manual";
        case Row::Errors:
            return error_names[error_setting];
        case Row::ErrorBits:
            return to_string_dec_uint(error_bits);
        case Row::Preamble:
            return fmt((Framing)framing_setting == Framing::Ax25 ? "% flags" : "% B", fp.preamble);
        case Row::Pattern:
            return hex(fp.pattern, 2);
        case Row::Crc:
            return crc_names[fp.wrong_crc ? 4 : (int)fp.crc];
        case Row::Polarity:
            return polarity_setting ? "Inverted" : "Normal";
        case Row::BitOrder:
            return fp.lsb_first ? "LSB first" : "MSB first";
        case Row::Sync:
            return fp.sync_bits ? hex(fp.sync, fp.sync_bits / 4) : "none";
        case Row::Scid:
            return to_string_dec_uint(scid_setting);
        case Row::Vcid:
            return to_string_dec_uint(vcid_setting);
        case Row::Counter:
            return to_string_dec_uint(counter_setting);
        case Row::Dest:
            return dst_setting;
        case Row::Source:
            return src_setting;
        case Row::Scrambler:
            return scrambler_names[(int)fp.scrambler];
        case Row::Mode:
            // what LEO is missing: Repeat 0, which only CUSTOM offers
            if (doppler_mode == doppler_leo) return continuous() ? "LEO pass" : (lab_region() ? "LEO: Repeat 0" : "LEO: CUSTOM only");
            return doppler_mode == doppler_linear ? "Linear" : "Off";
        case Row::Doppler:
            return signed_text((int32_t)doppler_setting, true);
        case Row::Drift:
            return signed_text((int32_t)drift_setting, false);
        case Row::Pass:
            return fmt("% s", pass_setting);
        default:
            return line_names[line_setting];
    }
}

Level SatelliteTxView::row_level(Row row) const {
    const satcore::FrameParams fp = frame_params();
    const satcore::FrameParams sf = standard_params();
    switch (row) {
        case Row::Errors:
        case Row::ErrorBits:
            return error_setting ? corrupted : standard;
        case Row::Preamble:
            return fp.preamble == sf.preamble ? standard : (fp.preamble > sf.preamble ? custom : nonstandard);
        case Row::Pattern:
            return fp.pattern == sf.pattern ? standard : nonstandard;
        case Row::Crc:
            return fp.wrong_crc ? corrupted : (fp.crc == sf.crc ? standard : nonstandard);
        case Row::Polarity:
            // NRZ-I (AX.25) and NRZ-M do not care about polarity
            if (!polarity_setting) return standard;
            return (Framing)framing_setting == Framing::Ax25 || line_setting == (uint32_t)LineCode::NrzM ? custom : nonstandard;
        case Row::BitOrder:
            return fp.lsb_first == sf.lsb_first ? standard : nonstandard;
        case Row::Sync:
            if (fp.sync_bits != sf.sync_bits) return nonstandard;
            if (fp.sync == sf.sync) return standard;
            // the standard word inverted: the Wrong sync profile, red
            return sf.sync_bits && fp.sync == (~sf.sync & (0xFFFFFFFFu >> (32 - sf.sync_bits))) ? corrupted : nonstandard;
        case Row::Scid:
            return scid_setting == 0x0AB ? standard : custom;
        case Row::Vcid:
            return vcid_setting ? custom : standard;
        case Row::Counter:
            return counter_setting ? custom : standard;
        case Row::Dest:
            return dst_setting == "CQ-0" ? standard : custom;
        case Row::Source:
            return src_setting == "N0CALL-0" ? standard : custom;
        case Row::Scrambler:
            return fp.scrambler == sf.scrambler ? standard : nonstandard;
        case Row::Mode:
            return doppler_mode ? nonstandard : standard;  // the receiver has to track it
        case Row::Doppler:
            return doppler_setting ? nonstandard : standard;
        case Row::Drift:
            return drift_setting ? nonstandard : standard;
        default:
            return standard;  // the profile has its own colour, the line code is a link setting
    }
}

Level SatelliteTxView::frame_level() const {
    Row rows[(size_t)Row::COUNT];
    const uint8_t n = frame_rows(rows);
    Level worst = standard;
    for (uint8_t i = 0; i < n; i++) {
        const Level l = row_level(rows[i]);
        if (l > worst) worst = l;
    }
    return worst;
}

// What a receiver set up for the standard frame should make of the burst;
// the rule is satcore::expectation().
Outcome SatelliteTxView::expectation() const {
    const bool broken = framed() && (frame_params().wrong_crc || row_level(Row::Sync) != standard);
    Row rows[(size_t)Row::COUNT];
    const uint8_t n = frame_rows(rows);
    bool nonstandard_row = false;
    for (uint8_t i = 0; i < n; i++) nonstandard_row |= row_level(rows[i]) == nonstandard;
    return satcore::expectation(satcore::has_fec((Framing)framing_setting, (Coding)coding_setting), broken, error_setting,
                                error_bits, nonstandard_row);
}

void SatelliteTxView::frame_defaults(bool keep_identity) {
    profile_setting = 0;
    preamble_setting = pattern_setting = crc_setting = standard_value;
    bit_order_setting = polarity_setting = 0;
    sync_setting.clear();
    if (!keep_identity) {
        scid_setting = 0x0AB;
        vcid_setting = counter_setting = 0;
        dst_setting = "CQ-0";
        src_setting = "N0CALL-0";
    }
    scrambler_setting = 1;
    error_setting = 0;
    error_bits = 4;
    wrong_crc = false;
}

// A profile is the standard frame plus damage: who sends it (callsigns,
// SCID, VCID, counter) stays.
void SatelliteTxView::apply_profile(uint32_t index) {
    frame_defaults(true);
    const FrameProfile& p = satcore::profiles[index];
    profile_setting = index;
    error_setting = p.errors;
    if (p.error_bits) error_bits = p.error_bits;
    polarity_setting = (p.changes & satcore::profile_invert) ? 1 : 0;
    if (p.changes & satcore::profile_weak_sync) preamble_setting = 0;
    wrong_crc = p.changes & satcore::profile_wrong_crc;
    if (p.changes & satcore::profile_wrong_sync) {
        const satcore::FrameParams sf = standard_params();
        if (sf.sync_bits) sync_setting = hex(~sf.sync, sf.sync_bits / 4);
    }
}

// Profiles that would change nothing here are skipped.
bool SatelliteTxView::profile_applies(uint32_t index) const {
    const uint8_t changes = satcore::profiles[index].changes;
    const satcore::FrameParams sf = standard_params();
    return !((changes & satcore::profile_wrong_sync) && !sf.sync_bits) &&
           !((changes & satcore::profile_wrong_crc) && sf.crc == satcore::Crc::None) &&
           !((changes & satcore::profile_invert) && !can_invert());
}

// Values from the settings file go through the same limits as the screen.
void SatelliteTxView::check_frame_settings() {
    struct Limit {
        uint32_t SatelliteTxView::*value;
        uint16_t max;
        uint16_t fallback;
    };
    static const Limit limits[] = {
        {&SatelliteTxView::preamble_setting, 128, standard_value},
        {&SatelliteTxView::pattern_setting, sizeof(frame_patterns) - 1, standard_value},
        {&SatelliteTxView::crc_setting, (uint16_t)satcore::Crc::COUNT - 1, standard_value},
        {&SatelliteTxView::bit_order_setting, 1, 0},
        {&SatelliteTxView::polarity_setting, 1, 0},
        {&SatelliteTxView::scid_setting, 1023, 0x0AB},
        {&SatelliteTxView::vcid_setting, 7, 0},
        {&SatelliteTxView::counter_setting, 255, 0},
        {&SatelliteTxView::scrambler_setting, 3, 1},
        {&SatelliteTxView::line_setting, 2, 0},
    };
    for (const Limit& l : limits)
        if (this->*l.value > l.max) this->*l.value = l.fallback;
    bool hex_ok = sync_setting.size() <= 8 && !(sync_setting.size() & 1);
    for (char c : sync_setting) hex_ok &= (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
    if (!hex_ok) sync_setting.clear();
    // in range and on the step, or off
    if (limit((int32_t)doppler_setting, ::satellite_tx::max_doppler_offset_hz, 100) != (int32_t)doppler_setting) doppler_setting = 0;
    if (limit((int32_t)drift_setting, ::satellite_tx::max_doppler_drift_hz_s, 10) != (int32_t)drift_setting) drift_setting = 0;
    if (pass_setting < ::satellite_tx::min_pass_s || pass_setting > ::satellite_tx::max_pass_s || pass_setting % 10) pass_setting = 600;
    // no mode in the file (or a bad one): an old offset or drift was Linear
    if (doppler_mode >= doppler_unset) doppler_mode = doppler_setting || drift_setting ? doppler_linear : doppler_off;
    char call[7];
    uint8_t ssid;
    dst_setting = clean_callsign(dst_setting, call, ssid);
    src_setting = clean_callsign(src_setting, call, ssid);
    if (profile_setting != manual_profile && (profile_setting >= satcore::profile_count || !(satcore::profiles[profile_setting].changes & satcore::profile_saved)))
        profile_setting = 0;
}

namespace {

uint32_t step_in(uint32_t value, int delta, uint32_t lo, uint32_t hi) {
    const int32_t v = (int32_t)value + delta;
    return v < (int32_t)lo ? hi : (v > (int32_t)hi ? lo : (uint32_t)v);  // wraps around
}

}  // namespace

// delta is +-1, or +-10 from Left/Right: only Doppler and drift take the
// big step (1 kHz, 100 Hz/s), the other rows move one place.
void SatelliteTxView::row_step(Row row, int delta) {
    if (row < Row::Doppler) delta = delta > 0 ? 1 : -1;
    const Framing framing = (Framing)framing_setting;
    const satcore::FrameParams fp = frame_params();
    const satcore::FrameParams sf = standard_params();
    switch (row) {
        case Row::Profile: {
            uint32_t i = profile_setting < satcore::profile_count ? profile_setting : 0;
            do {
                i = step_in(i, delta, 0, satcore::profile_count - 1);
            } while (!profile_applies(i));
            apply_profile(i);
        }
            refresh();
            return;
        case Row::Line:
            // a link setting, presets compare it
            do {
                line_setting = step_in(line_setting, delta, 0, 2);
            } while (!(line_mask & (1u << line_setting)));
            changed();
            return;
        case Row::Errors:
            error_setting = (uint8_t)step_in(error_setting, delta, 0, satcore::error_choices - 1);
            break;
        case Row::ErrorBits:
            error_bits = (uint8_t)step_in(error_bits, delta, 1, ::satellite_tx::max_error_count);
            break;
        case Row::Preamble:
            preamble_setting = step_in(fp.preamble, delta, satcore::min_preamble(framing, fp.scrambler), 128);
            break;
        case Row::Pattern: {
            uint32_t i = 0;
            while (frame_patterns[i] != fp.pattern) i++;
            pattern_setting = step_in(i, delta, 0, sizeof(frame_patterns) - 1);
            break;
        }
        case Row::Crc: {
            // "Wrong" only where the framing has a CRC to break
            const uint32_t v = step_in(fp.wrong_crc ? 4 : (uint32_t)fp.crc, delta, 0, sf.crc == satcore::Crc::None ? 3 : 4);
            wrong_crc = v == 4;
            crc_setting = v == 4 ? standard_value : v;
            break;
        }
        case Row::Polarity:
            polarity_setting ^= 1;
            break;
        case Row::BitOrder:
            bit_order_setting ^= 1;
            break;
        case Row::Sync:
            sync_setting.clear();  // back to the standard; OK types a new one
            break;
        case Row::Scid:
            scid_setting = step_in(scid_setting, delta, 0, 1023);
            break;
        case Row::Vcid:
            vcid_setting = step_in(vcid_setting, delta, 0, 7);
            break;
        case Row::Counter:
            counter_setting = step_in(counter_setting, delta, 0, 255);
            break;
        case Row::Scrambler: {
            const uint32_t v = step_in((uint32_t)fp.scrambler, delta, 0, 2);
            scrambler_setting = v == (uint32_t)sf.scrambler ? 1 : (v ? v + 1 : 0);
            break;
        }
        case Row::Mode:
            doppler_mode = step_in(doppler_mode, delta, doppler_off, doppler_leo);
            refresh();
            return;
        case Row::Doppler:
            doppler_setting = limit((int32_t)doppler_setting + delta * 100, ::satellite_tx::max_doppler_offset_hz, 100);
            refresh();
            return;
        case Row::Drift:
            drift_setting = limit((int32_t)drift_setting + delta * 10, ::satellite_tx::max_doppler_drift_hz_s, 10);
            refresh();
            return;
        case Row::Pass:
            pass_setting = step_in(pass_setting, delta * 10, ::satellite_tx::min_pass_s, ::satellite_tx::max_pass_s);
            refresh();
            return;
        default:
            return;  // callsigns: text only
    }
    profile_setting = manual_profile;
    refresh();
}

void SatelliteTxView::row_select(Row row) {
    std::string* target = row == Row::Sync ? &sync_setting : (row == Row::Dest ? &dst_setting : (row == Row::Source ? &src_setting : nullptr));
    if (!target) {
        row_step(row, 1);
        return;
    }
    // The keyboard edits a copy: Back leaves the setting as it was.
    edit_text = *target;
    if (row == Row::Sync && edit_text.empty() && frame_params().sync_bits) edit_text = row_value(row);  // start from the standard word
    text_prompt(nav_, edit_text, row == Row::Sync ? 8 : 9, row == Row::Sync ? ENTER_KEYBOARD_MODE_HEX : ENTER_KEYBOARD_MODE_ALPHA,
                [this, row, target](std::string& value) {
                    if (row == Row::Sync) {
                        // hex digits in whole bytes, 8 to 32 bits; the standard word
                        // typed back counts as standard
                        size_t n = 0;
                        for (char c : value)
                            if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')) value[n++] = c;
                        if (n & 1) return;  // half a byte: keep the old word
                        value.resize(n);
                        sync_setting.clear();
                        if (row_value(Row::Sync) != value) sync_setting = value;
                    } else {
                        char call[7];
                        uint8_t ssid;
                        *target = clean_callsign(value, call, ssid);
                    }
                    profile_setting = manual_profile;
                    refresh();
                });
}

FrameRows::FrameRows(Rect parent_rect, SatelliteTxView& owner, bool doppler)
    : Widget{parent_rect}, owner_{owner}, doppler_{doppler} {
    set_focusable(true);
}

void FrameRows::paint(Painter& painter) {
    const Rect r = screen_rect();
    Row rows[(size_t)Row::COUNT];
    const uint8_t n = owner_.frame_rows(rows, doppler_);
    if (selected_ >= n) selected_ = n - 1;
    // more rows than lines: the list scrolls with the selection
    if (selected_ < top_) top_ = selected_;
    if (selected_ >= top_ + visible_rows) top_ = selected_ - visible_rows + 1;
    if (top_ + visible_rows > n) top_ = n > visible_rows ? n - visible_rows : 0;
    painter.fill_rectangle(r, Theme::getInstance()->bg_darkest->background);

    // The profile, and the expectation line, take the colour of what the
    // receiver should make of the burst; cyan = decodes but is not standard.
    const Level level = owner_.frame_level();
    const Outcome outcome = owner_.expectation();
    static const Level outcome_level[] = {custom, nonstandard, corrupted, corrupted};
    const Level expect = outcome == Outcome::Decode && level == standard ? standard : outcome_level[(int)outcome];

    for (uint8_t i = top_; i < n && i < top_ + visible_rows; i++) {
        const Point at{r.left(), r.top() + (i - top_) * 16};
        const bool peak = rows[i] == Row::Doppler && owner_.doppler_mode == SatelliteTxView::doppler_leo;
        painter.draw_string(at, *Theme::getInstance()->fg_light, peak ? "Peak" : row_labels[(int)rows[i]]);
        const Style& style = *level_style(rows[i] == Row::Profile ? expect : owner_.row_level(rows[i]));
        const std::string value = owner_.row_value(rows[i]);
        const Point value_at{r.right() - 4 - (int)value.size() * 8, at.y()};
        if (has_focus() && i == selected_)
            painter.draw_string(value_at, style.invert(), value);
        else
            painter.draw_string(value_at, style, value);
    }

    if (doppler_) return;  // the burst lines belong to the frame
    const bool too_long = owner_.stream_bits == 0 && owner_.payload_length() > 0;
    const Point summary{r.left(), r.bottom() - 34};
    painter.draw_string(summary, *level_style(too_long ? corrupted : level),
                        too_long ? "too long: no TX" : fmt("%/4096 b ", owner_.stream_bits) + level_words[level]);
    painter.draw_string(summary + Point{0, 16}, *level_style(expect), outcome_words[(int)outcome]);
}

void FrameRows::step(int delta) {
    Row rows[(size_t)Row::COUNT];
    owner_.frame_rows(rows, doppler_);
    if (delta)
        owner_.row_step(rows[selected_], delta);
    else
        owner_.row_select(rows[selected_]);
    static_cast<DataFrameView*>(parent())->update();
}

bool FrameRows::on_key(KeyEvent key) {
    Row rows[(size_t)Row::COUNT];
    const uint8_t n = owner_.frame_rows(rows, doppler_);
    switch (key) {
        case KeyEvent::Up:
            if (selected_ == 0) return false;
            selected_--;
            break;
        case KeyEvent::Down:
            if (selected_ + 1 >= n) return false;  // on to Defaults
            selected_++;
            break;
        case KeyEvent::Left:
            step(-10);
            break;
        case KeyEvent::Right:
            step(10);
            break;
        case KeyEvent::Select:
            step(0);
            break;
        default:
            return false;
    }
    set_dirty();
    return true;
}

bool FrameRows::on_encoder(EncoderEvent delta) {
    step(delta > 0 ? 1 : -1);
    return true;
}

// The Data frame screen, or with doppler the Doppler screen: the same list
// with the other rows.
DataFrameView::DataFrameView(NavigationView&, SatelliteTxView& owner, bool doppler)
    : owner_{owner}, doppler_{doppler} {
    add_children({&rows, &button_defaults});
    button_defaults.on_select = [this](Button&) {
        if (doppler_)
            owner_.doppler_mode = SatelliteTxView::doppler_off;
        else
            owner_.frame_defaults();
        owner_.refresh();
        update();
    };
}

std::string DataFrameView::title() const {
    return doppler_ ? "Doppler" : "Data frame";
}

void DataFrameView::focus() {
    update();  // back from the keyboard
    rows.focus();
}

void DataFrameView::update() {
    rows.set_dirty();
}

static_assert(sizeof(ModEntry::name) - 1 == 10, "modulation names = width of options_modulation");
static_assert(sizeof(Preset::name) - 1 == 22, "preset names = width of options_preset");

}  // namespace ui::external_app::satellite_tx
