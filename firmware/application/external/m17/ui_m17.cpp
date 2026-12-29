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

#include "ui_m17.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_hal.hpp"
#include "portapack_persistent_memory.hpp"
#include "portapack_shared_memory.hpp"
#include "ui_textentry.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace portapack;

namespace ui::external_app::m17 {

namespace {

// Base-40 callsign alphabet: digit 0 is space/padding, then A-Z, 0-9, '-', '/', '.'
constexpr char BASE40_CHARS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
constexpr uint8_t BASE40_INVALID = 0xFFu;

constexpr char ascii_upper(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

// Map an ASCII character to its M17 Base-40 digit (0..39), or BASE40_INVALID if unsupported.
// Linear scan over BASE40_CHARS keeps a single source of truth and saves code size on M0.
uint8_t base40_digit(char c) {
    c = ascii_upper(c);
    for (uint8_t i = 0; i < 40u; i++) {
        if (BASE40_CHARS[i] == c) return i;
    }
    return BASE40_INVALID;
}

// Read/write 3 big-endian bytes as a 24-bit unsigned integer.
// Both 40^9 (0xEE6B28000000) and 40^9 + 40^8 (0xF46109000000) have exact zero low 24 bits,
// so M17 hash-address range checks and +/- 40^9 offsets only touch the upper 3 bytes in 32-bit math.
__attribute__((noinline)) uint32_t get_be24(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
}

__attribute__((noinline)) void put_be24(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 16);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v);
}

// Encode an M17 v2.2.0 callsign into 6 big-endian bytes (all zeros on invalid input):
//   "@ALL"       -> 0xFFFFFFFFFFFF (broadcast)
//   "#<1..8 ch>" -> 40^9 + Base40(body) (hash address: 0xEE6B28000001..0xF46108FFFFFF)
//   "<1..9 ch>"  -> Base40(call)        (standard callsign: 1..40^9 - 1)
// M17 packs the first character into the least-significant Base-40 digit, so we fold
// right-to-left using plain 6-byte big-endian arithmetic (out = out * 40 + digit).
void encode_callsign(const char* call, uint8_t out[::m17::CALLSIGN_BYTES]) {
    memset(out, 0, ::m17::CALLSIGN_BYTES);
    const size_t raw_len = strlen(call);
    if (raw_len == 4u && memcmp(call, DEFAULT_DST_CALL, 4u) == 0) {
        memset(out, 0xFF, ::m17::CALLSIGN_BYTES);
        return;
    }

    // Hash addresses start with '#' followed by 1..8 Base-40 chars; standard calls take 1..9.
    const bool is_hash = (call[0] == '#');
    const char* body = call + is_hash;
    const size_t len = raw_len - is_hash;
    const size_t max_len = ::m17::CALLSIGN_MAX_LEN - is_hash;
    if (len == 0u || len > max_len) return;

    uint8_t non_space = 0;
    for (size_t i = len; i-- > 0u;) {
        const uint8_t d = base40_digit(body[i]);
        if (d == BASE40_INVALID) {
            memset(out, 0, ::m17::CALLSIGN_BYTES);
            return;
        }
        non_space |= d;
        // 6-byte big-endian multiply-add: out = out * 40 + d (zero 64-bit math on Cortex-M0).
        uint32_t carry = d;
        for (size_t j = ::m17::CALLSIGN_BYTES; j-- > 0u;) {
            carry += static_cast<uint32_t>(out[j]) * 40u;
            out[j] = static_cast<uint8_t>(carry);
            carry >>= 8;
        }
    }
    if (!non_space) return;  // reject all-space / blank input (out is already zero)
    if (is_hash) put_be24(out, get_be24(out) + ::m17::CALLSIGN_HASH_BASE_HI24);
}

// Decode 6 big-endian M17 v2.2.0 address bytes into a NUL-terminated string:
//   0xFFFFFFFFFFFF                  -> "@ALL"
//   0xEE6B28000001..0xF46108FFFFFF  -> "#<1..8 ch>" (hash address: subtract 40^9)
//   0x000000000001..0xEE6B27FFFFFF  -> "<1..9 ch>"  (standard Base-40 callsign)
//   0, 40^9 (blank '#'), or >= 40^9+40^8 (reserved) -> "?"
void decode_callsign(const uint8_t in[::m17::CALLSIGN_BYTES], char out[::m17::CALLSIGN_BUF_SIZE]) {
    uint8_t b[::m17::CALLSIGN_BYTES];
    memcpy(b, in, ::m17::CALLSIGN_BYTES);

    uint32_t hi24 = get_be24(b);
    const uint32_t lo24 = get_be24(b + 3);
    if ((hi24 & lo24) == 0xFFFFFFu) {
        memcpy(out, DEFAULT_DST_CALL, 5);
        return;
    }

    size_t n = 0;
    if (hi24 >= ::m17::CALLSIGN_HASH_BASE_HI24 && hi24 < ::m17::CALLSIGN_HASH_END_HI24) {
        hi24 -= ::m17::CALLSIGN_HASH_BASE_HI24;
        put_be24(b, hi24);
        out[n++] = '#';
    }
    // Reject zero, blank '#' (hi24 == lo24 == 0 after subtracting 40^9), and reserved (>= 40^9+40^8).
    if ((hi24 | lo24) == 0u || hi24 >= ::m17::CALLSIGN_HASH_BASE_HI24) {
        out[0] = '?';
        out[1] = '\0';
        return;
    }

    // Repeatedly divide the 6-byte big-endian value by 40; remainders yield characters LSB-first.
    while (n < ::m17::CALLSIGN_MAX_LEN) {
        uint32_t rem = 0;
        uint8_t non_zero = 0;
        for (size_t i = 0; i < ::m17::CALLSIGN_BYTES; i++) {
            rem = (rem << 8) | b[i];
            // Exact floor(rem / 40) for 0 <= rem < 10240 (40 * 256), avoiding __aeabi_uidiv.
            const uint32_t q = (rem * 6554u) >> 18;
            b[i] = static_cast<uint8_t>(q);
            non_zero |= b[i];
            rem -= q * 40u;
        }
        out[n++] = BASE40_CHARS[rem];
        if (!non_zero) break;
    }
    out[n] = '\0';
}

// Strict 7-bit printable ASCII (0x20..0x7E); maps NUL to space for META trailing-space trim.
char m17_printable(uint8_t c) {
    return (c == 0u) ? ' ' : ((c >= 0x20u && c <= 0x7Eu) ? static_cast<char>(c) : '?');
}

// M17 META Text Data helpers: control byte = (length_bitmap << 4) | block_bit.
// Valid length bitmaps are {1, 3, 7, 15} (1..4 blocks); block_bit is a single bit in {1, 2, 4, 8}.
constexpr bool is_valid_meta_ctrl(uint8_t total, uint8_t bit) {
    return total && !(total & (total + 1u)) && bit && !(bit & (bit - 1u)) && (bit & total);
}

constexpr size_t meta_bit_to_index(uint8_t bit) {
    return static_cast<size_t>((bit >> 1) - (bit >> 3));  // {1,2,4,8} -> {0,1,2,3}
}

constexpr size_t meta_mask_to_blocks(uint8_t total) {
    return 1u + static_cast<size_t>(((total + 1u) >> 2) - ((total + 1u) >> 4));  // {1,3,7,15} -> {1,2,3,4}
}

constexpr size_t BTN_TEXT_MAX = 17;

// Normalize a user/INI callsign in-place per M17 v2.2.0:
//   - Trim outer spaces and uppercase ASCII.
//   - When allow_dst_special is true (DST only): accept "@ALL" and a leading '#' hash prefix.
//   - Keep only Base-40 characters (clamped to CALLSIGN_MAX_LEN = 9 total), trimming spaces
//     adjacent to '#' or at the end; fall back if nothing remains.
void sanitize_callsign(std::string& s, const char* fallback, bool allow_dst_special) {
    size_t pos = 0;
    size_t end = s.size();
    for (char& c : s) c = ascii_upper(c);
    while (pos < end && s[pos] == ' ') pos++;
    while (end > pos && s[end - 1u] == ' ') end--;

    if (end - pos == 4u && memcmp(&s[pos], DEFAULT_DST_CALL, 4u) == 0) {
        s = allow_dst_special ? DEFAULT_DST_CALL : fallback;
        return;
    }

    // Copy optional leading '#' (DST only) plus up to CALLSIGN_MAX_LEN valid Base-40 chars.
    size_t w = 0;
    if (allow_dst_special && pos < end && s[pos] == '#') {
        s[w++] = '#';
        pos++;
    }
    const size_t body_start = w;
    for (; pos < end && w < ::m17::CALLSIGN_MAX_LEN; pos++) {
        const char c = s[pos];
        if (base40_digit(c) == BASE40_INVALID) continue;
        if (w == body_start && c == ' ') continue;  // skip spaces right after '#'
        s[w++] = c;
    }
    while (w > body_start && s[w - 1u] == ' ') w--;
    s.resize(w);
    if (w == body_start) s = fallback;
}

const char* rx_lsf_label(uint16_t type) {
    if (type & ::m17::TYPE_ENCR_MASK) return "RX ENC";
    if (!(type & ::m17::TYPE_STREAM_BIT)) return "RX PKT";
    return ((type & ::m17::TYPE_VOICE_MODE_MASK) == ::m17::TYPE_STREAM_VOICE_3200) ? "RX VOICE" : "RX STR";
}

// Normalize META text for UI/INI storage: keep strict 7-bit printable ASCII (0x20..0x7E) except
// '=' (breaks SettingsManager INI parsing), trim leading/trailing spaces (matching
// BoundSetting::parse()), and clamp to MAX_META_TEXT (52 bytes).
void sanitize_meta(std::string& s) {
    size_t w = 0;
    for (char c : s) {
        const uint8_t u = static_cast<uint8_t>(c);
        if (u >= 0x20u && u <= 0x7Eu && c != '=') {
            if (w == 0u && c == ' ') continue;
            s[w++] = c;
        }
    }
    if (w > ::m17::MAX_META_TEXT) w = ::m17::MAX_META_TEXT;
    while (w > 0u && s[w - 1u] == ' ') w--;
    s.resize(w);
}

inline size_t clamp_sn(int n, size_t cap) {
    return (n > 0) ? std::min(static_cast<size_t>(n), cap - 1u) : 0u;
}

void restart_baseband() {
    if (baseband::is_image_running()) {
        baseband::shutdown();
        chThdSleepMilliseconds(50);
    }
    baseband::run_image(portapack::spi_flash::image_tag_m17);
}

// Send M17ConfigureMessage directly from the app (matching fpv_rx/gps_tx) so baseband_api stays untouched.
// Passed by value so &msg is always in M0 SRAM (stack), never in M0 flash .rodata.
void send_m17_config(M17ConfigureMessage msg) {
    __asm__ volatile("" : "+m"(msg)::"memory");
    shared_memory.baseband_message = &msg;
    lpc43xx::creg::m0apptxevent::assert_event();
    uint32_t count = 200'000'000u;
    while (shared_memory.baseband_message && --count) {
    }
    if (shared_memory.baseband_message == &msg) shared_memory.baseband_message = nullptr;
}

}  // namespace

