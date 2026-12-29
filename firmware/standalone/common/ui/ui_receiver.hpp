// SPDX-License-Identifier: GPL-2.0-or-later
// Drop-in Mayhem-compatible receiver UI widgets for standalone apps.
// Mirrors firmware/application/ui/ui_receiver.{hpp,cpp} wired directly to
// portapack::receiver_model and audio::headphone so external app views can be
// copied almost verbatim.

#ifndef __STANDALONE_UI_RECEIVER_H__
#define __STANDALONE_UI_RECEIVER_H__

#include "portapack.hpp"
#include "ui_widget.hpp"
#include "ui_painter.hpp"
#include "string_format.hpp"
#include "theme.hpp"
#include "utility.hpp"

#include <cstdint>
#include <functional>

namespace ui {

/* FrequencyField ********************************************************/
class FrequencyField : public Widget {
   public:
    std::function<void(rf::Frequency)> on_change{};
    std::function<void(void)> on_edit{};
    std::function<void(void)> on_show_options{};

    using range_t = rf::FrequencyRange;

    explicit FrequencyField(const Point parent_pos)
        : FrequencyField{parent_pos, rf::tuning_range} {
    }

    FrequencyField(const Point parent_pos, const rf::FrequencyRange range)
        : Widget{{parent_pos, {8 * 10, 16}}},
          range_{range} {
        set_focusable(true);
    }

    rf::Frequency value() const {
        return value_;
    }

    void set_value(rf::Frequency new_value, bool trigger_change = true) {
        if (digit_mode_ && !range_.contains_inc(new_value)) {
            return;
        }
        new_value = range_.clip(new_value);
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

    void set_allow_digit_mode(bool allowed) {
        allow_digit_mode_ = allowed;
        if (!allowed && digit_mode_) {
            digit_mode_ = false;
            set_dirty();
        }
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
            if (allow_digit_mode_) {
                digit_mode_ = !digit_mode_;
                set_dirty();
                return true;
            }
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
    range_t range_;
    rf::Frequency value_{0};
    rf::Frequency step_{25'000LL};
    uint8_t digit_{5};  // 100 kHz digit
    bool digit_mode_{false};
    bool allow_digit_mode_{true};

    rf::Frequency digit_step() const {
        static constexpr rf::Frequency steps[] = {
            1'000'000'000LL,
            100'000'000LL,
            10'000'000LL,
            1'000'000LL,
            0LL,  // Decimal point
            100'000LL,
            10'000LL,
            1'000LL,
            100LL,
        };
        return (digit_ < 9U) ? steps[digit_] : 0LL;
    }
};

/* BoundFrequencyField / RxFrequencyField / TxFrequencyField **************
 * Mirrors firmware/application/ui/ui_freq_field.hpp: automatically
 * synchronized with portapack::receiver_model / transmitter_model.
 */
template <typename TModel, TModel* model>
class BoundFrequencyField : public FrequencyField {
   private:
    using FrequencyField::on_change;

   public:
    std::function<void(rf::Frequency)> updated{};
    std::function<bool(rf::Frequency)> changing{};

    explicit BoundFrequencyField(const Point parent_pos)
        : FrequencyField{parent_pos} {
        set_step(portapack::receiver_model.frequency_step());
        set_value(model->target_frequency(), false);
        on_change = [this](rf::Frequency f) {
            if (!changing || !changing(f)) {
                model->set_target_frequency(f);
            }
            if (updated) {
                updated(f);
            }
        };
    }

    void set_step(rf::Frequency new_step) {
        FrequencyField::set_step(new_step);
        portapack::receiver_model.set_frequency_step(new_step);
    }
};

using RxFrequencyField = BoundFrequencyField<ReceiverModel, &portapack::receiver_model>;
using TxFrequencyField = BoundFrequencyField<TransmitterModel, &portapack::transmitter_model>;

/* RFAmpField ************************************************************/
class RFAmpField : public NumberField {
   public:
    explicit RFAmpField(Point parent_pos)
        : NumberField{parent_pos, 1, {0, 1}, 1, ' '} {
        set_value(portapack::receiver_model.rf_amp() ? 1 : 0, false);
        on_change = [](int32_t v) {
            portapack::receiver_model.set_rf_amp(v != 0);
        };
    }
};

/* TXGainField ***********************************************************/
class TXGainField : public NumberField {
   public:
    explicit TXGainField(Point parent_pos)
        : NumberField{parent_pos, 2, {0, 47}, 1, ' '} {
        set_value(portapack::transmitter_model.tx_gain(), false);
        on_change = [](int32_t v) {
            portapack::transmitter_model.set_tx_gain(static_cast<uint8_t>(v));
        };
    }
};

/* LNAGainField **********************************************************/
class LNAGainField : public NumberField {
   public:
    std::function<void(void)> on_show_options{};

    explicit LNAGainField(Point parent_pos)
        : NumberField{parent_pos, 2, {0, 40}, 8, ' '} {
        set_value(portapack::receiver_model.lna(), false);
        on_change = [](int32_t v) {
            portapack::receiver_model.set_lna(static_cast<uint8_t>(v));
        };
    }

    void on_focus() override {
        if (on_show_options) {
            on_show_options();
        }
    }
};

/* VGAGainField **********************************************************/
class VGAGainField : public NumberField {
   public:
    std::function<void(void)> on_show_options{};

    explicit VGAGainField(Point parent_pos)
        : NumberField{parent_pos, 2, {0, 62}, 2, ' '} {
        set_value(portapack::receiver_model.vga(), false);
        on_change = [](int32_t v) {
            portapack::receiver_model.set_vga(static_cast<uint8_t>(v));
        };
    }

    void on_focus() override {
        if (on_show_options) {
            on_show_options();
        }
    }
};

/* AudioVolumeField ******************************************************/
class AudioVolumeField : public NumberField {
   public:
    explicit AudioVolumeField(Point parent_pos)
        : NumberField{parent_pos, 2, {0, 99}, 1, ' '} {
        set_value(portapack::receiver_model.normalized_headphone_volume(), false);
        on_change = [](int32_t vol) {
            portapack::receiver_model.set_normalized_headphone_volume(
                static_cast<uint8_t>(clip<int32_t>(vol, 0, 99)));
        };
    }
};

/* LevelBar **************************************************************/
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

#endif /* __STANDALONE_UI_RECEIVER_H__ */
