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

#include "ui_rds_rx.hpp"
#include "baseband_api.hpp"
#include "theme.hpp"
#include "ui_font_fixed_5x8.hpp"
#include "ui_font_fixed_8x16.hpp"
#include "ch.h"
#include <cstdio>
#include <cstring>

using namespace portapack;

namespace ui::external_app::rds_rx {

namespace {

// Helper to append formatted text safely into a fixed char buffer
struct LineFmt {
    char* buf;
    size_t cap;
    size_t len{0};

    LineFmt(char* b, size_t c)
        : buf{b}, cap{c} {
        if (cap > 0) buf[0] = '\0';
    }

    void append(const char* s) {
        if (!s || len + 1 >= cap) return;
        while (*s && len + 1 < cap) {
            buf[len++] = *s++;
        }
        buf[len] = '\0';
    }

    void append_n(const char* s, size_t n) {
        if (!s || len + 1 >= cap) return;
        size_t i = 0;
        while (i < n && s[i] && len + 1 < cap) {
            buf[len++] = s[i++];
        }
        buf[len] = '\0';
    }

    void append_char(char c) {
        if (len + 1 < cap) {
            buf[len++] = c;
            buf[len] = '\0';
        }
    }

    size_t printable_len() const {
        size_t n = 0;
        for (size_t i = 0; i < len; i++) {
            if (buf[i] == '\x1B') {
                if (i + 1 < len) i++;
            } else {
                n++;
            }
        }
        return n;
    }
};

void format_freq_mhz10(char out[8], uint16_t mhz10) {
    std::snprintf(out, 8, "%u.%u", static_cast<unsigned>(mhz10 / 10), static_cast<unsigned>(mhz10 % 10));
}

bool is_non_blank(const char* s, size_t n) {
    for (size_t i = 0; i < n && s[i]; i++) {
        if (s[i] != ' ') return true;
    }
    return false;
}

void trim_copy(char* dst, size_t dst_cap, const char* src, size_t max_len) {
    size_t start = 0;
    size_t end = 0;
    while (end < max_len && src[end]) end++;
    while (start < end && src[start] == ' ') start++;
    while (end > start && src[end - 1] == ' ') end--;
    size_t n = end - start;
    if (n + 1 > dst_cap) n = dst_cap - 1;
    std::memcpy(dst, src + start, n);
    dst[n] = '\0';
}

}  // namespace

/* ---- RdsBoardWidget ---- */

RdsBoardWidget::RdsBoardWidget(Rect parent_rect, const RdsDecoder& decoder)
    : Widget{parent_rect},
      decoder_{decoder} {
    set_focusable(true);
}

void RdsBoardWidget::on_show() {
    invalidate_cache(true);
}

void RdsBoardWidget::on_focus() {
    dividers_dirty_ = true;
    set_dirty();
}

void RdsBoardWidget::on_blur() {
    dividers_dirty_ = true;
    set_dirty();
}

void RdsBoardWidget::set_raw_mode(bool raw) {
    if (raw_mode_ != raw) {
        raw_mode_ = raw;
        scroll_offset_ = 0;
        invalidate_cache(true);
    }
}

void RdsBoardWidget::set_rbds_mode(bool rbds) {
    if (rbds_mode_ != rbds) {
        rbds_mode_ = rbds;
        set_dirty();
    }
}

void RdsBoardWidget::invalidate_cache(bool full_clear) {
    if (full_clear) full_clear_ = true;
    dividers_dirty_ = true;
    rendered_hero_.valid = false;
    rendered_footer_.valid = false;
    for (auto& r : rendered_rows_) r.valid = false;
    prev_drawn_rows_ = 0;
    set_dirty();
}

void RdsBoardWidget::reset_scroll() {
    scroll_offset_ = 0;
}

void RdsBoardWidget::scroll_by(int16_t delta) {
    const auto rect = screen_rect();
    constexpr Dim kBodyTop = 20;
    constexpr Dim kFooterReserve = 13;
    constexpr Dim kRowPitch = 11;
    const Dim body_h = rect.height() - kBodyTop - kFooterReserve;
    const int16_t vis = (body_h > 0) ? static_cast<int16_t>(body_h / kRowPitch) : 0;
    const int16_t max_off = (last_total_rows_ > vis) ? static_cast<int16_t>(last_total_rows_ - vis) : 0;

    int16_t next = static_cast<int16_t>(scroll_offset_ + delta);
    if (next < 0) next = 0;
    if (next > max_off) next = max_off;
    if (next != scroll_offset_) {
        scroll_offset_ = next;
        set_dirty();
    }
}

bool RdsBoardWidget::on_key(const KeyEvent event) {
    if (event == KeyEvent::Up) {
        if (scroll_offset_ > 0) {
            scroll_by(-1);
            return true;
        }
        return false;  // allow focus to move back up to controls
    }
    if (event == KeyEvent::Down) {
        scroll_by(1);
        return true;
    }
    if (event == KeyEvent::Left) {
        if (scroll_offset_ > 0) {
            scroll_by(-4);
            return true;
        }
        return false;
    }
    if (event == KeyEvent::Right) {
        scroll_by(4);
        return true;
    }
    return false;
}

bool RdsBoardWidget::on_encoder(const EncoderEvent event) {
    if (event != 0) {
        scroll_by(static_cast<int16_t>(event));
        return true;
    }
    return false;
}

bool RdsBoardWidget::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
        const auto rect = screen_rect();
        if (event.point.y() < rect.top() + rect.height() / 2) {
            scroll_by(-3);
        } else {
            scroll_by(3);
        }
        return true;
    }
    return false;
}