/* M17Console ************************************************************/

void M17Console::push(const char* text, bool active) {
    if (!text || !text[0]) return;
    uint8_t added = 0;
    while (*text) {
        if (count_ == ROWS) {
            if (++head_ >= ROWS) head_ = 0u;
        } else {
            count_++;
        }
        size_t dst_row = static_cast<size_t>(head_) + count_ - 1u;
        if (dst_row >= ROWS) dst_row -= ROWS;
        char* dst = lines_[dst_row];
        for (size_t i = 0; i < COLS; i++) dst[i] = *text ? *text++ : ' ';
        added++;
    }
    active_rows_ = active ? added : 0;
    set_dirty();
}

void M17Console::deactivate() {
    if (active_rows_) {
        active_rows_ = 0;
        set_dirty();
    }
}

void M17Console::paint(Painter& painter) {
    static constexpr int DIVIDER_H = 4;
    const auto r = screen_rect();
    const auto* theme = Theme::getInstance();
    const auto& s = *theme->fg_light;
    // 1 px horizontal divider separating the console from the button row above
    painter.fill_rectangle({r.left(), r.top(), r.width(), DIVIDER_H}, s.background);
    painter.fill_rectangle({r.left(), r.top() + 1, r.width(), 1}, theme->fg_dark->foreground);

    const int max_rows_i = (r.height() > DIVIDER_H)
                               ? static_cast<int>(static_cast<unsigned>(r.height() - DIVIDER_H) / UI_POS_HEIGHT(1))
                               : 0;
    const uint8_t max_rows = static_cast<uint8_t>(std::min<int>(max_rows_i, ROWS));
    const uint8_t vis = std::min<uint8_t>(count_, max_rows);
    const uint8_t start = static_cast<uint8_t>(count_ - vis);
    const uint8_t act_start = (active_rows_ < count_) ? static_cast<uint8_t>(count_ - active_rows_) : 0u;
    const int text_w = UI_POS_WIDTH(COLS);
    for (uint8_t row_idx = 0; row_idx < vis; row_idx++) {
        const uint8_t i = static_cast<uint8_t>(start + row_idx);
        const Color fg = (i >= act_start) ? Color::white() : s.foreground;
        size_t row = static_cast<size_t>(head_) + i;
        if (row >= ROWS) row -= ROWS;
        const int y = r.top() + DIVIDER_H + row_idx * UI_POS_HEIGHT(1);
        painter.draw_string({r.left(), y}, s.font, fg, s.background, {lines_[row], COLS});
    }
    if (r.width() > text_w && vis) {
        painter.fill_rectangle({r.left() + text_w, r.top() + DIVIDER_H, r.width() - text_w, vis * UI_POS_HEIGHT(1)},
                               s.background);
    }
    const int y_end = DIVIDER_H + static_cast<int>(vis) * UI_POS_HEIGHT(1);
    if (y_end < r.height()) {
        painter.fill_rectangle({r.left(), r.top() + y_end, r.width(), r.height() - y_end}, s.background);
    }
}

