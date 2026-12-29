// SPDX-License-Identifier: GPL-2.0-or-later
// Receiver UI widgets copied and adapted from firmware/application/ui/ui_receiver.{hpp,cpp}
// for standalone apps (no dependency on ReceiverModel / NavigationView).

#ifndef __UI_STANDALONE_RECEIVER_H__
#define __UI_STANDALONE_RECEIVER_H__

#include "ui/ui_widget.hpp"
#include "ui/ui_painter.hpp"
#include "ui/string_format.hpp"
#include "ui/theme.hpp"
#include "ui/utility.hpp"

#include <cstdint>
#include <functional>

namespace ui {

/* FrequencyField ********************************************************
 * Copied from firmware/application/ui/ui_receiver.{hpp,cpp}:
 *   - Displays frequency via to_string_short_freq() ("103.3000")
 *   - Encoder adjusts by step_ (or active digit in digit_mode_)
 *   - Select toggles digit-edit mode (Left/Right selects digit, Up/Down/Encoder edits)
 *   - Keyboard '+'/' '/'−' steps frequency, touch focuses widget
 */
class FrequencyField : public Widget {
   public:
    std::function<void(rf::Frequency)> on_change{};
    std::function<void(void)> on_edit{};
    std::function<void(void)> on_show_options{};

    static constexpr rf::Frequency kMinFreq = 1'000'000LL;
    static constexpr rf::Frequency kMaxFreq = 6'000'000'000LL;

    explicit FrequencyField(const Point parent_pos)
        : Widget{{parent_pos, {8 * 10, 16}}} {
        set_focusable(true);
    }

    rf::Frequency value() const {
        return value_;
    }

    void set_value(rf::Frequency new_value, bool trigger_change = true) {
        if (digit_mode_ && (new_value < kMinFreq || new_value > kMaxFreq)) {
            return;
        }
        new_value = clip<rf::Frequency>(new_value, kMinFreq, kMaxFreq);
        if (new_value != value_) {
            value_ = new_value;
            if (trigger_change && on_change) {
                on_change(value_);
            }
            set_dirty();
        }
    }

    void set_step(rf::Frequency new_step) {
        step_ = new_step;
    }

    rf::Frequency step() const {
        return step_;
    }

    bool digit_mode() const {
        return digit_mode_;
    }

    void paint(Painter& painter) override {
        const auto str_value = to_string_short_freq(static_cast<uint64_t>(value_));
        const auto paint_style = has_focus() ? style().invert() : style();

        painter.draw_string(screen_pos(), paint_style, str_value);

        if (digit_mode_ && digit_ < str_value.size()) {
            auto p = screen_pos();
            p += {static_cast<Coord>(digit_ * 8), 0};
            painter.draw_char(p, *Theme::getInstance()->option_active, str_value[digit_]);
        }
    }

    bool on_key(KeyEvent event) override {
        if (event == KeyEvent::Select) {
            if (on_edit && !digit_mode_) {
                on_edit();
                return true;
            }
            digit_mode_ = !digit_mode_;
            set_dirty();
            return true;
        }

        if (digit_mode_) {
            constexpr uint8_t decimal_pos = 4;
            int8_t delta = 0;

            switch (event) {
                case KeyEvent::Up:
                    set_value(value_ + digit_step());
                    return true;
                case KeyEvent::Down:
                    set_value(value_ - digit_step());
                    return true;
                case KeyEvent::Left:
                    delta = -1;
                    break;
                case KeyEvent::Right:
                    delta = 1;
                    break;
                default:
                    return false;
            }

            if (delta != 0) {
                int8_t next = static_cast<int8_t>(digit_) + delta;
                if (next == static_cast<int8_t>(decimal_pos)) {
                    next += delta;
                }
                digit_ = static_cast<uint8_t>(clip<int8_t>(next, 0, 8));
                set_dirty();
            }
            return true;
        }

        return false;
    }

    bool on_encoder(const EncoderEvent delta) override {
        if (digit_mode_) {
            set_value(value_ + (static_cast<rf::Frequency>(delta) * digit_step()));
        } else {
            set_value(value_ + (static_cast<rf::Frequency>(delta) * step_));
        }
        return true;
    }

    bool on_keyboard(const KeyboardEvent key) override {
        if (key == '+' || key == ' ') return on_encoder(1);
        if (key == '-') return on_encoder(-1);
        return false;
    }

    bool on_touch(const TouchEvent event) override {
        if (event.type == TouchEvent::Type::Start) {
            focus();
        }
        return true;
    }

    void on_focus() override {
        if (on_show_options) {
            on_show_options();
        }
    }

    void on_blur() override {
        if (digit_mode_) {
            digit_mode_ = false;
            set_dirty();
        }
    }

   private:
    rf::Frequency value_{103'300'000LL};
    rf::Frequency step_{100'000LL};
    uint8_t digit_{5};  // 100 kHz digit by default
    bool digit_mode_{false};

    rf::Frequency digit_step() const {
        static constexpr rf::Frequency steps[] = {
            1'000'000'000LL,
            100'000'000LL,
            10'000'000LL,
            1'000'000LL,
            0LL,  // Decimal point position
            100'000LL,
            10'000LL,
            1'000LL,
            100LL,
        };
        return (digit_ < 9U) ? steps[digit_] : 0LL;
    }
};

/* RFAmpField / LNAGainField / VGAGainField / AudioVolumeField ***********
 * Copied directly from firmware/application/ui/ui_receiver.{hpp,cpp}.
 */
class RFAmpField : public NumberField {
   public:
    explicit RFAmpField(Point parent_pos)
        : NumberField{parent_pos, 1, {0, 1}, 1, ' '} {
    }
};

class LNAGainField : public NumberField {
   public:
    explicit LNAGainField(Point parent_pos)
        : NumberField{parent_pos, 2, {0, 40}, 8, ' '} {
    }
};

class VGAGainField : public NumberField {
   public:
    explicit VGAGainField(Point parent_pos)
        : NumberField{parent_pos, 2, {0, 62}, 2, ' '} {
    }
};

class AudioVolumeField : public NumberField {
   public:
    explicit AudioVolumeField(Point parent_pos)
        : NumberField{parent_pos, 2, {0, 99}, 1, ' '} {
    }
};

/* Lightweight horizontal meter bar widget (RSSI / Audio level) */
class LevelBar : public Widget {
   public:
    LevelBar(Rect parent_rect, Color fill_color)
        : Widget{parent_rect}, fill_color_{fill_color} {
    }

    void set_value(uint16_t pct) {
        if (pct > 100U) pct = 100U;
        if (pct != value_) {
            value_ = pct;
            set_dirty();
        }
    }

    void paint(Painter& painter) override {
        const auto r = screen_rect();
        const int w = r.width();
        const int h = r.height();
        const int fill = (w * static_cast<int>(value_)) / 100;

        if (fill > 0) {
            const Color c = (value_ > 85U) ? Color::red() : fill_color_;
            painter.fill_rectangle({r.left(), r.top(), fill, h}, c);
        }
        if (fill < w) {
            painter.fill_rectangle({r.left() + fill, r.top(), w - fill, h}, Color(32, 32, 48));
        }
    }

   private:
    Color fill_color_;
    uint16_t value_{0};
};

}  // namespace ui

#endif /* __UI_STANDALONE_RECEIVER_H__ */