void RdsBoardWidget::draw_padded_line(Painter& painter, Point p, const Font& font, Color fg, Color bg, const char* text, size_t max_cols) {
    char out[kLineCap + 68];
    size_t out_len = 0;
    size_t printable = 0;
    const size_t max_out = sizeof(out) - 1;

    for (size_t i = 0; text[i] != '\0' && printable < max_cols; i++) {
        if (text[i] == '\x1B') {
            if (text[i + 1] != '\0' && out_len + 2 <= max_out) {
                out[out_len++] = text[i];
                out[out_len++] = text[i + 1];
                i++;
            }
        } else {
            if (out_len + 1 <= max_out) {
                out[out_len++] = text[i];
                printable++;
            }
        }
    }
    while (printable < max_cols && out_len + 1 <= max_out) {
        out[out_len++] = ' ';
        printable++;
    }
    out[out_len] = '\0';

    painter.draw_string(p, font, fg, bg, std::string_view{out, out_len});
}

bool RdsBoardWidget::update_cached_line(CachedLine& cache, Painter& painter, Point p, const Font& font, Color fg, Color bg, const char* text, size_t max_cols) {
    if (cache.valid && cache.fg == fg.v && cache.bg == bg.v &&
        std::strncmp(cache.text, text, kLineCap) == 0) {
        return false;
    }
    std::strncpy(cache.text, text, kLineCap - 1);
    cache.text[kLineCap - 1] = '\0';
    cache.fg = fg.v;
    cache.bg = bg.v;
    cache.valid = true;
    draw_padded_line(painter, p, font, fg, bg, cache.text, max_cols);
    return true;
}

void RdsBoardWidget::build_hero(char* buf, size_t cap, Color& fg) const {
    const auto& s = decoder_.state();
    LineFmt fmt(buf, cap);

    if (!s.has_pi) {
        fg = Color::light_grey();
        fmt.append("Waiting for RDS...");
        return;
    }

    fg = Color::white();
    // PS name (bold yellow if received, dim dashes if not yet)
    if (s.ps_seg_mask != 0) {
        fmt.append(STR_COLOR_YELLOW);
        fmt.append_n(s.ps, 8);
    } else {
        fmt.append(STR_COLOR_DARK_GREY);
        fmt.append("--------");
    }

    // PI code
    char tmp[24];
    std::snprintf(tmp, sizeof(tmp), " " STR_COLOR_CYAN "PI:" STR_COLOR_WHITE "%04X", s.pi);
    fmt.append(tmp);

    // Country (via ECC) or Area Coverage
    const char* cc = s.has_ecc ? RdsDecoder::country_code(s.pi, s.ecc) : nullptr;
    if (cc) {
        fmt.append(" " STR_COLOR_GREEN);
        fmt.append(cc);
    }

    // RBDS Callsign if RBDS mode is active (or US/CA ECC)
    char call[5];
    const bool show_rbds = rbds_mode_ || (s.has_ecc && (s.ecc == 0xA0 || s.ecc == 0xA1));
    if (show_rbds && RdsDecoder::rbds_callsign(s.pi, call)) {
        fmt.append(" " STR_COLOR_GREEN);
        fmt.append(call);
    } else {
        fmt.append(" " STR_COLOR_LIGHT_GREY);
        fmt.append(RdsDecoder::area_coverage_name(s.pi));
    }
}