/* M17ConfigView *********************************************************/

void M17ConfigView::paint(Painter& painter) {
    static constexpr struct {
        uint8_t y;
        uint8_t len;
        char text[10];
    } ROW_LABELS[7] = {
        {static_cast<uint8_t>(UI_POS_Y(0) + 8), 9, "Src Call:"},
        {static_cast<uint8_t>(UI_POS_Y(2) + 6), 9, "Dst Call:"},
        {static_cast<uint8_t>(UI_POS_Y(4) + 4), 5, "Meta:"},
        {static_cast<uint8_t>(UI_POS_Y(6) - 2), 4, "CAN:"},
        {static_cast<uint8_t>(UI_POS_Y(9) + 4), 8, "TX Gain:"},
        {static_cast<uint8_t>(UI_POS_Y(11)), 9, "Mic Gain:"},
        {static_cast<uint8_t>(UI_POS_Y(12) + 8), 9, "RX Boost:"},
    };
    const auto r = screen_rect();
    const auto& s = *Theme::getInstance()->fg_light;
    painter.fill_rectangle(r, s.background);
    for (const auto& row : ROW_LABELS) {
        painter.draw_string({r.left() + UI_POS_X(1), r.top() + row.y}, s.font, s.foreground, s.background,
                            {row.text, row.len});
    }
}

