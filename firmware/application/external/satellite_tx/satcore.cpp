/*
 * satcore - see satcore.hpp.
 *
 * The whole app has to fit in 32k, so CRCs, the randomizer and the Galois
 * field arithmetic run bit by bit, without tables.
 *
 * Copyright (C) 2026 radon
 * GPL-3.0-or-later
 */

#include "satcore.hpp"

namespace ui::external_app::satellite_tx::satcore {

namespace flag = ::satellite_tx::flag;
using namespace ::satellite_tx;

// Link

uint8_t bits_per_symbol(Mod mod) {
    switch (mod) {
        case Mod::QPSK:
        case Mod::OQPSK:
            return 2;
        case Mod::PSK8:
            return 3;
        case Mod::APSK16:
        case Mod::QAM16:
            return 4;
        default:
            return 1;
    }
}

static bool is_rrc(Shape shape) {
    return shape == Shape::RRC035;
}

// The symbol fetch on top of a heavy sample loop must fit the M4's spare time.
static bool fetch_fits(uint32_t rate, Mod mod, uint32_t spare) {
    return rate * (symbol_cycles + bit_cycles * bits_per_symbol(mod)) <= spare;
}

static LinkError rate_in(uint32_t rate, uint32_t lo, uint32_t hi) {
    if (rate < lo) return LinkError::RateLow;
    if (rate > hi) return LinkError::RateHigh;
    return LinkError::None;
}

LinkError check_link(const Link& link) {
    if (link.mod >= Mod::COUNT) return LinkError::BadMod;
    if (link.shape >= Shape::COUNT) return LinkError::BadShape;
    const uint8_t prbs = link.flags & flag::prbs_mask;
    if ((prbs & (prbs - 1)) || (link.flags & flag::reserved)) return LinkError::BadFlags;
    if (link.rate > max_fsk_rate) return LinkError::RateHigh;

    const Mod m = link.mod;
    const bool manchester = link.flags & flag::manchester;
    const uint32_t rate = link.rate * (manchester ? 2 : 1);
    const bool one_bit = m == Mod::FSK || m == Mod::BPSK || m == Mod::PM;
    const bool gauss = link.shape == Shape::GaussBT05;
    // removed for space; the app maps saved ones to 0.5 and 0.35
    if (link.shape == Shape::GaussBT03 || link.shape == Shape::RRC020 || link.shape == Shape::RRC050) return LinkError::BadShape;

    if (manchester && !one_bit) return LinkError::BadFlags;
    if ((link.flags & flag::diff) && !one_bit && m != Mod::QPSK) return LinkError::BadFlags;
    if (link.subcarrier != 0 && m != Mod::PM) return LinkError::BadSubcarrier;
    // Doppler turns the phase the FSK, PM and CW paths keep anyway
    if (link.doppler && !((doppler_mods >> (int)m) & 1)) return LinkError::BadFlags;

    switch (m) {
        case Mod::FSK:
            if (is_rrc(link.shape)) return LinkError::BadShape;
            if (rate_in(rate, min_data_rate, max_fsk_rate) != LinkError::None) return rate_in(rate, min_data_rate, max_fsk_rate);
            if (link.deviation < 1 || link.deviation > max_fsk_deviation) return LinkError::BadDeviation;
            if (gauss && !fetch_fits(rate, m, gauss_fetch_cycles_s)) return LinkError::RateHigh;
            return LinkError::None;
        case Mod::AFSK:
            if (link.shape != Shape::Plain) return LinkError::BadShape;
            if (link.flags & ~flag::prbs_mask) return LinkError::BadFlags;
            if (link.rate != afsk_rate) return rate_in(link.rate, afsk_rate, afsk_rate);
            if (link.deviation < 1 || link.deviation > max_afsk_deviation) return LinkError::BadDeviation;
            return LinkError::None;
        case Mod::CW:
            if (link.shape != Shape::Plain) return LinkError::BadShape;
            if (link.flags) return LinkError::BadFlags;
            return rate_in(rate, min_cw_rate, max_cw_rate);
        case Mod::PM:
            if (link.shape != Shape::Plain) return LinkError::BadShape;
            if (rate_in(rate, min_data_rate, max_linear_rate) != LinkError::None) return rate_in(rate, min_data_rate, max_linear_rate);
            if (link.deviation < min_pm_index || link.deviation > max_pm_index) return LinkError::BadDeviation;
            if (link.subcarrier == 0) return LinkError::None;
            if (manchester) return LinkError::BadFlags;
            if (link.subcarrier > max_subcarrier_ratio || link.subcarrier * rate > max_subcarrier_hz)
                return LinkError::BadSubcarrier;
            return LinkError::None;
        default:
            if (gauss) return LinkError::BadShape;
            if (is_rrc(link.shape) && !fetch_fits(rate, m, rrc_fetch_cycles_s)) return LinkError::RateHigh;
            return rate_in(rate, min_data_rate, max_linear_rate);
    }
}

// Errs wide; it only feeds the band-edge check.
uint32_t occupied_bw_hz(const Link& link) {
    const uint64_t rate = (uint64_t)link.rate * ((link.flags & flag::manchester) ? 2 : 1);
    uint64_t bw;
    switch (link.mod) {
        case Mod::FSK:
            bw = 2ull * link.deviation + rate;  // Carson
            // hard frequency steps splatter past Carson, measured up to 17 % at 99 % power
            if (link.shape == Shape::Plain) bw = bw * 5 / 4;
            break;
        case Mod::AFSK:
            bw = 2ull * (link.deviation + 2200 + 1200);  // Carson on the 2200 Hz tone plus the keying sidebands
            break;
        case Mod::CW:
            bw = 500;
            break;
        case Mod::PM: {
            // Carson with the index in rad: 2 (m + 1) fmax. On a subcarrier the second
            // harmonic already holds more than 1 % at m = 0.8, so give it m + 1.2.
            if (link.subcarrier) {
                const uint64_t fmax = (uint64_t)link.subcarrier * rate + rate;
                bw = 2ull * (link.deviation + 1200) * fmax / 1000;
            } else {
                bw = 2ull * (link.deviation + 1000) * rate / 1000;
            }
            break;
        }
        default:
            // RRC 0.35, or half-cosine edges: 99 % power measured at 2.82 x rate
            bw = link.shape == Shape::RRC035 ? rate * 135 / 100 : rate * 16 / 5;
            break;
    }
    return bw > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)bw;
}