void RdsBoardWidget::build_footer(char* buf, size_t cap, size_t max_cols, int16_t total_rows, int16_t visible_rows) const {
    const auto& s = decoder_.state();
    LineFmt fmt(buf, cap);

    char scroll_badge[24] = "";
    size_t badge_len = 0;
    if (visible_rows > 0 && total_rows > visible_rows) {
        const int16_t first = static_cast<int16_t>(scroll_offset_ + 1);
        int16_t last = static_cast<int16_t>(scroll_offset_ + visible_rows);
        if (last > total_rows) last = total_rows;
        std::snprintf(scroll_badge, sizeof(scroll_badge), " %d-%d/%d", first, last, total_rows);
        badge_len = std::strlen(scroll_badge);
    }

    const size_t left_limit = (max_cols > badge_len) ? (max_cols - badge_len) : max_cols;
    fmt.append(STR_COLOR_CYAN "GRP:" STR_COLOR_LIGHT_GREY);
    if (s.groups_seen_mask == 0) {
        fmt.append(" -");
    } else {
        for (uint8_t g = 0; g < 32; g++) {
            if ((s.groups_seen_mask & (1UL << g)) == 0) continue;
            char tok[6];
            std::snprintf(tok, sizeof(tok), " %u%c", static_cast<unsigned>(g >> 1), (g & 1) ? 'B' : 'A');
            if (fmt.printable_len() + std::strlen(tok) > left_limit) break;
            fmt.append(tok);
        }
    }

    if (badge_len > 0) {
        while (fmt.printable_len() < left_limit) fmt.append_char(' ');
        fmt.append(STR_COLOR_YELLOW);
        fmt.append(scroll_badge);
    }
}