const M17ConfigView::TextBind M17ConfigView::BINDS[3] = {
    {&M17ConfigView::button_src, &M17Settings::my_call, DEFAULT_SRC_CALL, ::m17::CALLSIGN_MAX_LEN, FieldKind::SrcCall},
    {&M17ConfigView::button_dst, &M17Settings::dst_call, DEFAULT_DST_CALL, ::m17::CALLSIGN_MAX_LEN, FieldKind::DstCall},
    {&M17ConfigView::button_meta, &M17Settings::meta, nullptr, ::m17::MAX_META_TEXT, FieldKind::Meta},
};

void M17ConfigView::apply_text_field(size_t idx) {
    const auto& b = BINDS[idx];
    auto& s = draft_text_[idx];
    if (b.kind == FieldKind::Meta) {
        sanitize_meta(s);
    } else {
        sanitize_callsign(s, b.fallback, b.kind == FieldKind::DstCall);
    }
    if (s.size() <= BTN_TEXT_MAX) {
        (this->*b.btn).set_text(s);
    } else {
        std::string label;
        label = s;
        label.resize(BTN_TEXT_MAX);
        (this->*b.btn).set_text(label);
    }
}

void M17ConfigView::on_button(Button& btn) {
    for (size_t i = 0; i < std::size(BINDS); i++) {
        if (&btn == &(this->*BINDS[i].btn)) {
            const auto& kb = BINDS[i];
            edit_buf_ = draft_text_[i];
            text_prompt(nav_, edit_buf_, kb.max_len, ENTER_KEYBOARD_MODE_ALPHA,
                        [this, i](std::string& s) {
                            draft_text_[i] = s;
                            apply_text_field(i);
                        });
            return;
        }
    }
    if (&btn == &button_save) {
        for (size_t i = 0; i < std::size(BINDS); i++) settings_.*BINDS[i].dst = draft_text_[i];
        settings_.can = static_cast<uint8_t>(field_can.value());
        settings_.tx_gain = static_cast<uint8_t>(field_tx_gain.value());
        if (check_tx_amp.focusable()) settings_.tx_amp = check_tx_amp.value();
        settings_.mic_gain_x10 = static_cast<uint8_t>(options_mic_gain.selected_index_value());
        settings_.rx_boost = static_cast<uint8_t>(options_rx_boost.selected_index_value());
        settings_.filter_dst = check_filter_dst.value();
        nav_.pop();
    }
}

M17ConfigView::M17ConfigView(NavigationView& nav, M17Settings& settings)
    : nav_{nav}, settings_{settings} {
    add_children({&button_src, &button_dst, &button_meta, &field_can,
                  &check_filter_dst, &field_tx_gain, &check_tx_amp, &options_mic_gain, &options_rx_boost, &button_save});

    for (size_t i = 0; i < std::size(BINDS); i++) {
        draft_text_[i] = settings_.*BINDS[i].dst;
        apply_text_field(i);
    }

    for (Button* b : {&button_src, &button_dst, &button_meta, &button_save}) {
        b->on_select = [this](Button& btn) { on_button(btn); };
    }

    field_can.set_value(settings_.can);
    // Respect the global Settings -> Radio TX gain cap and TX amp disable enforced by transmitter_model
    const uint8_t max_tx_gain = std::min<uint8_t>(47u, persistent_memory::config_tx_gain_max_db());
    field_tx_gain.set_range(0, max_tx_gain);
    field_tx_gain.set_value(std::min(settings_.tx_gain, max_tx_gain));
    const bool tx_amp_disabled =
        persistent_memory::config_tx_amp_disabled() || persistent_memory::config_tx_disabled();
    check_tx_amp.set_value(!tx_amp_disabled && settings_.tx_amp);
    if (tx_amp_disabled) {
        check_tx_amp.set_focusable(false);
        check_tx_amp.set_style(Theme::getInstance()->fg_dark);
        check_tx_amp.on_select = [](Checkbox& cb, bool v) {
            if (v) cb.set_value(false);
        };
    }
    options_mic_gain.set_by_value(settings_.mic_gain_x10);
    options_rx_boost.set_by_value(settings_.rx_boost);
    check_filter_dst.set_value(settings_.filter_dst);
}