uint32_t airtime_ms(const Link& link, uint32_t stream_bits, uint32_t repeat) {
    const bool manchester = link.flags & flag::manchester;
    const uint64_t rate = (uint64_t)link.rate * (manchester ? 2 : 1);
    if (rate == 0) return 0xFFFFFFFFu;
    uint64_t bits = (uint64_t)stream_bits * (repeat ? repeat : 1);
    if (link.flags & flag::conv) bits = 2 * (bits + conv_tail_bits);
    if (manchester) bits *= 2;
    const uint8_t bps = bits_per_symbol(link.mod);
    uint64_t symbols = (bits + bps - 1) / bps;
    if (is_rrc(link.shape) && link.mod != Mod::FSK) symbols += rrc_tail_symbols;
    const uint64_t ms = (symbols * 1000 + rate - 1) / rate;
    return ms > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)ms;
}

// Checksums and codes

// CRC-16/X.25, the AX.25 frame check sequence
uint16_t crc_x25(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (uint16_t)(crc >> 1);
    }
    return crc ^ 0xFFFF;
}

uint16_t crc16_ccitt(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (uint8_t bit = 0; bit < 8; bit++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

void ccsds_randomize(uint8_t* data, size_t len) {
    // the register holds the last 8 sequence bits, oldest on top
    uint8_t reg = 0xFF;
    for (size_t i = 0; i < len; i++) {
        uint8_t pn = 0;
        for (uint8_t b = 0; b < 8; b++) {
            pn = (uint8_t)((pn << 1) | (reg >> 7));
            const uint8_t next = (reg ^ (reg >> 2) ^ (reg >> 4) ^ (reg >> 7)) & 1;
            reg = (uint8_t)((reg << 1) | next);
        }
        data[i] ^= pn;
    }
}

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) {
        if (b & 1) r ^= a;
        b >>= 1;
        a = (a & 0x80) ? (uint8_t)((a << 1) ^ 0x87) : (uint8_t)(a << 1);  // x^8 = x^7 + x^2 + x + 1
    }
    return r;
}

// Conventional <-> Berlekamp (dual) basis, CCSDS 131.0-B annex F. Row 7 - k
// is the image of bit k.
static const uint8_t to_dual[8] = {0x8D, 0xEF, 0xEC, 0x86, 0xFA, 0x99, 0xAF, 0x7B};
static const uint8_t from_dual[8] = {0xC5, 0x42, 0x2E, 0xFD, 0xF0, 0x79, 0xAC, 0xCC};

static uint8_t change_basis(const uint8_t* rows, uint8_t x) {
    uint8_t r = 0;
    for (uint8_t k = 0; k < 8; k++)
        if (x & (1u << k)) r ^= rows[7 - k];
    return r;
}

