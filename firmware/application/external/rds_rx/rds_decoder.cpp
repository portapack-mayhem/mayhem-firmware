/*
 * Copyright (C) 2026 HTotoo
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
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 */

#include "rds_decoder.hpp"
#include <cstring>

namespace ui::external_app::rds_rx {

RdsDecoder::RdsDecoder() {
    reset();
}

void RdsDecoder::reset() {
    state_ = RdsState{};
    std::memset(state_.ps, ' ', 8);
    state_.ps[8] = '\0';
    std::memset(state_.ptyn, ' ', 8);
    state_.ptyn[8] = '\0';
    std::memset(state_.rt_raw, ' ', 64);
    state_.rt_raw[64] = '\0';
    std::memset(state_.ert_raw, ' ', 64);
    state_.ert_raw[64] = '\0';
    std::memset(state_.tmc_spn, ' ', 8);
    state_.tmc_spn[8] = '\0';
}

void RdsDecoder::clear_station_data() {
    // Preserve raw monitor history & sequence when PI switches
    const uint32_t saved_seq = state_.raw_seq;
    RdsRawGroup saved_ring[RdsState::kRawRingSize];
    std::memcpy(saved_ring, state_.raw_ring, sizeof(saved_ring));
    const uint8_t saved_head = state_.raw_head;
    const uint8_t saved_count = state_.raw_count;

    reset();

    state_.raw_seq = saved_seq;
    std::memcpy(state_.raw_ring, saved_ring, sizeof(saved_ring));
    state_.raw_head = saved_head;
    state_.raw_count = saved_count;
}

// IEC 62106 Annex E Table E.1 (EBU Latin G0) 0x80..0xFF -> printable ASCII.
// Exact match to TS 101 756 / IEC 62106 G0, folded cleanly for 5x8 & 8x16 fonts.
char RdsDecoder::rds_g0_to_ascii(uint8_t b) {
    if (b >= 0x20 && b <= 0x7E) {
        return static_cast<char>(b);
    }
    if (b < 0x80) {
        return ' ';
    }
    static constexpr char kG0Ascii[128] = {
        // 0x80..0x8F: á à é è í ì ó ò ú ù Ñ Ç Ş ß ¡ Ÿ
        'a', 'a', 'e', 'e', 'i', 'i', 'o', 'o', 'u', 'u', 'N', 'C', 'S', 's', '!', 'Y',
        // 0x90..0x9F: â ä ê ë î ï ô ö û ü ñ ç ş ğ ı ÿ
        'a', 'a', 'e', 'e', 'i', 'i', 'o', 'o', 'u', 'u', 'n', 'c', 's', 'g', 'i', 'y',
        // 0xA0..0xAF: Ķ Ņ © Ģ Ğ ě ň ő Ő € £ $ Ā Ē Ī Ū
        'K', 'N', 'c', 'G', 'G', 'e', 'n', 'o', 'O', 'E', 'L', '$', 'A', 'E', 'I', 'U',
        // 0xB0..0xBF: ķ ņ ļ ģ ļ İ ń ű Ű ¿ ľ ° ā ē ī ū
        'k', 'n', 'l', 'g', 'l', 'I', 'n', 'u', 'U', '?', 'l', 'o', 'a', 'e', 'i', 'u',
        // 0xC0..0xCF: Á À É È Í Ì Ó Ò Ú Ù Ř Č Š Ž Ð Ŀ
        'A', 'A', 'E', 'E', 'I', 'I', 'O', 'O', 'U', 'U', 'R', 'C', 'S', 'Z', 'D', 'L',
        // 0xD0..0xDF: Â Ä Ê Ë Î Ï Ô Ö Û Ü ř č š ž đ ŀ
        'A', 'A', 'E', 'E', 'I', 'I', 'O', 'O', 'U', 'U', 'r', 'c', 's', 'z', 'd', 'l',
        // 0xE0..0xEF: Ã Å Æ Œ ŷ Ý Õ Ø Þ Ŋ Ŕ Ć Ś Ź Ŧ ð
        'A', 'A', 'A', 'O', 'y', 'Y', 'O', 'O', 'P', 'N', 'R', 'C', 'S', 'Z', 'T', 'd',
        // 0xF0..0xFF: ã å æ œ ŵ ý õ ø þ ŋ ŕ ć ś ź ť ħ
        'a', 'a', 'a', 'o', 'w', 'y', 'o', 'o', 'p', 'n', 'r', 'c', 's', 'z', 't', 'h'};
    return kG0Ascii[b - 0x80];
}

const char* RdsDecoder::pty_name(uint8_t pty, bool rbds) {
    static constexpr const char* kRdsPty[32] = {
        "None", "News", "Affairs", "Info", "Sport", "Educate", "Drama", "Culture",
        "Science", "Varied", "Pop", "Rock", "Easy", "Light", "Classics", "Other M",
        "Weather", "Finance", "Children", "Social", "Religion", "Phone In", "Travel", "Leisure",
        "Jazz", "Country", "Nation M", "Oldies", "Folk M", "Document", "Test", "Alarm"};
    static constexpr const char* kRbdsPty[32] = {
        "None", "News", "Info", "Sports", "Talk", "Rock", "Cls Rock", "Adlt Hit",
        "Soft Rck", "Top 40", "Country", "Oldies", "Soft", "Nostalga", "Jazz", "Classic",
        "R&B", "Soft R&B", "Language", "Rel Mus", "Rel Talk", "Personlt", "Public", "College",
        "Spanish", "Sp Music", "Hip Hop", "Unassgn", "Unassgn", "Weather", "Test", "Alert"};
    if (pty >= 32) return "?";
    return rbds ? kRbdsPty[pty] : kRdsPty[pty];
}

const char* RdsDecoder::area_coverage_name(uint16_t pi) {
    static constexpr const char* kArea[16] = {
        "Loc", "Intl", "Natl", "Supra",
        "Reg1", "Reg2", "Reg3", "Reg4",
        "Reg5", "Reg6", "Reg7", "Reg8",
        "Reg9", "Reg10", "Reg11", "Reg12"};
    return kArea[(pi >> 8) & 0x0F];
}

const char* RdsDecoder::country_code(uint16_t pi, uint8_t ecc) {
    const uint8_t ci = (pi >> 12) & 0x0F;
    if (ci == 0) return nullptr;

    // ITU Region 1 (Europe/Africa/Middle East): ECC E0..E4, CI 1..F
    if (ecc >= 0xE0 && ecc <= 0xE4) {
        static constexpr char kEu[5][15][3] = {
            // E0: 1..F
            {"DE", "DZ", "AD", "IL", "IT", "BE", "RU", "PS", "AL", "AT", "HU", "MT", "DE", "", "EG"},
            // E1: 1..F
            {"GR", "CY", "SM", "CH", "JO", "FI", "LU", "BG", "DK", "GI", "IQ", "GB", "LY", "RO", "FR"},
            // E2: 1..F
            {"MA", "CZ", "PL", "VA", "SK", "SY", "TN", "", "LI", "IS", "MC", "LT", "RS", "ES", "NO"},
            // E3: 1..F
            {"ME", "IE", "TR", "MK", "TJ", "", "", "NL", "LV", "LB", "AZ", "HR", "KZ", "SE", "BY"},
            // E4: 1..F
            {"MD", "EE", "KG", "", "", "UA", "XK", "PT", "SI", "AM", "UZ", "GE", "", "TM", "BA"},
        };
        const char* code = kEu[ecc - 0xE0][ci - 1];
        return code[0] ? code : nullptr;
    }

    // Americas & Pacific common codes
    if (ecc == 0xA0) return "US";
    if (ecc == 0xA1 && (ci == 0xB || ci == 0xC || ci == 0xD || ci == 0xE)) return "CA";
    if (ecc == 0xA2 && (ci == 0xB || ci == 0xC || ci == 0xD || ci == 0xE || ci == 0xF)) return "BR";
    if (ecc == 0xA4 && (ci == 0xB || ci == 0xC || ci == 0xD || ci == 0xE || ci == 0xF)) return "MX";
    if (ecc == 0xF0 && ci <= 0xE) return "AU";
    if (ecc == 0xF1 && ci == 0x9) return "NZ";
    if (ecc == 0xF2 && ci == 0x9) return "JP";

    return nullptr;
}

const char* RdsDecoder::language_name(uint8_t lic) {
    struct LicMap {
        uint8_t code;
        const char* name;
    };
    static constexpr LicMap kLangs[] = {
        {0x01, "Alb"}, {0x03, "Bsq"}, {0x04, "Cat"}, {0x05, "Cze"}, {0x06, "Dan"}, {0x07, "Dut"}, {0x08, "Ger"}, {0x09, "Eng"}, {0x0A, "Esp"}, {0x0D, "Fin"}, {0x0F, "Fre"}, {0x13, "Gal"}, {0x15, "Gre"}, {0x1B, "Hun"}, {0x1D, "Ice"}, {0x1F, "Ita"}, {0x20, "Lit"}, {0x21, "Lat"}, {0x22, "Mlt"}, {0x24, "Nor"}, {0x25, "Pol"}, {0x26, "Por"}, {0x27, "Rom"}, {0x28, "Rus"}, {0x29, "Srb"}, {0x2A, "Svk"}, {0x2B, "Slv"}, {0x2C, "Spa"}, {0x2D, "Swe"}, {0x2E, "Tur"}, {0x2F, "Ukr"}, {0x30, "Hrv"}, {0x32, "Bul"}, {0x33, "Bel"}, {0x34, "Est"}, {0x35, "Mac"}, {0x70, "Ara"}, {0x75, "Jpn"}, {0x76, "Kor"}, {0x7E, "Zho"}};
    for (const auto& e : kLangs) {
        if (e.code == lic) return e.name;
    }
    return nullptr;
}

const char* RdsDecoder::rtplus_type_name(uint8_t type) {
    static constexpr const char* kNames[64] = {
        "", "Title", "Album", "Track", "Artist", "Compos", "Movemt", "Condct",
        "Comp", "Band", "Comm", "Genre", "News", "L.News", "Stock", "Sport",
        "Lottry", "Horosc", "D.Div", "Health", "Event", "Scene", "Cinema", "TV",
        "DateTm", "Weathr", "Traffc", "Alarm", "Advert", "URL", "Other", "Station",
        "ProgNow", "ProgNxt", "Part", "Host", "Editor", "Freq", "Homepg", "Subch",
        "Hotline", "Studio", "Phone", "SMS", "SMSOut", "Email", "EmStd", "EmOth",
        "MMS", "Chat", "ChatCn", "VoteQ", "VoteCn", "Tag53", "Tag54", "Tag55",
        "Priv1", "Priv2", "Priv3", "Place", "Appt", "Ident", "Purch", "GetDat"};
    if (type >= 64) return "";
    return kNames[type];
}

const char* RdsDecoder::oda_name(uint16_t aid) {
    struct OdaMap {
        uint16_t aid;
        const char* name;
    };
    static constexpr OdaMap kOdas[] = {
        {0x0093, "DAB"},
        {0x0D45, "TMC"},
        {0x0F87, "Logo"},
        {0x4400, "RDS-L"},
        {0x4AA1, "RASANT"},
        {0x4BD7, "RT+"},
        {0x4BD8, "RT+eRT"},
        {0x6552, "eRT"},
        {0xC3A1, "PNI"},
        {0xCD19, "TMC"},
        {0xCD46, "TMC"},
        {0xCD47, "TMC"},
        {0xE123, "APS"},
        {0xE1C1, "ActCnt"}};
    for (const auto& e : kOdas) {
        if (e.aid == aid) return e.name;
    }
    return nullptr;
}

bool RdsDecoder::rbds_callsign(uint16_t pi, char out[5]) {
    uint16_t v = 0;
    char first = 0;
    if (pi >= 0x1000 && pi <= 0x54A7) {
        first = 'K';
        v = pi - 0x1000;
    } else if (pi >= 0x54A8 && pi <= 0x994F) {
        first = 'W';
        v = pi - 0x54A8;
    } else {
        return false;
    }
    out[0] = first;
    out[1] = static_cast<char>('A' + (v / 676));
    out[2] = static_cast<char>('A' + ((v / 26) % 26));
    out[3] = static_cast<char>('A' + (v % 26));
    out[4] = '\0';
    return true;
}

void RdsDecoder::mjd_to_ymd(uint32_t mjd, uint16_t& year, uint8_t& month, uint8_t& day) {
    // Exact Richards integer algorithm (MJD -> Gregorian calendar)
    const int32_t jd = static_cast<int32_t>(mjd) + 2400001;
    const int32_t f = jd + 1401 + (((4 * jd + 274277) / 146097) * 3) / 4 - 38;
    const int32_t e = 4 * f + 3;
    const int32_t g = (e % 1461) / 4;
    const int32_t h = 5 * g + 2;
    day = static_cast<uint8_t>((h % 153) / 5 + 1);
    month = static_cast<uint8_t>(((h / 153 + 2) % 12) + 1);
    year = static_cast<uint16_t>((e / 1461) - 4716 + (12 + 2 - month) / 12);
}

uint8_t RdsDecoder::quality_percent() const {
    if (state_.recent_quality_count == 0) return 0;
    uint8_t ones = 0;
    uint16_t mask = state_.recent_quality_window;
    for (uint8_t i = 0; i < state_.recent_quality_count; i++) {
        ones += (mask & 1U);
        mask >>= 1;
    }
    return static_cast<uint8_t>((static_cast<uint16_t>(ones) * 100U) / state_.recent_quality_count);
}

bool RdsDecoder::feed(uint16_t block_a, uint16_t block_b, uint16_t block_c, uint16_t block_d, uint8_t valid_blocks, bool is_c_prime) {
    if (valid_blocks < 2) return false;

    // Record in raw monitor ring buffer
    state_.raw_ring[state_.raw_head] = {block_a, block_b, block_c, block_d, valid_blocks, is_c_prime};
    state_.raw_head = (state_.raw_head + 1) % RdsState::kRawRingSize;
    if (state_.raw_count < RdsState::kRawRingSize) state_.raw_count++;
    state_.raw_seq++;

    // Update quality metrics
    state_.total_groups++;
    const bool is_full = (valid_blocks == 4);
    if (is_full) state_.valid4_groups++;
    state_.recent_quality_window = static_cast<uint16_t>((state_.recent_quality_window << 1) | (is_full ? 1U : 0U));
    if (state_.recent_quality_count < 16) state_.recent_quality_count++;

    // PI change protection: require 3 consecutive identical new PIs before resetting station
    bool changed = false;
    if (!state_.has_pi) {
        if (is_full || (state_.pending_pi == block_a && state_.pending_pi_count >= 1)) {
            state_.pi = block_a;
            state_.has_pi = true;
            state_.pending_pi = 0;
            state_.pending_pi_count = 0;
            changed = true;
        } else {
            state_.pending_pi = block_a;
            state_.pending_pi_count = 1;
            return false;
        }
    } else if (block_a != state_.pi) {
        if (block_a == state_.pending_pi) {
            state_.pending_pi_count++;
            if (state_.pending_pi_count >= 3) {
                clear_station_data();
                state_.pi = block_a;
                state_.has_pi = true;
                changed = true;
            } else {
                // Ignore unconfirmed different PI (likely single-block CRC false positive)
                return false;
            }
        } else {
            state_.pending_pi = block_a;
            state_.pending_pi_count = 1;
            return false;
        }
    } else {
        state_.pending_pi = 0;
        state_.pending_pi_count = 0;
    }

    // Block B common fields
    const uint8_t group_type = (block_b >> 12) & 0x0F;
    const uint8_t group_version = (block_b >> 11) & 0x01;  // 0 = A, 1 = B
    const bool tp = ((block_b >> 10) & 0x01) != 0;
    const uint8_t pty = (block_b >> 5) & 0x1F;

    // Sanity check: version B groups MUST carry PI in block C with C' offset
    if (group_version == 1 && valid_blocks >= 3 && !is_c_prime) {
        return changed;
    }

    const uint32_t gbit = 1UL << ((group_type << 1) | group_version);
    if ((state_.groups_seen_mask & gbit) == 0) {
        state_.groups_seen_mask |= gbit;
        changed = true;
    }

    if (!state_.has_meta || state_.tp != tp || state_.pty != pty) {
        state_.has_meta = true;
        state_.tp = tp;
        state_.pty = pty;
        changed = true;
    }

    const uint8_t group_code = static_cast<uint8_t>((group_type << 1) | group_version);

    switch (group_type) {
        case 0:
            changed |= process_group_0(block_b, block_c, block_d, valid_blocks, is_c_prime);
            break;
        case 1:
            changed |= process_group_1(block_b, block_c, block_d, valid_blocks, is_c_prime);
            break;
        case 2:
            changed |= process_group_2(block_b, block_c, block_d, valid_blocks, is_c_prime);
            break;
        case 3:
            if (group_version == 0 && valid_blocks == 4 && !is_c_prime) {
                changed |= process_group_3a(block_b, block_c, block_d);
            }
            break;
        case 4:
            if (group_version == 0 && valid_blocks == 4 && !is_c_prime) {
                changed |= process_group_4a(block_b, block_c, block_d);
            }
            break;
        case 10:
            if (group_version == 0 && valid_blocks == 4 && !is_c_prime) {
                changed |= process_group_10a(block_b, block_c, block_d);
            }
            break;
        case 14:
            if (valid_blocks == 4) {
                changed |= process_group_14(block_b, block_c, block_d, is_c_prime);
            }
            break;
        case 15:
            if (group_version == 1) {
                changed |= process_group_15b(block_b);
            }
            break;
        default:
            break;
    }

    // Dynamic ODA group dispatch (only on full 4-block A groups)
    if (valid_blocks == 4 && group_version == 0 && !is_c_prime) {
        if (state_.rtplus_group != 0 && group_code == state_.rtplus_group) {
            changed |= process_rtplus(block_b, block_c, block_d);
        } else if (state_.ert_group != 0 && group_code == state_.ert_group) {
            changed |= process_ert(block_b, block_c, block_d);
        } else if ((state_.tmc_group != 0 && group_code == state_.tmc_group) ||
                   (group_type == 8 && state_.tmc_group == 0 &&
                    state_.rtplus_group != group_code && state_.ert_group != group_code)) {
            // Check that no unrelated ODA claimed 8A
            bool other_oda_on_8a = false;
            for (uint8_t i = 0; i < state_.oda_count; i++) {
                if (state_.odas[i].app_group == group_code &&
                    state_.odas[i].aid != 0xCD46 && state_.odas[i].aid != 0xCD47 &&
                    state_.odas[i].aid != 0x0D45 && state_.odas[i].aid != 0xCD19) {
                    other_oda_on_8a = true;
                    break;
                }
            }
            if (!other_oda_on_8a) {
                changed |= process_tmc(block_b, block_c, block_d);
            }
        }
    }

    return changed;
}

bool RdsDecoder::process_group_0(uint16_t b, uint16_t c, uint16_t d, uint8_t valid_blocks, bool is_c_prime) {
    bool changed = false;
    const bool version_b = ((b >> 11) & 0x01) != 0;
    const bool ta = ((b >> 4) & 0x01) != 0;
    const bool ms = ((b >> 3) & 0x01) != 0;
    const uint8_t di_bit = (b >> 2) & 0x01;
    const uint8_t seg = b & 0x03;
    const uint8_t di_pos = 3 - seg;

    if (!state_.has_flags || state_.ta != ta || state_.ms != ms) {
        state_.has_flags = true;
        state_.ta = ta;
        state_.ms = ms;
        changed = true;
    }

    const uint8_t old_di = state_.di;
    const uint8_t old_di_mask = state_.di_mask;
    if (di_bit)
        state_.di |= static_cast<uint8_t>(1U << di_pos);
    else
        state_.di &= static_cast<uint8_t>(~(1U << di_pos));
    state_.di_mask |= static_cast<uint8_t>(1U << di_pos);
    if (state_.di != old_di || state_.di_mask != old_di_mask) {
        changed = true;
    }

    // AF in Group 0A Block C (works even on 3-block partial packets!)
    if (!version_b && valid_blocks >= 3 && !is_c_prime) {
        const uint8_t af1 = (c >> 8) & 0xFF;
        const uint8_t af2 = c & 0xFF;
        changed |= add_af_code(af1);
        changed |= add_af_code(af2);
    }

    // PS in Block D
    if (valid_blocks == 4) {
        const char c1 = rds_g0_to_ascii((d >> 8) & 0xFF);
        const char c2 = rds_g0_to_ascii(d & 0xFF);
        const uint8_t idx = seg * 2;
        if (state_.ps[idx] != c1 || state_.ps[idx + 1] != c2 ||
            (state_.ps_seg_mask & (1U << seg)) == 0) {
            state_.ps[idx] = c1;
            state_.ps[idx + 1] = c2;
            state_.ps_seg_mask |= static_cast<uint8_t>(1U << seg);
            changed = true;
        }
    }

    return changed;
}

bool RdsDecoder::add_fm_freq(uint16_t* list, uint8_t& count, size_t max_count, uint16_t mhz10) {
    // Keep sorted ascending without duplicates
    size_t pos = 0;
    while (pos < count && list[pos] < mhz10) pos++;
    if (pos < count && list[pos] == mhz10) return false;
    if (count >= max_count) return false;
    for (size_t i = count; i > pos; i--) {
        list[i] = list[i - 1];
    }
    list[pos] = mhz10;
    count++;
    return true;
}

bool RdsDecoder::add_am_freq(uint16_t khz) {
    return add_fm_freq(state_.af_am_khz, state_.af_am_count, RdsState::kMaxAmAf, khz);
}

bool RdsDecoder::add_af_code(uint8_t code) {
    if (state_.af_next_lf_mf) {
        state_.af_next_lf_mf = false;
        if (code >= 1 && code <= 15) {
            return add_am_freq(static_cast<uint16_t>(153 + (code - 1) * 9));
        } else if (code >= 16 && code <= 135) {
            return add_am_freq(static_cast<uint16_t>(531 + (code - 16) * 9));
        }
        return false;
    }
    if (code == 250) {
        state_.af_next_lf_mf = true;
        return false;
    }
    if (code >= 1 && code <= 204) {
        return add_fm_freq(state_.af_mhz10, state_.af_count, RdsState::kMaxAf, static_cast<uint16_t>(875 + code));
    }
    // 205 = filler, 224..249 = count header, others reserved
    return false;
}

bool RdsDecoder::process_group_1(uint16_t b, uint16_t c, uint16_t d, uint8_t valid_blocks, bool is_c_prime) {
    bool changed = false;
    const bool version_b = ((b >> 11) & 0x01) != 0;

    // 1A Block C: Slow Labeling Codes
    if (!version_b && valid_blocks >= 3 && !is_c_prime) {
        const bool la = ((c >> 15) & 0x01) != 0;
        const uint8_t variant = (c >> 12) & 0x07;
        if (!state_.has_slc || state_.slc_la != la) {
            state_.has_slc = true;
            state_.slc_la = la;
            changed = true;
        }
        switch (variant) {
            case 0: {
                const uint8_t ecc = c & 0xFF;
                if (ecc != 0 && (!state_.has_ecc || state_.ecc != ecc)) {
                    state_.has_ecc = true;
                    state_.ecc = ecc;
                    changed = true;
                }
                break;
            }
            case 1: {
                const uint16_t tmc_id = c & 0x0FFF;
                if (!state_.has_tmc_id || state_.tmc_id != tmc_id) {
                    state_.has_tmc_id = true;
                    state_.tmc_id = tmc_id;
                    changed = true;
                }
                break;
            }
            case 3: {
                const uint8_t lic = c & 0xFF;
                if (lic != 0 && (!state_.has_lic || state_.lic != lic)) {
                    state_.has_lic = true;
                    state_.lic = lic;
                    changed = true;
                }
                break;
            }
            case 7: {
                const uint16_t ews_id = c & 0x0FFF;
                if (!state_.has_ews_id || state_.ews_id != ews_id) {
                    state_.has_ews_id = true;
                    state_.ews_id = ews_id;
                    changed = true;
                }
                break;
            }
            default:
                break;
        }
    }

    // 1A/1B Block D: Program Item Number (PIN)
    if (valid_blocks == 4) {
        const uint8_t day = (d >> 11) & 0x1F;
        const uint8_t hour = (d >> 6) & 0x1F;
        const uint8_t min = d & 0x3F;
        if (day >= 1 && day <= 31 && hour <= 23 && min <= 59) {
            if (!state_.has_pin || state_.pin_day != day ||
                state_.pin_hour != hour || state_.pin_minute != min) {
                state_.has_pin = true;
                state_.pin_day = day;
                state_.pin_hour = hour;
                state_.pin_minute = min;
                changed = true;
            }
        }
    }

    return changed;
}

bool RdsDecoder::put_rt_char(uint8_t pos, uint8_t raw_byte) {
    if (pos >= 64) return false;
    const uint64_t bit = 1ULL << pos;
    if (raw_byte == 0x0D) {
        const bool was_cr = (state_.rt_cr_mask & bit) != 0;
        state_.rt_cr_mask |= bit;
        state_.rt_char_mask |= bit;
        state_.rt_raw[pos] = '\0';
        return !was_cr;
    }
    const char ch = (raw_byte == 0x0A) ? ' ' : rds_g0_to_ascii(raw_byte);
    const bool diff = (state_.rt_raw[pos] != ch) ||
                      ((state_.rt_char_mask & bit) == 0) ||
                      ((state_.rt_cr_mask & bit) != 0);
    state_.rt_raw[pos] = ch;
    state_.rt_cr_mask &= ~bit;
    state_.rt_char_mask |= bit;
    return diff;
}

void RdsDecoder::rebuild_rt_clean() {
    uint8_t end = state_.rt_max_len;
    for (uint8_t i = 0; i < state_.rt_max_len; i++) {
        if (state_.rt_cr_mask & (1ULL << i)) {
            end = i;
            break;
        }
    }
    // Trim trailing spaces / unreceived slots
    while (end > 0) {
        const uint8_t idx = end - 1;
        if ((state_.rt_char_mask & (1ULL << idx)) == 0 || state_.rt_raw[idx] == ' ' || state_.rt_raw[idx] == '\0') {
            end--;
        } else {
            break;
        }
    }
    for (uint8_t i = 0; i < end; i++) {
        if (state_.rt_char_mask & (1ULL << i)) {
            state_.rt_clean[i] = state_.rt_raw[i] ? state_.rt_raw[i] : ' ';
        } else {
            state_.rt_clean[i] = ' ';
        }
    }
    state_.rt_clean[end] = '\0';
}

bool RdsDecoder::process_group_2(uint16_t b, uint16_t c, uint16_t d, uint8_t valid_blocks, bool is_c_prime) {
    const bool version_b = ((b >> 11) & 0x01) != 0;
    const int8_t ab = (b >> 4) & 0x01;
    const uint8_t seg = b & 0x0F;

    bool raw_changed = false;
    if (state_.rt_ab != -1 && state_.rt_ab != ab) {
        std::memset(state_.rt_raw, ' ', 64);
        state_.rt_raw[64] = '\0';
        state_.rt_char_mask = 0;
        state_.rt_cr_mask = 0;
        raw_changed = true;
    }
    state_.rt_ab = ab;
    state_.rt_max_len = version_b ? 32 : 64;

    if (!version_b) {
        // Group 2A: 4 chars per segment (C + D)
        if (valid_blocks >= 3 && !is_c_prime) {
            raw_changed |= put_rt_char(seg * 4 + 0, (c >> 8) & 0xFF);
            raw_changed |= put_rt_char(seg * 4 + 1, c & 0xFF);
        }
        if (valid_blocks == 4) {
            raw_changed |= put_rt_char(seg * 4 + 2, (d >> 8) & 0xFF);
            raw_changed |= put_rt_char(seg * 4 + 3, d & 0xFF);
        }
    } else {
        // Group 2B: 2 chars per segment (D only)
        if (valid_blocks == 4) {
            raw_changed |= put_rt_char(seg * 2 + 0, (d >> 8) & 0xFF);
            raw_changed |= put_rt_char(seg * 2 + 1, d & 0xFF);
        }
    }

    if (!raw_changed) return false;

    char prev_clean[65];
    std::strcpy(prev_clean, state_.rt_clean);
    rebuild_rt_clean();

    bool changed = (std::strcmp(prev_clean, state_.rt_clean) != 0);
    changed |= refresh_rtplus_texts();
    return changed;
}

bool RdsDecoder::process_group_3a(uint16_t b, uint16_t c, uint16_t d) {
    const uint8_t app_group = b & 0x1F;
    const uint16_t aid = d;
    if (aid == 0x0000) return false;

    bool changed = false;

    // Insert or update in sorted oda list (sorted by app_group, then aid)
    size_t pos = 0;
    bool found = false;
    while (pos < state_.oda_count) {
        if (state_.odas[pos].app_group == app_group && state_.odas[pos].aid == aid) {
            found = true;
            if (state_.odas[pos].msg != c) {
                state_.odas[pos].msg = c;
                changed = true;
            }
            break;
        }
        if (state_.odas[pos].app_group > app_group ||
            (state_.odas[pos].app_group == app_group && state_.odas[pos].aid > aid)) {
            break;
        }
        pos++;
    }
    if (!found && state_.oda_count < RdsState::kMaxOdas) {
        for (size_t i = state_.oda_count; i > pos; i--) {
            state_.odas[i] = state_.odas[i - 1];
        }
        state_.odas[pos] = {app_group, aid, c};
        state_.oda_count++;
        changed = true;
    }

    // Bind well-known ODAs
    if (aid == 0x4BD7 && app_group != 0) {
        const bool for_ert = ((c >> 12) & 0x01) != 0;
        if (state_.rtplus_group != app_group || state_.rtplus_for_ert != for_ert) {
            state_.rtplus_group = app_group;
            state_.rtplus_for_ert = for_ert;
            changed = true;
        }
    } else if (aid == 0x6552 && app_group != 0) {
        const bool utf8 = (c & 0x01) != 0;
        if (state_.ert_group != app_group || state_.ert_utf8 != utf8) {
            state_.ert_group = app_group;
            state_.ert_utf8 = utf8;
            changed = true;
        }
    } else if ((aid == 0xCD46 || aid == 0xCD47 || aid == 0x0D45 || aid == 0xCD19) && app_group != 0) {
        if (state_.tmc_group != app_group) {
            state_.tmc_group = app_group;
            changed = true;
        }
        const uint8_t var = (c >> 14) & 0x03;
        if (var == 0) {
            const uint8_t ltn = (c >> 6) & 0x3F;
            if (!state_.tmc_has_info || state_.tmc_ltn != ltn) {
                state_.tmc_has_info = true;
                state_.tmc_ltn = ltn;
                changed = true;
            }
        } else if (var == 1) {
            const uint8_t sid = (c >> 6) & 0x3F;
            if (state_.tmc_sid != sid) {
                state_.tmc_sid = sid;
                changed = true;
            }
        }
    }

    return changed;
}

bool RdsDecoder::process_group_4a(uint16_t b, uint16_t c, uint16_t d) {
    const uint32_t mjd = (static_cast<uint32_t>(b & 0x03) << 15) | ((c >> 1) & 0x7FFF);
    const uint8_t utc_hour = static_cast<uint8_t>(((c & 0x01) << 4) | ((d >> 12) & 0x0F));
    const uint8_t utc_min = static_cast<uint8_t>((d >> 6) & 0x3F);
    const bool neg = ((d >> 5) & 0x01) != 0;
    const uint8_t off_half = static_cast<uint8_t>(d & 0x1F);

    if (mjd < 45000 || mjd > 99999 || utc_hour > 23 || utc_min > 59 || off_half > 24) {
        return false;
    }

    const int8_t signed_half = neg ? static_cast<int8_t>(-off_half) : static_cast<int8_t>(off_half);
    int32_t total_min = static_cast<int32_t>(utc_hour) * 60 + utc_min + static_cast<int32_t>(signed_half) * 30;
    uint32_t local_mjd = mjd;
    if (total_min < 0) {
        total_min += 1440;
        local_mjd--;
    } else if (total_min >= 1440) {
        total_min -= 1440;
        local_mjd++;
    }

    uint16_t year = 0;
    uint8_t month = 0, day = 0;
    mjd_to_ymd(local_mjd, year, month, day);
    const uint8_t hour = static_cast<uint8_t>(total_min / 60);
    const uint8_t minute = static_cast<uint8_t>(total_min % 60);

    if (state_.has_ct && state_.ct_year == year && state_.ct_month == month &&
        state_.ct_day == day && state_.ct_hour == hour &&
        state_.ct_minute == minute && state_.ct_offset_half_hours == signed_half) {
        return false;
    }

    state_.has_ct = true;
    state_.ct_year = year;
    state_.ct_month = month;
    state_.ct_day = day;
    state_.ct_hour = hour;
    state_.ct_minute = minute;
    state_.ct_offset_half_hours = signed_half;
    return true;
}

bool RdsDecoder::process_group_10a(uint16_t b, uint16_t c, uint16_t d) {
    const int8_t ab = (b >> 4) & 0x01;
    const uint8_t seg = b & 0x01;
    bool changed = false;

    if (state_.ptyn_ab != -1 && state_.ptyn_ab != ab) {
        std::memset(state_.ptyn, ' ', 8);
        state_.ptyn[8] = '\0';
        state_.ptyn_seg_mask = 0;
        changed = true;
    }
    state_.ptyn_ab = ab;

    const char chars[4] = {
        rds_g0_to_ascii((c >> 8) & 0xFF),
        rds_g0_to_ascii(c & 0xFF),
        rds_g0_to_ascii((d >> 8) & 0xFF),
        rds_g0_to_ascii(d & 0xFF)};
    const uint8_t base = seg * 4;
    for (uint8_t i = 0; i < 4; i++) {
        if (state_.ptyn[base + i] != chars[i]) {
            state_.ptyn[base + i] = chars[i];
            changed = true;
        }
    }
    if ((state_.ptyn_seg_mask & (1U << seg)) == 0) {
        state_.ptyn_seg_mask |= static_cast<uint8_t>(1U << seg);
        changed = true;
    }
    return changed;
}

bool RdsDecoder::update_rtplus_tag(uint8_t type, uint8_t start, uint8_t len) {
    if (type == 0 || type >= 64 || start >= 64) return false;
    if (start + len > 64) len = static_cast<uint8_t>(64 - start);
    if (len == 0) return false;

    // Insert/update sorted by tag type ID (deterministic display order!)
    size_t pos = 0;
    bool found = false;
    while (pos < state_.rtplus_tag_count) {
        if (state_.rtplus_tags[pos].type == type) {
            found = true;
            break;
        }
        if (state_.rtplus_tags[pos].type > type) {
            break;
        }
        pos++;
    }

    if (!found) {
        if (state_.rtplus_tag_count >= RdsState::kMaxRtPlusTags) return false;
        for (size_t i = state_.rtplus_tag_count; i > pos; i--) {
            state_.rtplus_tags[i] = state_.rtplus_tags[i - 1];
        }
        state_.rtplus_tags[pos] = RtPlusTag{};
        state_.rtplus_tags[pos].type = type;
        state_.rtplus_tag_count++;
    }

    auto& tag = state_.rtplus_tags[pos];
    if (tag.start != start || tag.len != len) {
        tag.start = start;
        tag.len = len;
        return true;
    }
    return false;
}

bool RdsDecoder::refresh_rtplus_texts() {
    bool changed = false;
    const size_t ert_len = state_.rtplus_for_ert ? std::strlen(state_.ert_clean) : 0;

    for (uint8_t i = 0; i < state_.rtplus_tag_count; i++) {
        auto& tag = state_.rtplus_tags[i];
        if (tag.type == 0 || tag.len == 0) continue;

        bool all_present = true;
        uint8_t actual_len = 0;
        char buf[65];

        if (state_.rtplus_for_ert) {
            if (tag.start >= ert_len) continue;
            const size_t avail = ert_len - tag.start;
            const size_t take = (tag.len < avail) ? tag.len : avail;
            if (take == 0) continue;
            std::memcpy(buf, state_.ert_clean + tag.start, take);
            actual_len = static_cast<uint8_t>(take);
        } else {
            // Verify all characters in [start .. start + len - 1] have been received
            for (uint8_t k = 0; k < tag.len; k++) {
                const uint8_t idx = tag.start + k;
                if (idx >= 64) {
                    all_present = false;
                    break;
                }
                if ((state_.rt_char_mask & (1ULL << idx)) == 0) {
                    all_present = false;
                    break;
                }
                if (state_.rt_cr_mask & (1ULL << idx)) {
                    break;
                }
                buf[actual_len++] = state_.rt_raw[idx] ? state_.rt_raw[idx] : ' ';
            }
            if (!all_present) continue;
        }

        // Trim leading & trailing spaces
        uint8_t lead = 0;
        while (lead < actual_len && buf[lead] == ' ') lead++;
        while (actual_len > lead && buf[actual_len - 1] == ' ') actual_len--;
        const uint8_t trimmed = actual_len - lead;
        if (trimmed == 0) continue;

        char final_str[65];
        std::memcpy(final_str, buf + lead, trimmed);
        final_str[trimmed] = '\0';

        if (!tag.valid || std::strcmp(tag.text, final_str) != 0) {
            std::strcpy(tag.text, final_str);
            tag.valid = true;
            changed = true;
        }
    }
    return changed;
}

bool RdsDecoder::process_rtplus(uint16_t b, uint16_t c, uint16_t d) {
    const int8_t toggle = (b >> 4) & 0x01;
    const bool running = ((b >> 3) & 0x01) != 0;
    bool changed = false;

    if (state_.rtplus_toggle != -1 && state_.rtplus_toggle != toggle) {
        // Item toggled -> clear item-class tags (1..11) cleanly
        uint8_t w = 0;
        for (uint8_t i = 0; i < state_.rtplus_tag_count; i++) {
            if (state_.rtplus_tags[i].type > 11) {
                state_.rtplus_tags[w++] = state_.rtplus_tags[i];
            } else {
                changed = true;
            }
        }
        state_.rtplus_tag_count = w;
    }
    state_.rtplus_toggle = toggle;
    state_.rtplus_running = running;

    const uint8_t type1 = static_cast<uint8_t>(((b & 0x07) << 3) | ((c >> 13) & 0x07));
    const uint8_t start1 = static_cast<uint8_t>((c >> 7) & 0x3F);
    const uint8_t len1 = static_cast<uint8_t>(((c >> 1) & 0x3F) + 1);

    const uint8_t type2 = static_cast<uint8_t>(((c & 0x01) << 5) | ((d >> 11) & 0x1F));
    const uint8_t start2 = static_cast<uint8_t>((d >> 5) & 0x3F);
    const uint8_t len2 = static_cast<uint8_t>((d & 0x1F) + 1);

    if (type1 != 0) update_rtplus_tag(type1, start1, len1);
    if (type2 != 0) update_rtplus_tag(type2, start2, len2);

    changed |= refresh_rtplus_texts();
    return changed;
}

void RdsDecoder::rebuild_ert_clean() {
    uint8_t end = 64;
    for (uint8_t i = 0; i < 64; i++) {
        if (state_.ert_cr_mask & (1ULL << i)) {
            end = i;
            break;
        }
    }
    while (end > 0) {
        const uint8_t idx = end - 1;
        if ((state_.ert_char_mask & (1ULL << idx)) == 0 || state_.ert_raw[idx] == ' ' || state_.ert_raw[idx] == 0) {
            end--;
        } else {
            break;
        }
    }
    uint8_t out = 0;
    for (uint8_t i = 0; i < end && out < 64; i++) {
        if ((state_.ert_char_mask & (1ULL << i)) == 0) {
            state_.ert_clean[out++] = ' ';
            continue;
        }
        const uint8_t b = state_.ert_raw[i];
        if (b >= 0x20 && b <= 0x7E) {
            state_.ert_clean[out++] = static_cast<char>(b);
        } else if (state_.ert_utf8 && (b & 0xE0) == 0xC0 && i + 1 < end &&
                   (state_.ert_char_mask & (1ULL << (i + 1)))) {
            // Simple 2-byte UTF-8 Latin fold
            const uint8_t b2 = state_.ert_raw[++i];
            const uint16_t cp = static_cast<uint16_t>(((b & 0x1F) << 6) | (b2 & 0x3F));
            char folded = '?';
            if (cp >= 0xC0 && cp <= 0xC5)
                folded = 'A';
            else if (cp == 0xC7)
                folded = 'C';
            else if (cp >= 0xC8 && cp <= 0xCB)
                folded = 'E';
            else if (cp >= 0xCC && cp <= 0xCF)
                folded = 'I';
            else if (cp == 0xD1)
                folded = 'N';
            else if (cp >= 0xD2 && cp <= 0xD6)
                folded = 'O';
            else if (cp >= 0xD9 && cp <= 0xDC)
                folded = 'U';
            else if (cp >= 0xE0 && cp <= 0xE5)
                folded = 'a';
            else if (cp == 0xE7)
                folded = 'c';
            else if (cp >= 0xE8 && cp <= 0xEB)
                folded = 'e';
            else if (cp >= 0xEC && cp <= 0xEF)
                folded = 'i';
            else if (cp == 0xF1)
                folded = 'n';
            else if (cp >= 0xF2 && cp <= 0xF6)
                folded = 'o';
            else if (cp >= 0xF9 && cp <= 0xFC)
                folded = 'u';
            else if (cp == 0x150)
                folded = 'O';
            else if (cp == 0x151)
                folded = 'o';
            else if (cp == 0x170)
                folded = 'U';
            else if (cp == 0x171)
                folded = 'u';
            state_.ert_clean[out++] = folded;
        } else {
            state_.ert_clean[out++] = ' ';
        }
    }
    state_.ert_clean[out] = '\0';
}

bool RdsDecoder::process_ert(uint16_t b, uint16_t c, uint16_t d) {
    const uint8_t seg = b & 0x1F;
    if (seg >= 16) return false;  // Keep first 64 bytes
    const uint8_t bytes[4] = {
        static_cast<uint8_t>((c >> 8) & 0xFF),
        static_cast<uint8_t>(c & 0xFF),
        static_cast<uint8_t>((d >> 8) & 0xFF),
        static_cast<uint8_t>(d & 0xFF)};
    bool raw_changed = false;
    for (uint8_t i = 0; i < 4; i++) {
        const uint8_t pos = seg * 4 + i;
        const uint64_t bit = 1ULL << pos;
        if (bytes[i] == 0x0D) {
            if ((state_.ert_cr_mask & bit) == 0) raw_changed = true;
            state_.ert_cr_mask |= bit;
            state_.ert_char_mask |= bit;
            state_.ert_raw[pos] = 0;
        } else {
            if (state_.ert_raw[pos] != bytes[i] || (state_.ert_char_mask & bit) == 0 || (state_.ert_cr_mask & bit) != 0) {
                raw_changed = true;
            }
            state_.ert_raw[pos] = bytes[i];
            state_.ert_cr_mask &= ~bit;
            state_.ert_char_mask |= bit;
        }
    }
    if (!raw_changed) return false;
    char prev[65];
    std::strcpy(prev, state_.ert_clean);
    rebuild_ert_clean();
    bool changed = (std::strcmp(prev, state_.ert_clean) != 0);
    if (state_.rtplus_for_ert) changed |= refresh_rtplus_texts();
    return changed;
}

bool RdsDecoder::process_tmc(uint16_t b, uint16_t c, uint16_t d) {
    const bool x4 = ((b >> 4) & 0x01) != 0;  // 1 = tuning info, 0 = user message
    bool changed = false;

    if (x4) {
        // Tuning info: variants 4 and 5 carry 8-char Service Provider Name (SPN)
        const uint8_t var = b & 0x0F;
        if (var == 4 || var == 5) {
            const uint8_t base = (var == 4) ? 0 : 4;
            const char chars[4] = {
                rds_g0_to_ascii((c >> 8) & 0xFF),
                rds_g0_to_ascii(c & 0xFF),
                rds_g0_to_ascii((d >> 8) & 0xFF),
                rds_g0_to_ascii(d & 0xFF)};
            for (uint8_t i = 0; i < 4; i++) {
                if (state_.tmc_spn[base + i] != chars[i]) {
                    state_.tmc_spn[base + i] = chars[i];
                    changed = true;
                }
            }
            const uint8_t mask_bit = (var == 4) ? 0x01 : 0x02;
            if ((state_.tmc_spn_mask & mask_bit) == 0) {
                state_.tmc_spn_mask |= mask_bit;
                changed = true;
            }
        }
        return changed;
    }

    // User message: single-group (x3=1) or multi-group first group (x3=0 && c bit 15 = 1)
    const bool x3 = ((b >> 3) & 0x01) != 0;
    const bool first_multi = (!x3 && ((c & 0x8000U) != 0));
    if (x3 || first_multi) {
        const uint16_t event = c & 0x07FFU;
        const uint16_t location = d;
        if (event != 0 && location != 0) {
            const uint8_t extent = (c >> 11) & 0x07;
            const bool dir_neg = ((c >> 14) & 0x01) != 0;
            const bool diversion = x3 ? (((c >> 15) & 0x01) != 0) : false;
            const uint8_t duration = b & 0x07;

            state_.tmc_msg_count++;
            if (!state_.tmc_has_msg || state_.tmc_event != event || state_.tmc_location != location ||
                state_.tmc_extent != extent || state_.tmc_dir_neg != dir_neg ||
                state_.tmc_duration != duration || state_.tmc_diversion != diversion) {
                state_.tmc_has_msg = true;
                state_.tmc_event = event;
                state_.tmc_location = location;
                state_.tmc_extent = extent;
                state_.tmc_dir_neg = dir_neg;
                state_.tmc_diversion = diversion;
                state_.tmc_duration = duration;
                changed = true;
            }
        }
    }
    return changed;
}

EonEntry* RdsDecoder::find_or_insert_eon(uint16_t pi_on) {
    size_t pos = 0;
    while (pos < state_.eon_count) {
        if (state_.eons[pos].pi == pi_on) {
            return &state_.eons[pos];
        }
        if (state_.eons[pos].pi > pi_on) {
            break;
        }
        pos++;
    }
    if (state_.eon_count >= RdsState::kMaxEons) return nullptr;
    for (size_t i = state_.eon_count; i > pos; i--) {
        state_.eons[i] = state_.eons[i - 1];
    }
    state_.eons[pos] = EonEntry{};
    state_.eons[pos].pi = pi_on;
    std::memset(state_.eons[pos].ps, ' ', 8);
    state_.eons[pos].ps[8] = '\0';
    state_.eon_count++;
    return &state_.eons[pos];
}

bool RdsDecoder::process_group_14(uint16_t b, uint16_t c, uint16_t d, bool is_c_prime) {
    const uint16_t pi_on = d;
    if (pi_on == 0 || pi_on == state_.pi) return false;

    const bool version_b = ((b >> 11) & 0x01) != 0;
    const uint8_t old_count = state_.eon_count;
    EonEntry* eon = find_or_insert_eon(pi_on);
    if (!eon) return false;

    bool changed = (state_.eon_count != old_count);
    const bool tp_on = ((b >> 4) & 0x01) != 0;
    if (!eon->has_tp || eon->tp != tp_on) {
        eon->has_tp = true;
        eon->tp = tp_on;
        changed = true;
    }

    if (version_b) {
        const bool ta_on = ((b >> 3) & 0x01) != 0;
        if (!eon->has_ta || eon->ta != ta_on) {
            eon->has_ta = true;
            eon->ta = ta_on;
            changed = true;
        }
        return changed;
    }

    if (is_c_prime) return changed;

    const uint8_t var = b & 0x0F;
    if (var <= 3) {
        // PS(ON)
        const char c1 = rds_g0_to_ascii((c >> 8) & 0xFF);
        const char c2 = rds_g0_to_ascii(c & 0xFF);
        const uint8_t idx = var * 2;
        if (eon->ps[idx] != c1 || eon->ps[idx + 1] != c2 || (eon->ps_mask & (1U << var)) == 0) {
            eon->ps[idx] = c1;
            eon->ps[idx + 1] = c2;
            eon->ps_mask |= static_cast<uint8_t>(1U << var);
            changed = true;
        }
    } else if (var == 4) {
        // AF(ON) pair
        const uint8_t afs[2] = {static_cast<uint8_t>((c >> 8) & 0xFF), static_cast<uint8_t>(c & 0xFF)};
        for (uint8_t code : afs) {
            if (eon->af_next_lf_mf) {
                eon->af_next_lf_mf = false;
            } else if (code == 250) {
                eon->af_next_lf_mf = true;
            } else if (code >= 1 && code <= 204) {
                changed |= add_fm_freq(eon->af_mhz10, eon->af_count, EonEntry::kMaxAf, static_cast<uint16_t>(875 + code));
            }
        }
    } else if (var >= 5 && var <= 9) {
        // Mapped frequency pair: high byte = TN freq, low byte = ON freq
        const uint8_t on_code = c & 0xFF;
        if (on_code >= 1 && on_code <= 204) {
            changed |= add_fm_freq(eon->af_mhz10, eon->af_count, EonEntry::kMaxAf, static_cast<uint16_t>(875 + on_code));
        }
    } else if (var == 13) {
        // PTY(ON) + TA(ON)
        const uint8_t pty_on = (c >> 11) & 0x1F;
        const bool ta_on = (c & 0x01) != 0;
        if (!eon->has_pty || eon->pty != pty_on || !eon->has_ta || eon->ta != ta_on) {
            eon->has_pty = true;
            eon->pty = pty_on;
            eon->has_ta = true;
            eon->ta = ta_on;
            changed = true;
        }
    }

    return changed;
}

bool RdsDecoder::process_group_15b(uint16_t b) {
    bool changed = false;
    const bool ta = ((b >> 4) & 0x01) != 0;
    const bool ms = ((b >> 3) & 0x01) != 0;
    const uint8_t di_bit = (b >> 2) & 0x01;
    const uint8_t seg = b & 0x03;
    const uint8_t di_pos = 3 - seg;

    if (!state_.has_flags || state_.ta != ta || state_.ms != ms) {
        state_.has_flags = true;
        state_.ta = ta;
        state_.ms = ms;
        changed = true;
    }
    const uint8_t old_di = state_.di;
    const uint8_t old_mask = state_.di_mask;
    if (di_bit)
        state_.di |= static_cast<uint8_t>(1U << di_pos);
    else
        state_.di &= static_cast<uint8_t>(~(1U << di_pos));
    state_.di_mask |= static_cast<uint8_t>(1U << di_pos);
    if (state_.di != old_di || state_.di_mask != old_mask) changed = true;
    return changed;
}

}  // namespace ui::external_app::rds_rx