/* M17View ***************************************************************/

void M17View::on_button(Button& btn) {
    // Ignore button events if this view is no longer active (e.g., modal pushed) or busy in TX.
    if (!parent() || radio_mode_ != RadioMode::Rx) return;

    if (&btn == &button_ptt || &btn == &button_sms) {
        if (persistent_memory::config_tx_disabled()) {
            nav_.display_modal("Error", "RF transmit disabled.");
            return;
        }
        if (&btn == &button_ptt) {
            start_tx();
        } else {
            sms_draft_.clear();
            text_prompt(nav_, sms_draft_, ::m17::MAX_SMS_TEXT, ENTER_KEYBOARD_MODE_ALPHA, [this](std::string& s) {
                if (!s.empty()) nav_.set_on_pop([this]() { start_tx(&sms_draft_); });
            });
        }
    } else if (&btn == &button_cfg) {
        nav_.push<M17ConfigView>(cfg_);
        nav_.set_on_pop([this]() {
            sanitize_settings();
            apply_rx_config(false);
            update_info_bar();
        });
    }
}

void M17View::on_message(const Message& msg) {
    if (msg.id == Message::ID::M17RxEvent) {
        on_m17_event(static_cast<const M17RxEventMessage&>(msg));
    } else if (msg.id == Message::ID::TXProgress) {
        if (static_cast<const TXProgressMessage&>(msg).done && radio_mode_ != RadioMode::Rx) start_rx();
    } else if (msg.id == Message::ID::DisplayFrameSync) {
        on_frame_sync();
    }
}

M17View::M17View(NavigationView& nav)
    : nav_{nav} {
    add_children({&field_frequency, &field_rf_amp, &field_lna, &field_vga, &rssi, &audio, &field_volume,
                  &text_status, &text_info, &button_ptt, &button_sms, &button_cfg, &console});

    field_frequency.set_step(FREQ_STEP_HZ);

    initial_switch_config_ = get_switches_repeat_config();
    auto sw_cfg = initial_switch_config_;
    // Disable Select auto-repeat so holding Select acts as momentary PTT
    sw_cfg[static_cast<size_t>(Switch::Sel)] = false;
    set_switches_repeat_config(sw_cfg);

    for (Button* b : {&button_ptt, &button_sms, &button_cfg}) {
        b->on_select = [this](Button& btn) { on_button(btn); };
    }

    if (!settings_.loaded()) {
        field_lna.set_value(24);
        field_vga.set_value(20);
    }

    sanitize_settings();
    start_rx();
}

M17View::~M17View() {
    set_switches_repeat_config(initial_switch_config_);
    audio::input::stop();
    audio::output::stop();
    transmitter_model.disable();
    receiver_model.disable();
    baseband::shutdown();
}

void M17View::focus() {
    button_ptt.focus();
}

void M17View::sanitize_settings() {
    sanitize_callsign(cfg_.my_call, DEFAULT_SRC_CALL, false);
    sanitize_callsign(cfg_.dst_call, DEFAULT_DST_CALL, true);
    sanitize_meta(cfg_.meta);
    cfg_.can = std::min<uint8_t>(cfg_.can, 15u);
    cfg_.tx_gain = std::min<uint8_t>(cfg_.tx_gain, 47u);
    // Snap to nearest 0.5x step (5, 10, 15, 20)
    const uint8_t mg = cfg_.mic_gain_x10;
    cfg_.mic_gain_x10 = (mg >= 18u) ? 20u : ((mg >= 13u) ? 15u : ((mg >= 8u) ? 10u : 5u));
    // Snap to nearest power-of-2 step (1, 2, 4, 8)
    const uint8_t rb = cfg_.rx_boost;
    cfg_.rx_boost = (rb >= 6u) ? 8u : ((rb >= 3u) ? 4u : ((rb >= 2u) ? 2u : 1u));
}

void M17View::set_status(const char* state, const char* src, const char* dst, const Style* style, bool log) {
    char buf[32];
    const size_t n = clamp_sn(snprintf(buf, sizeof(buf), "%-9s%s>%s", state, src, dst), sizeof(buf));
    text_status.set_style(style);
    text_status.set({buf, n});
    if (log) console.push(buf, true);
}