void rs_encode(uint8_t* block, size_t data_len, bool dual_basis) {
    uint8_t alpha11 = 1;
    for (uint8_t i = 0; i < 11; i++) alpha11 = gf_mul(alpha11, 2);
    uint8_t root = 1;
    for (uint8_t i = 0; i < 112; i++) root = gf_mul(root, alpha11);

    uint8_t g[33]{};  // g[i] = coefficient of x^i
    g[0] = 1;
    for (uint8_t j = 0; j < 32; j++) {
        for (uint8_t i = j + 1; i > 0; i--) g[i] = g[i - 1] ^ gf_mul(g[i], root);
        g[0] = gf_mul(g[0], root);
        root = gf_mul(root, alpha11);
    }

    uint8_t r[32]{};  // remainder, r[31] = highest power
    for (size_t n = 0; n < data_len; n++) {
        const uint8_t d = dual_basis ? change_basis(from_dual, block[n]) : block[n];
        const uint8_t fb = d ^ r[31];
        for (uint8_t i = 31; i > 0; i--) r[i] = r[i - 1] ^ gf_mul(fb, g[i]);
        r[0] = gf_mul(fb, g[0]);
    }
    for (uint8_t i = 0; i < 32; i++)
        block[data_len + i] = dual_basis ? change_basis(to_dual, r[31 - i]) : r[31 - i];
}

uint32_t crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++)
            crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}