void RdsBoardWidget::paint(Painter& painter) {
    const auto rect = screen_rect();
    if (rect.is_empty()) return;

    const Color bg = Theme::getInstance()->bg_darkest->background;
    const Color div_color = has_focus() ? Theme::getInstance()->fg_cyan->foreground : Color::dark_grey();

    constexpr Dim kHeroY = 0;
    constexpr Dim kDiv1Y = 17;
    constexpr Dim kBodyTop = 20;
    constexpr Dim kRowPitch = 11;
    constexpr Dim kFooterH = 10;
    constexpr Dim kDiv2Reserve = 12;

    const Dim footer_y = rect.height() - kFooterH;
    const Dim div2_y = rect.height() - kDiv2Reserve;
    const Dim body_h = div2_y - kBodyTop;
    size_t visible_rows = (body_h > 0) ? static_cast<size_t>(body_h / kRowPitch) : 0;
    if (visible_rows > kMaxVisibleRows) visible_rows = kMaxVisibleRows;

    const size_t hero_cols = static_cast<size_t>(rect.width() / 8);
    const size_t small_cols = static_cast<size_t>(rect.width() / 5);

    if (full_clear_) {
        painter.fill_rectangle(rect, bg);
        rendered_hero_.valid = false;
        rendered_footer_.valid = false;
        for (auto& r : rendered_rows_) r.valid = false;
        prev_drawn_rows_ = 0;
        dividers_dirty_ = true;
        full_clear_ = false;
    }

    if (dividers_dirty_) {
        painter.draw_hline({rect.left(), rect.top() + kDiv1Y}, rect.width(), div_color);
        painter.draw_hline({rect.left(), rect.top() + div2_y}, rect.width(), div_color);
        dividers_dirty_ = false;
    }

    // 1. Hero banner (fixed 8x16, always at top)
    char line_buf[kLineCap];
    Color hero_fg = Color::white();
    build_hero(line_buf, sizeof(line_buf), hero_fg);
    update_cached_line(rendered_hero_, painter, {rect.left(), rect.top() + kHeroY},
                       ui::font::fixed_8x16, hero_fg, bg, line_buf, hero_cols);

    // 2. Streaming body row emitter (zero extra RAM, zero flicker!)
    int16_t total_rows = 0;
    uint8_t drawn_rows = 0;

    auto render_body = [&]() {
        total_rows = 0;
        drawn_rows = 0;

        auto emit_row = [&](const char* text, Color fg = Color::white()) {
            const int16_t idx = total_rows++;
            if (idx >= scroll_offset_ && drawn_rows < visible_rows) {
                const uint8_t slot = drawn_rows++;
                const Coord y = static_cast<Coord>(rect.top() + kBodyTop + slot * kRowPitch);
                update_cached_line(rendered_rows_[slot], painter, {rect.left(), y},
                                   ui::font::fixed_5x8, fg, bg, text, small_cols);
            }
        };

        // Word-wrapping emitter for long text sections (RT, eRT)
        auto emit_wrapped = [&](const char* label_esc, const char* label_plain,
                                const char* text, Color val_fg) {
            const size_t prefix_len = std::strlen(label_plain);
            const char* p = text;
            bool first = true;
            while (*p) {
                const size_t avail = (small_cols > prefix_len) ? (small_cols - prefix_len) : 1;
                const size_t rem = std::strlen(p);
                size_t take = rem;
                if (take > avail) {
                    take = avail;
                    // Try breaking nicely on a space
                    size_t sp = take;
                    while (sp > avail / 2 && p[sp] != ' ') sp--;
                    if (p[sp] == ' ') take = sp;
                }
                LineFmt fmt(line_buf, sizeof(line_buf));
                if (first) {
                    fmt.append(label_esc);
                    first = false;
                } else {
                    for (size_t k = 0; k < prefix_len; k++) fmt.append_char(' ');
                }
                fmt.append(STR_COLOR_FOREGROUND);
                fmt.append_n(p, take);
                emit_row(line_buf, val_fg);

                p += take;
                while (*p == ' ') p++;
            }
        };

        const auto& s = decoder_.state();

        if (raw_mode_) {
            // Raw Hex Group Monitor (newest at top)
            if (s.raw_count == 0) {
                emit_row("No RDS groups received yet.", Color::light_grey());
            } else {
                const uint8_t n = s.raw_count;
                for (uint8_t i = 0; i < n; i++) {
                    const uint8_t ring_idx = static_cast<uint8_t>((s.raw_head + RdsState::kRawRingSize - 1 - i) % RdsState::kRawRingSize);
                    const auto& g = s.raw_ring[ring_idx];
                    const uint8_t gtype = (g.block_b >> 12) & 0x0F;
                    const char gver = ((g.block_b >> 11) & 1) ? 'B' : 'A';
                    const uint32_t seq = (s.raw_seq > i) ? (s.raw_seq - i) : 0;

                    char c_str[6], d_str[6];
                    if (g.valid_blocks >= 3)
                        std::snprintf(c_str, sizeof(c_str), "%04X", g.block_c);
                    else
                        std::strcpy(c_str, "----");
                    if (g.valid_blocks == 4)
                        std::snprintf(d_str, sizeof(d_str), "%04X", g.block_d);
                    else
                        std::strcpy(d_str, "----");

                    const char* col = (g.valid_blocks == 4) ? STR_COLOR_WHITE : STR_COLOR_YELLOW;
                    std::snprintf(line_buf, sizeof(line_buf),
                                  STR_COLOR_LIGHT_GREY "#%04lu %s%04X %04X %s %s " STR_COLOR_CYAN "%2u%c%s",
                                  static_cast<unsigned long>(seq % 10000UL), col,
                                  g.block_a, g.block_b, c_str, d_str,
                                  static_cast<unsigned>(gtype), gver,
                                  g.is_c_prime ? "'" : "");
                    emit_row(line_buf, Color::white());
                }
            }
        } else if (s.has_pi) {
            // === CANONICAL ORDER RDS DASHBOARD ===
            // Sections absent from the station take ZERO space.
            // Every section always lands in the exact same deterministic order.

            // 1. Metadata & Flags (PTY, PTYN, TP, TA!, Mus/Sph, DI)
            if (s.has_meta || s.has_flags) {
                LineFmt fmt(line_buf, sizeof(line_buf));
                fmt.append(STR_COLOR_CYAN "PTY:" STR_COLOR_WHITE);
                fmt.append(RdsDecoder::pty_name(s.pty, rbds_mode_));

                if (s.ptyn_seg_mask != 0 && is_non_blank(s.ptyn, 8)) {
                    char ptyn_trim[9];
                    trim_copy(ptyn_trim, sizeof(ptyn_trim), s.ptyn, 8);
                    fmt.append(" " STR_COLOR_YELLOW "[");
                    fmt.append(ptyn_trim);
                    fmt.append("]");
                }

                if (s.has_meta && s.tp) fmt.append(" " STR_COLOR_GREEN "TP");
                if (s.has_flags) {
                    if (s.ta) fmt.append(" " STR_COLOR_RED "TA!");
                    fmt.append(s.ms ? " " STR_COLOR_LIGHT_GREY "Mus" : " " STR_COLOR_LIGHT_GREY "Sph");
                    if (s.di_mask & 0x01) fmt.append((s.di & 0x01) ? " ST" : " Mo");
                    if ((s.di_mask & 0x04) && (s.di & 0x04)) fmt.append(" CMP");
                    if ((s.di_mask & 0x02) && (s.di & 0x02)) fmt.append(" AH");
                    if ((s.di_mask & 0x08) && (s.di & 0x08)) fmt.append(" dPTY");
                }
                emit_row(line_buf, Color::white());
            }

            // 2. RadioText (RT) — only if non-empty, wrapped cleanly
            if (s.rt_clean[0] != '\0') {
                emit_wrapped(STR_COLOR_CYAN "RT: ", "RT: ", s.rt_clean, Color::white());
            }

            // 3. RadioText+ (RT+) — sorted deterministically by tag type ID
            for (uint8_t i = 0; i < s.rtplus_tag_count; i++) {
                const auto& tag = s.rtplus_tags[i];
                if (!tag.valid || tag.text[0] == '\0') continue;
                const char* name = RdsDecoder::rtplus_type_name(tag.type);
                if (!name[0]) continue;

                char lbl_esc[20];
                char lbl_plain[12];
                std::snprintf(lbl_plain, sizeof(lbl_plain), "%-7s ", name);
                std::snprintf(lbl_esc, sizeof(lbl_esc), STR_COLOR_GREEN "%s", lbl_plain);
                emit_wrapped(lbl_esc, lbl_plain, tag.text, Color::yellow());
            }

            // 4. Alternative Frequencies (AF) — sorted ascending MHz (+ AM if present)
            if (s.af_count > 0 || s.af_am_count > 0) {
                char hdr_plain[12];
                char hdr_esc[20];
                std::snprintf(hdr_plain, sizeof(hdr_plain), "AF(%u): ", static_cast<unsigned>(s.af_count));
                std::snprintf(hdr_esc, sizeof(hdr_esc), STR_COLOR_CYAN "%s", hdr_plain);
                const size_t indent = std::strlen(hdr_plain);

                LineFmt fmt(line_buf, sizeof(line_buf));
                fmt.append(hdr_esc);
                fmt.append(STR_COLOR_WHITE);

                auto push_token = [&](const char* tok) {
                    const size_t tlen = std::strlen(tok);
                    if (fmt.printable_len() > indent && fmt.printable_len() + 1 + tlen > small_cols) {
                        emit_row(line_buf, Color::white());
                        fmt = LineFmt(line_buf, sizeof(line_buf));
                        for (size_t k = 0; k < indent; k++) fmt.append_char(' ');
                        fmt.append(STR_COLOR_WHITE);
                    } else if (fmt.printable_len() > indent) {
                        fmt.append_char(' ');
                    }
                    fmt.append(tok);
                };

                for (uint8_t i = 0; i < s.af_count; i++) {
                    char fstr[8];
                    format_freq_mhz10(fstr, s.af_mhz10[i]);
                    push_token(fstr);
                }
                for (uint8_t i = 0; i < s.af_am_count; i++) {
                    char amstr[10];
                    std::snprintf(amstr, sizeof(amstr), "%uk", static_cast<unsigned>(s.af_am_khz[i]));
                    push_token(amstr);
                }
                if (fmt.printable_len() > indent) {
                    emit_row(line_buf, Color::white());
                }
            }

            // 5. Clock Time (CT) & Program Item Number (PIN)
            if (s.has_ct || s.has_pin) {
                LineFmt fmt(line_buf, sizeof(line_buf));
                if (s.has_ct) {
                    const int8_t off = s.ct_offset_half_hours;
                    const char sign = (off < 0) ? '-' : '+';
                    const uint8_t abs_half = static_cast<uint8_t>(off < 0 ? -off : off);
                    char ct_buf[48];
                    std::snprintf(ct_buf, sizeof(ct_buf),
                                  STR_COLOR_CYAN "CT: " STR_COLOR_WHITE "%04u-%02u-%02u %02u:%02u %c%02u:%02u",
                                  static_cast<unsigned>(s.ct_year),
                                  static_cast<unsigned>(s.ct_month),
                                  static_cast<unsigned>(s.ct_day),
                                  static_cast<unsigned>(s.ct_hour),
                                  static_cast<unsigned>(s.ct_minute),
                                  sign,
                                  static_cast<unsigned>(abs_half / 2),
                                  static_cast<unsigned>((abs_half % 2) * 30));
                    fmt.append(ct_buf);
                }
                if (s.has_pin) {
                    char pin_buf[24];
                    std::snprintf(pin_buf, sizeof(pin_buf),
                                  STR_COLOR_CYAN "PIN: " STR_COLOR_WHITE "D%02u %02u:%02u",
                                  static_cast<unsigned>(s.pin_day),
                                  static_cast<unsigned>(s.pin_hour),
                                  static_cast<unsigned>(s.pin_minute));
                    if (s.has_ct) {
                        if (fmt.printable_len() + 2 + 14 <= small_cols) {
                            fmt.append("  ");
                            fmt.append(pin_buf);
                        } else {
                            emit_row(line_buf, Color::white());
                            fmt = LineFmt(line_buf, sizeof(line_buf));
                            fmt.append(pin_buf);
                        }
                    } else {
                        fmt.append(pin_buf);
                    }
                }
                emit_row(line_buf, Color::white());
            }

            // 6. Slow Labeling Codes (SLC: ECC, LIC, LA, TMC-ID, EWS)
            if (s.has_ecc || s.has_lic || s.has_tmc_id || s.has_ews_id || s.slc_la) {
                LineFmt fmt(line_buf, sizeof(line_buf));
                fmt.append(STR_COLOR_CYAN "SLC:" STR_COLOR_WHITE);
                char tmp[24];
                if (s.has_ecc) {
                    const char* cc = RdsDecoder::country_code(s.pi, s.ecc);
                    if (cc)
                        std::snprintf(tmp, sizeof(tmp), " ECC=%02X(%s)", s.ecc, cc);
                    else
                        std::snprintf(tmp, sizeof(tmp), " ECC=%02X", s.ecc);
                    fmt.append(tmp);
                }
                if (s.has_lic) {
                    const char* lang = RdsDecoder::language_name(s.lic);
                    if (lang)
                        std::snprintf(tmp, sizeof(tmp), " LIC=%02X(%s)", s.lic, lang);
                    else
                        std::snprintf(tmp, sizeof(tmp), " LIC=%02X", s.lic);
                    fmt.append(tmp);
                }
                if (s.slc_la) {
                    fmt.append(" LA=1");
                }
                if (s.has_tmc_id) {
                    std::snprintf(tmp, sizeof(tmp), " TMC=%03X", s.tmc_id);
                    fmt.append(tmp);
                }
                if (s.has_ews_id) {
                    std::snprintf(tmp, sizeof(tmp), " EWS=%03X", s.ews_id);
                    fmt.append(tmp);
                }
                emit_row(line_buf, Color::white());
            }

            // 7. Open Data Applications (ODA) — sorted by group number
            if (s.oda_count > 0) {
                constexpr size_t kOdaIndent = 5;
                LineFmt fmt(line_buf, sizeof(line_buf));
                fmt.append(STR_COLOR_CYAN "ODA: " STR_COLOR_WHITE);

                for (uint8_t i = 0; i < s.oda_count; i++) {
                    const auto& o = s.odas[i];
                    const char* name = RdsDecoder::oda_name(o.aid);
                    char tok[20];
                    if (o.app_group != 0) {
                        if (name)
                            std::snprintf(tok, sizeof(tok), "%u%c:%s", static_cast<unsigned>(o.app_group >> 1),
                                          (o.app_group & 1) ? 'B' : 'A', name);
                        else
                            std::snprintf(tok, sizeof(tok), "%u%c:%04X", static_cast<unsigned>(o.app_group >> 1),
                                          (o.app_group & 1) ? 'B' : 'A', o.aid);
                    } else {
                        if (name)
                            std::snprintf(tok, sizeof(tok), "%s(%04X)", name, o.aid);
                        else
                            std::snprintf(tok, sizeof(tok), "%04X", o.aid);
                    }

                    const size_t tlen = std::strlen(tok);
                    if (fmt.printable_len() > kOdaIndent && fmt.printable_len() + 1 + tlen > small_cols) {
                        emit_row(line_buf, Color::white());
                        fmt = LineFmt(line_buf, sizeof(line_buf));
                        for (size_t k = 0; k < kOdaIndent; k++) fmt.append_char(' ');
                        fmt.append(STR_COLOR_WHITE);
                    } else if (fmt.printable_len() > kOdaIndent) {
                        fmt.append_char(' ');
                    }
                    fmt.append(tok);
                }
                emit_row(line_buf, Color::white());
            }

            // 8. Enhanced RadioText (eRT)
            if (s.ert_clean[0] != '\0') {
                emit_wrapped(STR_COLOR_CYAN "eRT: ", "eRT: ", s.ert_clean, Color::white());
            }

            // 9. Traffic Message Channel (TMC)
            if (s.tmc_has_msg || s.tmc_spn_mask != 0 || s.tmc_has_info) {
                LineFmt fmt(line_buf, sizeof(line_buf));
                fmt.append(STR_COLOR_CYAN "TMC:" STR_COLOR_WHITE);
                char tmp[48];
                if (s.tmc_spn_mask != 0 && is_non_blank(s.tmc_spn, 8)) {
                    char spn[9];
                    trim_copy(spn, sizeof(spn), s.tmc_spn, 8);
                    fmt.append(" " STR_COLOR_YELLOW);
                    fmt.append(spn);
                    fmt.append(STR_COLOR_WHITE);
                }
                if (s.tmc_has_info && !s.tmc_has_msg) {
                    std::snprintf(tmp, sizeof(tmp), " LTN=%u SID=%u",
                                  static_cast<unsigned>(s.tmc_ltn), static_cast<unsigned>(s.tmc_sid));
                    fmt.append(tmp);
                }
                if (s.tmc_has_msg) {
                    std::snprintf(tmp, sizeof(tmp), " Evt:%u Loc:%u E%u%c (%lu)",
                                  static_cast<unsigned>(s.tmc_event),
                                  static_cast<unsigned>(s.tmc_location),
                                  static_cast<unsigned>(s.tmc_extent),
                                  s.tmc_dir_neg ? '-' : '+',
                                  static_cast<unsigned long>(s.tmc_msg_count));
                    fmt.append(tmp);
                }
                emit_row(line_buf, Color::white());
            }

            // 10. Enhanced Other Networks (EON) — sorted deterministically by PI
            for (uint8_t i = 0; i < s.eon_count; i++) {
                const auto& e = s.eons[i];
                LineFmt fmt(line_buf, sizeof(line_buf));
                char tmp[20];
                std::snprintf(tmp, sizeof(tmp), STR_COLOR_CYAN "EON " STR_COLOR_WHITE "%04X ", e.pi);
                fmt.append(tmp);

                if (e.ps_mask != 0) {
                    fmt.append(STR_COLOR_YELLOW);
                    fmt.append_n(e.ps, 8);
                    fmt.append(STR_COLOR_WHITE);
                } else if (e.has_pty) {
                    fmt.append(STR_COLOR_LIGHT_GREY);
                    fmt.append(RdsDecoder::pty_name(e.pty, rbds_mode_));
                    fmt.append(STR_COLOR_WHITE);
                }

                if (e.has_ta && e.ta) {
                    fmt.append(" " STR_COLOR_RED "TA!" STR_COLOR_WHITE);
                } else if (e.has_tp && e.tp) {
                    fmt.append(" " STR_COLOR_GREEN "TP" STR_COLOR_WHITE);
                }

                for (uint8_t k = 0; k < e.af_count; k++) {
                    char fstr[8];
                    format_freq_mhz10(fstr, e.af_mhz10[k]);
                    if (fmt.printable_len() + 1 + std::strlen(fstr) > small_cols) break;
                    fmt.append_char(' ');
                    fmt.append(fstr);
                }
                emit_row(line_buf, Color::white());
            }
        }
    };

    render_body();

    // Clamp scroll offset if content shrank and re-render immediately if needed
    const int16_t max_off = (total_rows > static_cast<int16_t>(visible_rows))
                                ? static_cast<int16_t>(total_rows - static_cast<int16_t>(visible_rows))
                                : 0;
    if (scroll_offset_ > max_off) {
        scroll_offset_ = max_off;
        render_body();
    }
    last_total_rows_ = total_rows;

    // Clear ONLY abandoned rows below drawn_rows (never touches active rows!)
    for (uint8_t slot = drawn_rows; slot < prev_drawn_rows_ && slot < visible_rows; slot++) {
        const Coord y = static_cast<Coord>(rect.top() + kBodyTop + slot * kRowPitch);
        painter.fill_rectangle({rect.left(), y, rect.width(), kRowPitch}, bg);
        rendered_rows_[slot].valid = false;
    }
    prev_drawn_rows_ = drawn_rows;

    // 3. Pinned footer (Groups seen + scroll badge)
    build_footer(line_buf, sizeof(line_buf), small_cols, total_rows, static_cast<int16_t>(visible_rows));
    update_cached_line(rendered_footer_, painter, {rect.left(), rect.top() + footer_y},
                       ui::font::fixed_5x8, Color::light_grey(), bg, line_buf, small_cols);
}