void M17View::update_info_bar() {
    char buf[40];
    const uint8_t tx_gain = std::min(cfg_.tx_gain, persistent_memory::config_tx_gain_max_db());
    const size_t n = clamp_sn(snprintf(buf, sizeof(buf), "%s>%s CAN:%u TX:%udB",
                                       cfg_.my_call.c_str(), cfg_.dst_call.c_str(), cfg_.can, tx_gain),
                              sizeof(buf));
    text_info.set({buf, n});
}

void M17View::apply_rx_config(bool force_rx) {
    uint8_t cur_call[::m17::CALLSIGN_BYTES];
    encode_callsign(cfg_.my_call.c_str(), cur_call);
    const bool filter_changed =
        force_rx || (cfg_.filter_dst != applied_filter_) ||
        (cfg_.filter_dst && memcmp(cur_call, applied_call_, ::m17::CALLSIGN_BYTES) != 0);
    if (filter_changed && !force_rx) {
        start_rx();
        return;
    }
    if (!filter_changed && cfg_.rx_boost == applied_rx_boost_) return;

    applied_rx_boost_ = cfg_.rx_boost;
    const uint8_t boost_shift = static_cast<uint8_t>((applied_rx_boost_ >= 8u) ? 3u : (applied_rx_boost_ >> 1));
    if (filter_changed) {
        memcpy(applied_call_, cur_call, ::m17::CALLSIGN_BYTES);
        applied_filter_ = cfg_.filter_dst;
        memcpy(shared_memory.bb_data.data, applied_call_, ::m17::CALLSIGN_BYTES);
    }
    send_m17_config(M17ConfigureMessage{
        filter_changed ? M17ConfigureMessage::Mode::Rx : M17ConfigureMessage::Mode::RxBoost,
        0, 0, 0, static_cast<uint8_t>(applied_filter_), boost_shift});
}

void M17View::start_rx() {
    if (radio_mode_ != RadioMode::Rx) {
        audio::input::stop();
        transmitter_model.disable();
    } else {
        audio::output::stop();
        receiver_model.disable();
    }
    restart_baseband();
    apply_rx_config();

    receiver_model.set_modulation(ReceiverModel::Mode::Capture);
    receiver_model.set_sampling_rate(RF_FS);
    receiver_model.set_baseband_bandwidth(RF_BW);
    receiver_model.enable();

    audio::set_rate(audio::Rate::Hz_24000);
    audio::output::start();
    receiver_model.set_headphone_volume(receiver_model.headphone_volume());  // WM8731 volume latch after unmute

    radio_mode_ = RadioMode::Rx;
    set_rx_idle();
    update_info_bar();
}

void M17View::set_rx_idle() {
    flush_unlogged_voice();
    memset(&rx_, 0, sizeof(rx_));
    rx_.meta_last_len = META_UNLOGGED;
    console.deactivate();
    text_status.set_style(nullptr);
    text_status.set({"RX IDLE", 7});
}

void M17View::log_rx_voice(size_t meta_len) {
    rx_.meta_last_len = static_cast<uint8_t>(meta_len);
    memcpy(rx_.meta_last, rx_.meta, meta_len);

    char buf[96];
    const char* label = rx_lsf_label(::m17::lsf_type(rx_.hdr));
    snprintf(buf, sizeof(buf), meta_len ? "%s %s>%s (%.*s)" : "%s %s>%s",
             label, rx_.src, rx_.dst, static_cast<int>(meta_len), rx_.meta);
    console.push(buf, true);
}

__attribute__((noinline)) void M17View::log_sms(
    const char* prefix,
    const char* src,
    const char* dst,
    const uint8_t* text,
    size_t max_len,
    bool active) {
    char buf[240];
    const size_t hdr = clamp_sn(snprintf(buf, sizeof(buf), "%s %s>%s: ", prefix, src, dst), sizeof(buf));
    const size_t lim = std::min(max_len, sizeof(buf) - 1u - hdr);
    size_t n = 0;
    while (n < lim && text[n]) {
        buf[hdr + n] = m17_printable(text[n]);
        n++;
    }
    buf[hdr + n] = '\0';
    console.push(buf, active);
}

void M17View::flush_unlogged_voice() {
    if (rx_.voice_active && rx_.meta_last_len == META_UNLOGGED) log_rx_voice(0);
}