uint8_t reverse_bits(uint8_t b) {
    b = (uint8_t)((b >> 4) | (b << 4));
    b = (uint8_t)(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
    return (uint8_t)(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
}

size_t crc_length(Crc crc) {
    return crc == Crc::None ? 0 : (crc == Crc::Crc32 ? 4 : 2);
}

// Bit stream writer, MSB first into out. NRZ-I and G3RUH work on the line
// bits, so they live here.
namespace {
struct BitSink {
    uint8_t* out;
    size_t cap_bits;
    size_t n;
    uint32_t lfsr;
    uint8_t level;
    bool nrzi;
    bool g3ruh;
    bool overflow;

    void put(uint8_t bit) {
        if (nrzi) {
            if (!bit) level ^= 1;
            bit = level;
        }
        if (g3ruh) {
            bit = (uint8_t)((bit ^ (lfsr >> 16) ^ (lfsr >> 11)) & 1);
            lfsr = (lfsr << 1) | bit;
        }
        if (n >= cap_bits) {
            overflow = true;
            return;
        }
        const uint8_t mask = (uint8_t)(0x80 >> (n & 7));
        if (bit)
            out[n >> 3] |= mask;
        else
            out[n >> 3] &= (uint8_t)~mask;
        n++;
    }

    void put_bits(uint32_t value, uint8_t count) {
        while (count) put((value >> --count) & 1);
    }

    // HDLC sends LSB first
    void put_bytes(const uint8_t* p, size_t count, bool lsb_first) {
        for (size_t i = 0; i < count; i++) put_bits(lsb_first ? reverse_bits(p[i]) : p[i], 8);
    }

    void put_fill(uint8_t value, size_t count, bool lsb_first) {
        for (size_t i = 0; i < count; i++) put_bytes(&value, 1, lsb_first);
    }
};
}  // namespace

// Framings

FrameParams standard_frame(Framing framing, uint32_t rate) {
    FrameParams fp{0, 0x55, Crc::None, false, false, 0, 0, Scrambler::None, 0x0AB, 0, 0, "CQ", 0, "N0CALL", 0};
    switch (framing) {
        case Framing::CcsdsTm:
            fp.scrambler = Scrambler::Ccsds;
            fp.preamble = 16;
            fp.crc = Crc::Ccitt;
            fp.sync_bits = 32;
            fp.sync = 0x1ACFFC1D;
            break;
        case Framing::Ax25: {
            // ~50 ms of flags so the far end can find the clock (and, with
            // G3RUH, get its descrambler in step); 9600 Bd style links scramble
            const uint32_t flags = rate / 160;
            fp.preamble = (uint8_t)(flags < 4 ? 4 : (flags > 120 ? 120 : flags));
            fp.pattern = 0x7E;
            fp.crc = Crc::X25;
            fp.lsb_first = true;
            fp.scrambler = rate >= 4800 ? Scrambler::G3ruh : Scrambler::None;
            break;
        }
        default:
            break;
    }
    return fp;
}

size_t payload_capacity(Framing framing, Coding coding, const FrameParams& fp) {
    const bool rs = coding == Coding::Rs || coding == Coding::RsConv;
    const size_t head = fp.preamble + fp.sync_bits / 8;
    size_t room = max_buffer_bits / 8 - head;  // preamble <= 128
    size_t fixed = crc_length(fp.crc);
    switch (framing) {
        case Framing::Raw:
            break;
        case Framing::Ax25:
            return 256;  // the info field; the FCS is outside it
        case Framing::CcsdsTm:
            room = rs ? 223 : room;
            fixed += 6;
            break;
        default:
            return 0;
    }
    return room > fixed ? room - fixed : 0;
}

uint32_t protected_bits(Framing framing, const FrameParams& fp) {
    if (framing == Framing::Ax25) return fp.preamble * 8;  // the flags are the sync
    return fp.preamble * 8 + fp.sync_bits;
}

static void encode_callsign(const char* call, uint8_t ssid, uint8_t* out7, bool last) {
    bool ended = false;
    for (uint8_t i = 0; i < 6; i++) {
        char c = ' ';
        if (!ended) {
            if (call[i] == 0)
                ended = true;
            else
                c = call[i];
        }
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out7[i] = (uint8_t)((uint8_t)c << 1);
    }
    // 011SSSSx - the two reserved bits are sent as 1, x marks the last address
    out7[6] = (uint8_t)(0x60 | ((ssid & 0x0F) << 1) | (last ? 0x01 : 0x00));
}

// G3RUH over bytes, for framings other than AX.25
static void g3ruh_scramble(uint8_t* data, size_t len) {
    BitSink sink{data, len * 8, 0, 0, 0, false, true, false};
    for (size_t i = 0; i < len; i++) sink.put_bits(data[i], 8);
}

// Header, payload, counter and CRC into w; returns the frame length.
static size_t frame_body(Framing framing, bool rs, const FrameParams& fp, const uint8_t* payload, size_t len, uint8_t* w) {
    const uint8_t count = fp.counter;
    const size_t crc = crc_length(fp.crc);
    size_t n = 0;
    if (framing == Framing::CcsdsTm) {
        // CCSDS 132.0-B primary header: version 0, SCID, VCID, no OCF, frame
        // counts, then no secondary header, synch flag 0, packet order 0,
        // segment length id 11 and first header pointer 7FF: no packet starts
        // in this frame, the payload is not cut into CCSDS packets.
        w[0] = (uint8_t)((fp.scid >> 4) & 0x3F);
        w[1] = (uint8_t)(((fp.scid & 0x0F) << 4) | ((fp.vcid & 0x07) << 1));
        w[2] = count;
        w[3] = count;
        w[4] = 0x1F;
        w[5] = 0xFF;
        n = 6;
    } else if (framing == Framing::Ax25) {
        encode_callsign(fp.dst, fp.dst_ssid, w, false);
        encode_callsign(fp.src, fp.src_ssid, w + 7, true);  // last address field
        w[14] = 0x03;                                       // control: UI
        w[15] = 0xF0;                                       // PID: no layer 3
        n = 16;
    }
    for (size_t i = 0; i < len; i++) w[n++] = payload[i];
    if (framing == Framing::CcsdsTm && rs)
        while (n < 223 - crc) w[n++] = 0x55;

    // CRC-16 CCITT goes out MSB first as in CCSDS; X.25 and CRC-32 LSB
    // first as in AX.25 and Ethernet.
    uint32_t v = 0;
    if (fp.crc == Crc::Ccitt) v = crc16_ccitt(w, n);
    if (fp.crc == Crc::X25) v = crc_x25(w, n);
    if (fp.crc == Crc::Crc32) v = crc32(w, n);
    if (fp.wrong_crc) v = ~v;
    for (size_t b = 0; b < crc; b++) w[n++] = (uint8_t)(fp.crc == Crc::Ccitt ? v >> (8 * (crc - 1 - b)) : v >> (8 * b));
    return n;
}

size_t build_frames(
    Framing framing,
    Coding coding,
    const FrameParams& fp,
    const uint8_t* payload,
    size_t len,
    uint8_t* work,
    uint8_t* out,
    size_t out_cap) {
    const bool rs = coding == Coding::Rs || coding == Coding::RsConv;
    const bool ax25 = framing == Framing::Ax25;
    // CCSDS frames may carry an empty data field, Raw may not
    if ((len == 0 && framing == Framing::Raw) || len > payload_capacity(framing, coding, fp))
        return 0;

    BitSink sink{out, out_cap * 8, 0, 0, 0, ax25, ax25 && fp.scrambler == Scrambler::G3ruh, false};
    sink.put_fill(fp.pattern, fp.preamble, ax25);

    size_t n = frame_body(framing, rs, fp, payload, len, work);
    // the standard order is MSB first, LSB first for AX.25
    if (fp.lsb_first != ax25)
        for (size_t i = 0; i < n; i++) work[i] = reverse_bits(work[i]);
    if (rs && framing == Framing::CcsdsTm) {
        rs_encode(work, n, true);  // CCSDS uses the dual basis
        n += 32;
    }
    if (!ax25) {
        if (fp.scrambler == Scrambler::Ccsds) ccsds_randomize(work, n);
        if (fp.scrambler == Scrambler::G3ruh) g3ruh_scramble(work, n);
        sink.put_bits(fp.sync, fp.sync_bits);
    }

    if (ax25) {
        uint8_t ones = 0;
        for (size_t i = 0; i < n * 8; i++) {
            const uint8_t bit = (work[i >> 3] >> (i & 7)) & 1;  // LSB first
            sink.put(bit);
            ones = bit ? (uint8_t)(ones + 1) : 0;
            if (ones == 5) {
                sink.put(0);  // stuffed bit
                ones = 0;
            }
        }
    } else {
        sink.put_bytes(work, n, false);
    }
    if (ax25) {
        sink.put_fill(0x7E, 2, true);
        if (fp.scrambler == Scrambler::Ccsds) ccsds_randomize(out, (sink.n + 7) / 8);
    }
    return sink.overflow ? 0 : sink.n;
}

// Data frame profiles. Order is the screen order and is saved, append only.
const FrameProfile profiles[profile_count] = {
    {"Standard", 0, 0, profile_saved},
    {"Light noise", 3, 0, 0},
    {"Few bit flips", 1, 4, 0},
    {"Burst errors", 2, 24, 0},
    {"FEC edge", 4, 0, 0},
    {"Polarity flip", 0, 0, profile_invert | profile_saved},
    {"Weak sync", 3, 0, profile_weak_sync},
    {"Bad CRC", 0, 0, profile_wrong_crc},
    {"Heavy noise", 5, 0, 0},
    {"Wrong sync", 0, 0, profile_wrong_sync},
    {"LEO Doppler", 0, 0, profile_doppler | profile_saved},
};

bool has_fec(Framing framing, Coding coding) {
    if (framing == Framing::CcsdsTm) return coding != Coding::Crc && coding != Coding::None;
    return coding == Coding::Conv || coding == Coding::RsConv;
}

Outcome expectation(bool fec, bool broken, uint8_t errors, uint8_t error_bits, bool nonstandard) {
    if (broken) return Outcome::Reject;
    if (errors && !fec) return Outcome::RejectNoFec;
    if (errors == 5) return Outcome::Reject;
    if (errors == 2 || errors == 4 || (errors == 1 && error_bits > 8) || nonstandard) return Outcome::Edge;
    return Outcome::Decode;
}

// Morse
// Codes are a leading 1 followed by the elements (0 dit, 1 dah), so the
// length comes for free: E = 0b10, A = 0b101, zero = 0b111111.
static uint8_t morse_code(char c) {
    static const uint8_t letters[26] = {
        5, 24, 26, 12, 2, 18, 14, 16, 4, 23, 13, 20, 7,
        6, 15, 22, 29, 10, 8, 3, 9, 17, 11, 25, 27, 28};
    static const uint8_t digits[10] = {63, 47, 39, 35, 33, 32, 48, 56, 60, 62};

    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    switch (c) {
        case '/':
            return 50;
        case '-':
            return 97;
        case '.':
            return 85;
        case ',':
            return 115;
        case '?':
            return 76;
        case '=':
            return 49;
        default:
            return 0;
    }
}

size_t morse_encode(const char* text, size_t text_len, uint8_t* out, size_t out_cap_bytes) {
    BitSink sink{out, out_cap_bytes * 8, 0, 0, 0, false, false, false};
    uint8_t gap = 0;  // units of silence owed before the next letter

    for (size_t i = 0; i < text_len; i++) {
        const uint8_t code = morse_code(text[i]);
        if (code == 0) {
            if (sink.n) gap = 7;
            continue;
        }
        for (; gap; gap--) sink.put(0);

        int8_t top = 7;
        while (!(code & (1u << top))) top--;
        for (int8_t b = (int8_t)(top - 1); b >= 0; b--) {
            const uint8_t units = (code & (1u << b)) ? 3 : 1;
            for (uint8_t u = 0; u < units; u++) sink.put(1);
            if (b) sink.put(0);
        }
        gap = 3;
    }

    // always end key-up; keep the word gap if the text ended with a space
    if (sink.n)
        for (uint8_t u = (gap == 7) ? 7 : 1; u; u--) sink.put(0);
    return sink.overflow ? 0 : sink.n;
}

}  // namespace ui::external_app::satellite_tx::satcore