/* ---- RdsRxView ---- */

RdsRxView::RdsRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_rds_rx);

    add_children({&field_frequency, &field_rf_amp, &field_lna, &field_vga, &rssi, &channel,
                  &options_view, &options_std, &button_clear, &text_status, &board_});

    field_frequency.set_step(100000);
    field_frequency.updated = [this](rf::Frequency) {
        this->reset_station();
    };

    options_view.set_selected_index(0);
    options_view.on_change = [this](size_t, OptionsField::value_t v) {
        raw_mode_ = (v != 0);
        board_.set_raw_mode(raw_mode_);
    };

    options_std.set_selected_index(rbds_mode_ ? 1 : 0);
    board_.set_rbds_mode(rbds_mode_);
    options_std.on_change = [this](size_t, OptionsField::value_t v) {
        rbds_mode_ = (v != 0);
        board_.set_rbds_mode(rbds_mode_);
    };

    button_clear.on_select = [this](Button&) {
        this->reset_station();
    };

    text_status.set_style(Theme::getInstance()->fg_light);
    update_status_text(true);

    receiver_model.set_modulation(ReceiverModel::Mode::WidebandFMAudio);
    receiver_model.set_sampling_rate(3072000);
    receiver_model.set_baseband_bandwidth(1750000);
    receiver_model.set_squelch_level(0);
    receiver_model.enable();
}