void M17View::handle_rx_meta(const uint8_t lsf[::m17::LSF_BYTES]) {
    const uint8_t ctrl = lsf[::m17::LSF_HEADER_BYTES];
    const uint8_t total = ctrl >> 4;
    const uint8_t bit = ctrl & 0x0Fu;
    if ((::m17::lsf_type(lsf) & ::m17::TYPE_META_MODE_MASK) != ::m17::TYPE_STREAM_BIT || !is_valid_meta_ctrl(total, bit)) {
        if (rx_.meta_last_len == META_UNLOGGED) log_rx_voice(0);
        return;
    }

    if (total != rx_.meta_total) {
        rx_.meta_total = total;
        rx_.meta_got = 0;
    }

    const size_t off = meta_bit_to_index(bit) * ::m17::META_BLOCK_TEXT;
    for (size_t i = 0; i < ::m17::META_BLOCK_TEXT; i++) rx_.meta[off + i] = m17_printable(lsf[::m17::LSF_HEADER_BYTES + 1u + i]);
    rx_.meta_got |= bit;

    if (rx_.meta_got == rx_.meta_total) {
        rx_.meta_got = 0;
        const auto end = std::string_view{rx_.meta, meta_mask_to_blocks(total) * ::m17::META_BLOCK_TEXT}.find_last_not_of(' ');
        const size_t len = (end == std::string_view::npos) ? 0u : (end + 1u);
        if (rx_.meta_last_len == META_UNLOGGED ||
            (len && (len != rx_.meta_last_len || memcmp(rx_.meta, rx_.meta_last, len) != 0))) {
            log_rx_voice(len);
        }
    }
}

void M17View::start_tx(const std::string* sms) {
    if (persistent_memory::config_tx_disabled()) return;

    flush_unlogged_voice();
    rx_.voice_active = false;
    const bool is_voice = (sms == nullptr);
    radio_mode_ = is_voice ? RadioMode::TxVoice : RadioMode::TxSms;
    set_status(is_voice ? "TX VOICE" : "TX SMS",
               cfg_.my_call.c_str(), cfg_.dst_call.c_str(), Theme::getInstance()->fg_red, is_voice);
    update_info_bar();

    audio::output::stop();
    receiver_model.disable();
    restart_baseband();

    uint8_t* lsf = shared_memory.bb_data.data;
    memset(lsf, 0, ::m17::LSF_BYTES);
    encode_callsign(cfg_.dst_call.c_str(), &lsf[0]);
    encode_callsign(cfg_.my_call.c_str(), &lsf[::m17::CALLSIGN_BYTES]);
    const uint16_t type = static_cast<uint16_t>(
        (is_voice ? ::m17::TYPE_STREAM_VOICE_3200 : ::m17::TYPE_PACKET_DATA) |
        ((static_cast<uint16_t>(cfg_.can) & 0x0Fu) << ::m17::TYPE_CAN_SHIFT));
    lsf[12] = static_cast<uint8_t>(type >> 8);
    lsf[13] = static_cast<uint8_t>(type & 0xFFu);

    uint8_t* body = &lsf[::m17::LSF_BYTES];
    uint16_t body_len = 0;
    uint8_t mic_shift = 0;
    if (is_voice) {
        body_len = static_cast<uint16_t>(std::min(cfg_.meta.size(), ::m17::MAX_META_TEXT));
        memcpy(body, cfg_.meta.data(), body_len);
        audio::set_rate(audio::Rate::Hz_24000);
        // AK4951 mode 10: +18 dB preamp, -9 dB ALC, 6 kHz LPF; WM8731 mode 3: boost off + 2x digital shift
        mic_shift = (audio::debug::codec_name()[0] == 'W') ? 1u : 0u;
        audio::input::start(mic_shift ? 3 : 10, false);
    } else {
        const size_t n = std::min(sms->size(), ::m17::MAX_SMS_TEXT);
        body[0] = ::m17::PROTO_SMS;
        memcpy(&body[1], sms->data(), n);
        body[1u + n] = 0x00;
        body_len = static_cast<uint16_t>(1u + n + 1u);
    }

    transmitter_model.set_target_frequency(receiver_model.target_frequency());
    transmitter_model.set_sampling_rate(RF_FS);
    transmitter_model.set_baseband_bandwidth(RF_BW);
    transmitter_model.set_rf_amp(cfg_.tx_amp);
    transmitter_model.set_tx_gain(cfg_.tx_gain);
    transmitter_model.enable();

    if (is_voice) {
        portapack::pin_i2s0_rx_sda.mode(3);  // Restore I2S RX pin mux after CPLD TX setup
    } else {
        chThdSleepMilliseconds(SMS_SETTLE_MS);
        tx_deadline_ = chTimeNow() + MS2ST(TX_SMS_TIMEOUT_MS);
    }

    send_m17_config(M17ConfigureMessage{
        is_voice ? M17ConfigureMessage::Mode::TxVoice : M17ConfigureMessage::Mode::TxPacket,
        body_len, cfg_.mic_gain_x10, mic_shift});

    if (!is_voice) {
        log_sms("TX SMS", cfg_.my_call.c_str(), cfg_.dst_call.c_str(),
                reinterpret_cast<const uint8_t*>(sms->data()),
                std::min(sms->size(), ::m17::MAX_SMS_TEXT), true);
    }
}

