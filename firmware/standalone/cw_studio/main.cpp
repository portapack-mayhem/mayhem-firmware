// SPDX-License-Identifier: GPL-2.0-or-later
#include "wave.hpp"
#include "display.hpp"
#include "lpc43xx_m0.h"

namespace {
using namespace cw;
enum class Page { Home,
                  Book,
                  Timing,
                  Drill,
                  Fist,
                  Phrases,
                  Wave };
const char* const pages[] = {"CW Studio", "Codebook", "Timing lab", "Copy drill", "Fist coach", "QSO phrases", "WAV practice"};
constexpr uint16_t ink = 0xefff, muted = 0x9d78, paper = 0x0863, panel = 0x11c9, accent = 0x6718, hot = 0xfcc9;
const standalone_application_api_t* api;
Page page = Page::Home;
int focus = 0, pressed = -1, letter = 0, phrase = 0;
char one[2] = {'A', 0};
Timing speed;
FrameClock clock_source;
Drill drill;
WaveExport wave;
uint32_t micros = 0, frame = 0, remaining_us = 0;
Sequence player;
bool playing = false, lamp = false, first_frame = true;
bool key_down = false, physical_key = false;
bool waiting_release = false, select_opens_page = false, app_focused = true;
uint32_t release_at = 0;
uint32_t down_at = 0, up_at = 0, held_ms = 0;
char marks[9]{}, decoded = ' ';
unsigned mark_count = 0;
bool overflow = false;
int layout_x = 0, layout_y = 0;
Display display;
bool requested_paint = false, force_paint = true;
int wrap(int v, int n) {
    const int r = v % n;
    return r < 0 ? r + n : r;
}
int clamp(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
void rect(Box b, uint16_t color) {
    display.add(b, color, color);
}
void text(int x, int y, const char* t, uint16_t fg = ink, uint16_t bg = paper) {
    unsigned length = 0;
    while (t[length] && x + int(length + 1) * 8 <= 240) ++length;
    display.add({x, y, int(length * 8), 16}, fg, bg, t);
}
void number(int x, int y, unsigned n, uint16_t color = ink) {
    char buf[12];
    char* p = buf + sizeof(buf);
    *--p = 0;
    do {
        *--p = char('0' + n % 10);
        n /= 10;
    } while (n);
    text(x, y, p, color);
}
void refresh() {
    requested_paint = true;
    api->set_dirty();
}
int count() {
    switch (page) {
        case Page::Home:
            return 6;
        case Page::Book:
        case Page::Timing:
            return 4;
        case Page::Drill:
            return 5;
        case Page::Fist:
            return 2;
        case Page::Phrases:
        case Page::Wave:
            return 3;
    }
    return 0;
}
Box box(int i) {
    if (i < 0) return {8, 18, 224, 32};
    if (page == Page::Home) return {8, 52 + 40 * i, 224, 33};
    if (page == Page::Fist) return i == 0 ? Box{10, 218, 220, 49} : Box{10, 274, 220, 30};
    if (page == Page::Drill) return i < 3 ? Box{8 + 75 * i, 220, 72, 34} : Box{8 + 114 * (i - 3), 266, 109, 34};
    return {8 + 114 * (i % 2), 218 + 45 * (i / 2), 109, 36};
}
bool move_focus(ui::KeyEvent key) {
    const auto from = box(focus);
    const bool horizontal = key == ui::KeyEvent::Left || key == ui::KeyEvent::Right;
    int best = focus, best_distance = 0x7fffffff;
    for (int i = page == Page::Home ? 0 : -1; i < count(); ++i) {
        const auto to = box(i);
        int gap;
        switch (key) {
            case ui::KeyEvent::Left:
                gap = from.x - to.x - to.w;
                break;
            case ui::KeyEvent::Right:
                gap = to.x - from.x - from.w;
                break;
            case ui::KeyEvent::Up:
                gap = from.y - to.y - to.h;
                break;
            default:
                gap = to.y - from.y - from.h;
                break;
        }
        if (gap < 0) continue;
        const int offset = horizontal ? (from.y + from.h / 2 - to.y - to.h / 2) : (from.x + from.w / 2 - to.x - to.w / 2);
        const int distance = gap * gap + offset * offset;
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
        }
    }
    if (best == focus && key == ui::KeyEvent::Up) {
        // Mayhem may invoke the mirror a second time while transferring focus.
        // Keep yielding all keys until the host calls on_focus on re-entry.
        app_focused = false;
        refresh();
        return false;
    }
    if (best != focus) {
        focus = best;
        refresh();
    }
    return true;
}
bool inside(Box b, int x, int y) {
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}
void stop() {
    if (lamp && api) api->fill_rectangle(layout_x + 12, layout_y + 178, 216, 20, panel);
    playing = false;
    lamp = false;
    remaining_us = 0;
}
void start(const char* word) {
    stop();
    player.reset(word);
    playing = true;
    // Let the user move their eyes from the button before the first dit.
    remaining_us = 500000;
    refresh();
}
void advance_player(uint32_t delta) {
    if (!playing) return;
    const bool old = lamp;
    while (playing && delta >= remaining_us) {
        delta -= remaining_us;
        Span s;
        if (player.next(speed, s)) {
            remaining_us = s.us;
            lamp = s.mark;
        } else {
            stop();
            if (page == Page::Drill) drill.heard = true;
            refresh();
        }
    }
    if (playing) remaining_us -= delta;
    if (old != lamp) api->fill_rectangle(layout_x + 12, layout_y + 178, 216, 20, lamp ? hot : panel);
}
void reset_fist() {
    key_down = physical_key = overflow = false;
    held_ms = mark_count = 0;
    decoded = ' ';
    marks[0] = 0;
}
void finish_letter() {
    if (!mark_count && !overflow) return;
    decoded = '?';
    for (int i = 0; !overflow && i < glyph_count; ++i) {
        uint16_t b = alphabet[i].bits;
        if (unsigned(elements(b)) != mark_count) continue;
        unsigned j = 0;
        while (j < mark_count && (marks[j] == '-') == dash(b, j)) ++j;
        if (j == mark_count) {
            decoded = alphabet[i].symbol;
            break;
        }
    }
    refresh();
}
void key_start(bool physical) {
    if (key_down) return;
    if (decoded != ' ') {
        mark_count = 0;
        marks[0] = 0;
        overflow = false;
        decoded = ' ';
    }
    key_down = true;
    held_ms = 0;
    physical_key = physical;
    waiting_release = false;
    down_at = micros;
    refresh();
}
void key_end(uint32_t released_at) {
    if (!key_down) return;
    key_down = false;
    physical_key = false;
    up_at = released_at;
    const uint32_t duration = released_at - down_at;
    held_ms = (duration + 500) / 1000;
    if (mark_count < sizeof(marks) - 1) {
        marks[mark_count++] = duration < 2 * speed.dot_us() ? '.' : '-';
        marks[mark_count] = 0;
    } else {
        overflow = true;
    }
    refresh();
}
void open(Page next) {
    stop();
    wave.cancel();
    key_down = physical_key = false;
    pressed = -1;
    page = next;
    focus = 0;
    if (page == Page::Drill) drill.start(frame);
    if (page == Page::Fist) reset_fist();
    refresh();
}
void activate(int i) {
    switch (page) {
        case Page::Home:
            open(static_cast<Page>(i + 1));
            break;
        case Page::Book:
            if (i == 2) {
                one[0] = alphabet[letter].symbol;
                start(one);
            } else {
                stop();
                if (i == 3)
                    letter = letter < 26 ? 26 : (letter < 36 ? 36 : 0);
                else
                    letter = wrap(letter + (i == 0 ? -1 : 1), glyph_count);
            }
            break;
        case Page::Timing:
            if (i < 2) {
                speed.character = clamp(speed.character + (i == 0 ? -1 : 1), 8, 30);
                if (speed.effective > speed.character) speed.effective = speed.character;
            } else
                speed.effective = clamp(speed.effective + (i == 2 ? -1 : 1), 5, speed.character);
            break;
        case Page::Drill:
            if (i < 3) {
                if (!playing) drill.grade(i);
            } else if (i == 3)
                start(drill_words[drill.choice[drill.answer]]);
            else if (drill.picked >= 0) {
                stop();
                drill.next();
            }
            break;
        case Page::Fist:
            if (i == 1) reset_fist();
            break;
        case Page::Phrases:
        case Page::Wave:
            if (i < 2 && !wave.active()) {
                stop();
                phrase = wrap(phrase + (i == 0 ? -1 : 1), phrase_count);
                wave.status = ExportStatus::Idle;
            }
            if (i == 2) {
                if (page == Page::Phrases)
                    start(phrases[phrase].text);
                else if (wave.active())
                    wave.cancel();
                else
                    wave.start(*api, phrases[phrase].text, speed);
            }
            break;
    }
    refresh();
}

const char* label(int i) {
    static const char* const book[] = {"Prev", "Next", "Flash", "Group"};
    static const char* const timing[] = {"Char -", "Char +", "Eff -", "Eff +"};
    if (page == Page::Home) return pages[i + 1];
    if (page == Page::Book) return book[i];
    if (page == Page::Timing) return timing[i];
    if (page == Page::Drill) return i < 3 ? drill_words[drill.choice[i]] : (i == 3 ? "Play/replay" : "Next round");
    if (page == Page::Fist) return i == 0 ? "Hold key" : "Clear";
    return i < 2 ? (i == 0 ? "Prev" : "Next") : (page == Page::Phrases ? "Flash" : (wave.active() ? "Cancel" : "Write WAV"));
}
void draw_button(int i) {
    Box b = box(i);
    uint16_t bg = panel;
    if (page == Page::Drill && i < 3 && drill.picked >= 0) {
        if (unsigned(i) == drill.answer)
            bg = 0x32c9;
        else if (i == drill.picked)
            bg = 0x9028;
    }
    rect(b, bg);
    rect({b.x, b.y, 3, b.h}, app_focused && i == focus ? accent : bg);
    text(b.x + 8, b.y + (b.h - 16) / 2, label(i), ink, bg);
}
void show_code(uint16_t bits) {
    char signs[10]{};
    int x = 12;
    for (int i = 0; i < elements(bits); ++i) {
        const bool long_mark = dash(bits, i);
        signs[i] = long_mark ? '-' : '.';
        rect({x, 115, long_mark ? 26 : 9, 11}, accent);
        x += long_mark ? 33 : 16;
    }
    text(12, 140, signs);
}
void paint() {
    if (!api) return;
    if (page != Page::Home) {
        rect({8, 18, 224, 32}, panel);
        rect({8, 18, 3, 32}, app_focused && focus < 0 ? accent : panel);
        text(16, 26, pages[int(page)], accent, panel);
        text(214, 26, "v", ink, panel);
    } else
        text(10, 24, "CW Studio", accent);
    switch (page) {
        case Page::Home:
            text(10, 299, "Touch or dial + SELECT", muted);
            break;
        case Page::Book: {
            char s[] = {alphabet[letter].symbol, 0};
            text(12, 62, letter < 26 ? "Letter" : (letter < 36 ? "Digit" : "Punctuation"), muted);
            text(12, 85, s, hot);
            show_code(alphabet[letter].bits);
            rect({12, 178, 216, 20}, lamp ? hot : panel);
            break;
        }
        case Page::Timing:
            text(12, 62, "Character WPM");
            number(164, 62, speed.character, accent);
            text(12, 85, "Effective WPM");
            number(164, 85, speed.effective, accent);
            text(12, 117, "Dot / dash ms", muted);
            number(149, 117, (speed.dot_us() + 500) / 1000);
            number(189, 117, (3 * speed.dot_us() + 500) / 1000);
            text(12, 143, "Letter gap ms", muted);
            number(164, 143, (3 * speed.space_us() + 500) / 1000);
            text(12, 167, "Word gap ms", muted);
            number(164, 167, (7 * speed.space_us() + 500) / 1000);
            break;
        case Page::Drill:
            text(12, 62, "Watch the lamp. Pick one.", muted);
            text(12, 94, "Correct");
            number(84, 94, drill.correct);
            text(124, 94, "Tried");
            number(185, 94, drill.attempts);
            if (drill.picked >= 0) {
                text(12, 128, drill.picked == int(drill.answer) ? "Correct" : "Answer:", accent);
                text(112, 128, drill_words[drill.choice[drill.answer]], hot);
            } else
                text(12, 128, playing ? "Playing..." : (drill.heard ? "Select your answer" : "Press Play / replay"), accent);
            rect({12, 178, 216, 20}, lamp ? hot : panel);
            break;
        case Page::Fist: {
            text(12, 60, "Hold for dot or dash", muted);
            text(12, 83, "Target ms:");
            number(108, 83, (speed.dot_us() + 500) / 1000);
            number(168, 83, (3 * speed.dot_us() + 500) / 1000);
            text(12, 107, key_down ? "Holding ms" : "Last hold ms");
            number(155, 107, held_ms, accent);
            text(12, 136, overflow ? "Too many marks" : marks, hot);
            char s[] = {decoded, 0};
            text(12, 164, "Decoded:");
            text(102, 164, s, accent);
            int w = int(held_ms < 600 ? held_ms * 210 / 600 : 210);
            rect({12, 191, 211, 8}, panel);
            if (w) rect({12, 191, w, 8}, accent);
            for (unsigned k : {1u, 3u}) {
                int x = int(k * speed.dot_us() * 210 / 600000);
                rect({12 + x, 187, 2, 15}, hot);
            }
            if (mark_count && !key_down) {
                unsigned target = (marks[mark_count - 1] == '-' ? 3u : 1u) * speed.dot_us() / 1000;
                // Ignore one display frame of measurement uncertainty plus 10% tolerance.
                unsigned tolerance = 17 + target / 10;
                const char* feedback = held_ms + tolerance < target ? "Short" : (held_ms > target + tolerance ? "Long" : "On time");
                text(144, 164, feedback, muted);
            }
            if (key_down) text(173, 136, "DOWN", hot);
            break;
        }
        case Page::Phrases:
        case Page::Wave:
            text(12, 62, phrases[phrase].text, accent);
            text(12, 89, phrases[phrase].meaning, muted);
            if (page == Page::Phrases) {
                text(12, 135, "Flash at Timing lab speed");
                rect({12, 178, 216, 20}, lamp ? hot : panel);
            } else {
                text(12, 117, "600 Hz / 8000 Hz mono");
                const char* status = "Save to SD card root";
                switch (wave.status) {
                    case ExportStatus::FindName:
                        status = "Finding unused name";
                        break;
                    case ExportStatus::Writing:
                        status = "Writing";
                        break;
                    case ExportStatus::Saved:
                        status = "Saved";
                        break;
                    case ExportStatus::Cancelled:
                        status = "Cancelled";
                        break;
                    case ExportStatus::Failed:
                        status = wave.file_error < 0 ? "SD short write" : "SD error";
                        break;
                    case ExportStatus::Full:
                        status = "CW00..CW99 occupied";
                        break;
                    default:
                        break;
                }
                text(12, 145, status, hot);
                if (wave.status == ExportStatus::Writing || wave.status == ExportStatus::Saved) {
                    text(12, 171, wave.display_name);
                    number(145, 171, wave.total ? wave.written * 100 / wave.total : 0);
                    text(178, 171, "%");
                }
                if (wave.status == ExportStatus::Failed && wave.file_error >= 0) number(132, 145, unsigned(wave.file_error));
            }
            break;
    }
    for (int i = 0; i < count(); ++i) draw_button(i);
    display.present(*api, layout_x, layout_y, paper, force_paint || !requested_paint);
    requested_paint = force_paint = false;
}

void on_frame(const uint32_t& events) {
    if (!api || !(events & 1)) return;
    if (first_frame) {
        first_frame = false;
        refresh();
    }
    ++frame;
    const unsigned dt = clock_source.elapsed_us(frame, LPC_RTC->SEC);
    micros += dt;
    advance_player(dt);
    if (select_opens_page || physical_key) {
        // get_switches_state() contains synthetic auto-repeat release pulses.
        // swizzled_switches() exposes the continuous physical Select level.
        const bool down = (api->swizzled_switches() & (1u << 4)) != 0;
        if (!down) select_opens_page = false;
        if (physical_key && !down) {
            if (waiting_release)
                key_end(release_at);
            else {
                waiting_release = true;
                release_at = micros;
            }
        } else
            waiting_release = false;
    }
    if (page == Page::Fist) {
        if (key_down && !waiting_release && frame % 2 == 0) {
            held_ms = (micros - down_at + 500) / 1000;
            refresh();
        }
        if (!key_down && mark_count && decoded == ' ' && micros - up_at >= 3 * speed.space_us()) finish_letter();
    }
    if (wave.active()) {
        const auto old = wave.status;
        wave.tick();
        if (wave.status != old || frame % 10 == 0) refresh();
    }
}
void initialize(const standalone_application_api_t& services) {
    api = &services;
    app_focused = true;
    force_paint = true;
    layout_x = (*api->screen_width - 240) / 2;
    layout_y = (*api->screen_height - 320) / 2;
    first_frame = true;
    open(Page::Home);
}
void shutdown() {
    wave.cancel();
    stop();
    api = nullptr;
}
void on_focus() {
    if (api) {
        app_focused = true;
        force_paint = true;
        refresh();
    }
}
bool on_key(uint8_t k) {
    if (!api || !app_focused) return false;
    const auto key = static_cast<ui::KeyEvent>(k);
    if (key == ui::KeyEvent::Back) {
        app_focused = false;
        refresh();
        return false;
    }
    if (k <= static_cast<uint8_t>(ui::KeyEvent::Up)) return move_focus(key);
    if (key != ui::KeyEvent::Select) return false;
    if (select_opens_page) return true;
    if (page == Page::Home || focus < 0) {
        select_opens_page = (api->swizzled_switches() & (1u << 4)) != 0;
        open(focus < 0 ? Page::Home : static_cast<Page>(focus + 1));
    } else if (page == Page::Fist && focus == 0)
        key_start(true);
    else
        activate(focus);
    return true;
}
bool on_encoder(int32_t delta) {
    if (!api || !app_focused || !delta) return false;
    const int first = page == Page::Home ? 0 : -1;
    const int size = count() - first;
    focus = first + wrap(focus - first + delta % size, size);
    refresh();
    return true;
}
bool on_touch(int x, int y, uint32_t type) {
    if (!api) return false;
    if (y < 16) {
        if (type == 2 && key_down && !physical_key) key_end(micros);
        if (type == 2) pressed = -1;
        return false;
    }
    x -= layout_x;
    y -= layout_y;
    int hit = -1;
    if (page != Page::Home && inside({8, 18, 224, 32}, x, y))
        hit = -2;
    else
        for (int i = 0; i < count(); ++i)
            if (inside(box(i), x, y)) {
                hit = i;
                break;
            }
    if (type == 0) {
        pressed = hit;
        if (hit >= 0) {
            focus = hit;
            if (page == Page::Fist && hit == 0) key_start(false);
            refresh();
        }
    } else if (type == 2) {
        int start_at = pressed;
        pressed = -1;
        if (page == Page::Fist && key_down && !physical_key)
            key_end(micros);
        else if (hit == start_at && hit == -2)
            open(Page::Home);
        else if (hit == start_at && hit >= 0)
            activate(hit);
    }
    return true;
}
bool on_keyboard(uint8_t key) {
    return key == 27 ? on_key(6) : false;
}
}  // namespace

extern "C" {
__attribute__((section(".standalone_application_information"), used))
standalone_application_information_t _standalone_application_information = {
    4,
    "CW Studio",
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xfe, 0x7f, 2, 0x40, 2, 0x40, 0x72, 0x5c, 0x72, 0x5c, 2, 0x40, 0xfe, 0x7f, 0, 0, 0, 0, 0, 0, 0, 0},
    0x6718,
    app_location_t::UTILITIES,
    initialize,
    on_frame,
    shutdown,
    paint,
    on_touch,
    on_focus,
    on_key,
    on_encoder,
    on_keyboard};
}