void RdsRxView::focus() {
    field_frequency.focus();
}

void RdsRxView::paint(Painter& painter) {
    View::paint(painter);
    board_.invalidate_cache(true);
}

void RdsRxView::on_show() {
    board_.invalidate_cache(true);
}

void RdsRxView::reset_station() {
    decoder_.reset();
    board_.reset_scroll();
    board_.invalidate_cache(true);
    update_status_text(true);
}

void RdsRxView::update_status_text(bool force) {
    const systime_t now = chTimeNow();
    if (!force && (now - last_status_ms_) < 400) return;
    last_status_ms_ = now;

    const auto& s = decoder_.state();
    char buf[20];
    if (s.total_groups == 0) {
        std::strcpy(buf, "No RDS");
    } else if (raw_mode_) {
        std::snprintf(buf, sizeof(buf), "OK:%u%% #%lu",
                      static_cast<unsigned>(decoder_.quality_percent()),
                      static_cast<unsigned long>(s.valid4_groups));
    } else {
        std::snprintf(buf, sizeof(buf), "Sig:%u%%",
                      static_cast<unsigned>(decoder_.quality_percent()));
    }
    if (std::strcmp(buf, last_status_text_) != 0) {
        std::strcpy(last_status_text_, buf);
        text_status.set(buf);
    }
}

void RdsRxView::on_data_rds(const RDSGroupMessage& msg) {
    uint8_t valid_blocks = 4;
    if (msg.is_debug) {
        if (msg.debug_1 == 777)
            valid_blocks = 2;  // A+B
        else if (msg.debug_1 == 888)
            valid_blocks = 3;  // A+B+C
        else
            return;
    }

    const bool changed = decoder_.feed(msg.block_a, msg.block_b, msg.block_c, msg.block_d,
                                       valid_blocks, msg.is_c_prime);

    if (raw_mode_) {
        // Throttle raw view redraws to ~8 Hz so high group rate stays crisp and flicker-free
        const systime_t now = chTimeNow();
        if ((now - last_raw_paint_ms_) >= 120) {
            last_raw_paint_ms_ = now;
            board_.set_dirty();
        }
    } else if (changed) {
        // Only dirty the board when decoded station data actually changed!
        board_.set_dirty();
    }

    update_status_text(false);
}

RdsRxView::~RdsRxView() {
    receiver_model.disable();
    baseband::shutdown();
}

}  // namespace ui::external_app::rds_rx