void M17View::stop_tx_voice() {
    if (radio_mode_ != RadioMode::TxVoice) return;
    radio_mode_ = RadioMode::TxVoiceStopping;
    send_m17_config(M17ConfigureMessage{M17ConfigureMessage::Mode::TxStop});
    tx_deadline_ = chTimeNow() + MS2ST(TX_VOICE_STOP_TIMEOUT_MS);
}

void M17View::on_rx_lsf(const M17RxEventMessage& msg) {
    const bool is_str = ::m17::lsf_is_stream(msg.lsf);
    const bool from_lich = (msg.flags & M17RxEventMessage::FLAG_LICH) != 0;
    const bool new_header = memcmp(msg.lsf, rx_.hdr, ::m17::LSF_HEADER_BYTES) != 0;
    // LICH refreshes with an unchanged DST/SRC/TYPE only carry rotating META blocks: keep the
    // active voice session intact and pass straight to handle_rx_meta().
    if (!is_str || !rx_.voice_active || !from_lich || new_header) {
        const bool was_voice = rx_.voice_active;
        flush_unlogged_voice();
        memcpy(rx_.hdr, msg.lsf, ::m17::LSF_HEADER_BYTES);
        decode_callsign(&msg.lsf[0], rx_.dst);
        decode_callsign(&msg.lsf[::m17::CALLSIGN_BYTES], rx_.src);
        rx_.voice_active = is_str;
        rx_.meta_last_len = META_UNLOGGED;
        rx_.meta_total = 0;
        rx_.meta_got = 0;
        set_status(rx_lsf_label(::m17::lsf_type(msg.lsf)), rx_.src, rx_.dst, Theme::getInstance()->fg_green);
        if (was_voice) update_info_bar();
        if (!is_str) console.deactivate();
    }
    if (is_str) handle_rx_meta(msg.lsf);
}

void M17View::on_rx_packet(const M17RxEventMessage& msg) {
    const bool had_voice = rx_.voice_active;
    if (had_voice) {
        // An LSF-less packet interrupted an un-terminated voice call: clear stale voice callsigns
        // so this packet logs "?/?" and does not inherit the voice stream's encryption bits.
        flush_unlogged_voice();
        rx_.src[0] = '\0';
        rx_.dst[0] = '\0';
    }
    const bool crc_ok = (msg.flags & M17RxEventMessage::FLAG_CRC_OK) != 0;
    const bool encr = rx_.src[0] && ((::m17::lsf_type(rx_.hdr) & ::m17::TYPE_ENCR_MASK) != 0u);
    if (crc_ok && !encr && msg.packet.len > SMS_FRAMING_BYTES && msg.packet.data[0] == ::m17::PROTO_SMS) {
        log_sms("RX SMS", rx_.src[0] ? rx_.src : "?", rx_.dst[0] ? rx_.dst : "?",
                &msg.packet.data[1], msg.packet.len - SMS_FRAMING_BYTES, false);
    }
    set_rx_idle();
    if (had_voice) update_info_bar();
}

void M17View::on_m17_event(const M17RxEventMessage& msg) {
    if (radio_mode_ != RadioMode::Rx) return;

    if (msg.kind == M17RxEventMessage::Kind::Lsf) {
        on_rx_lsf(msg);
    } else if (msg.kind == M17RxEventMessage::Kind::StreamStatus) {
        if (!rx_.voice_active) return;
        char buf[24];
        const size_t n = clamp_sn(snprintf(buf, sizeof(buf), "CAN:%u FN:%u", ::m17::lsf_can(rx_.hdr), msg.frame_number),
                                  sizeof(buf));
        text_info.set({buf, n});
    } else if (msg.kind == M17RxEventMessage::Kind::Packet) {
        on_rx_packet(msg);
    } else if (msg.kind == M17RxEventMessage::Kind::EndOfTx) {
        set_rx_idle();
        update_info_bar();
    }
}

void M17View::on_frame_sync() {
    if (radio_mode_ == RadioMode::TxVoice) {
        // Stealth Mode sleeps the display during TX, suppressing Button::on_touch(End);
        // pushing a modal over M17View also drops touch capture and detaches this view.
        const bool detached = !parent();
        if (button_ptt.highlighted() &&
            (detached || (persistent_memory::stealth_mode() && !get_touch_frame().touch))) {
            button_ptt.set_highlighted(false);
            button_ptt.set_dirty();
        }
        if (detached || (!button_ptt.highlighted() && !get_switches_pressed()[static_cast<size_t>(Switch::Sel)])) {
            stop_tx_voice();
        }
    } else if (radio_mode_ == RadioMode::TxVoiceStopping || radio_mode_ == RadioMode::TxSms) {
        if (static_cast<int32_t>(chTimeNow() - tx_deadline_) >= 0) {
            start_rx();
        }
    }
}

}  // namespace ui::external_app::m17
