// SPDX-License-Identifier: GPL-2.0-or-later
// Reusable standalone app host & entry-point boilerplate.
// Eliminates copy-pasting Context/FocusManager/Painter/malloc/event wiring in every .ppmp app.
//
// Usage in main.cpp:
//   #include "my_view.hpp"
//   #include "standalone_app_main.hpp"
//
//   STANDALONE_APP_MAIN(
//       MyView,
//       "My App",
//       app_location_t::RX,
//       0x000007E0,
//       { /* 32-byte 16x16 1-bit icon bitmap */ }
//   )
//
// Your ViewClass inherits from standalone::AppView (which inherits ui::View) and can
// optionally override on_baseband_event() and on_frame_sync().

#ifndef __STANDALONE_APP_MAIN_H__
#define __STANDALONE_APP_MAIN_H__

#include "standalone_app.hpp"
#include "ui_widget.hpp"
#include "ui_painter.hpp"
#include "theme.hpp"

#include <cstddef>
#include <cstdint>

extern const standalone_application_api_t* _api;
extern uint16_t screen_height;
extern uint16_t screen_width;

namespace standalone {

// Base View for standalone apps — works like Mayhem's ui::View and adds optional
// on_baseband_event() and on_frame_sync() hooks.
class AppView : public ui::View {
   public:
    AppView(ui::Context& context, const ui::Rect parent_rect)
        : ui::View{parent_rect},
          context_{context} {
        set_style(ui::Theme::getInstance()->bg_darkest);
    }

    ~AppView() override {
        ui::Theme::destroy();
    }

    ui::Context& context() const override {
        return context_;
    }

    virtual void on_baseband_event() {}
    virtual void on_frame_sync() {}

   protected:
    ui::Context& context_;
};

namespace detail {

inline ui::Widget* find_touch_widget(ui::Widget* const w, ui::TouchEvent event) {
    if (!w->hidden()) {
        const auto& children = w->children();
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            if (auto* hit = find_touch_widget(*it, event)) {
                return hit;
            }
        }
        if (w->screen_rect().contains(event.point)) {
            if (w->on_touch(event)) {
                return w;
            }
        }
    }
    return nullptr;
}

template <typename ViewT>
struct Host {
    static inline ui::Context* context = nullptr;
    static inline ViewT* view = nullptr;
    static inline ui::Widget* captured_widget = nullptr;

    static void initialize(const standalone_application_api_t& api) {
        _api = &api;
        screen_height = (_api->screen_height != nullptr) ? *_api->screen_height : 320;
        screen_width = (_api->screen_width != nullptr) ? *_api->screen_width : 240;

        context = new ui::Context();
        view = new ViewT(
            *context,
            ui::Rect{0, 16, static_cast<ui::Coord>(screen_width), static_cast<ui::Coord>(screen_height - 16)});
        view->focus();
        view->set_dirty();
    }

    static void on_event(const uint32_t& events) {
        if (!view) return;
        if (events & STANDALONE_EVENT_BASEBAND) {
            view->on_baseband_event();
        }
        if (events & STANDALONE_EVENT_FRAME_SYNC) {
            view->on_frame_sync();
        }
    }

    static void shutdown() {
        captured_widget = nullptr;
        delete view;
        view = nullptr;
        delete context;
        context = nullptr;
    }

    static void paint_view_mirror() {
        if (!view) return;
        ui::Painter painter;
        painter.paint_widget_tree(view);
    }

    static void on_focus() {
        if (view) {
            view->focus();
        }
    }

    static bool on_touch_event(int x, int y, uint32_t type) {
        if (!view) return false;
        const ui::TouchEvent event{
            {static_cast<ui::Coord>(x), static_cast<ui::Coord>(y)},
            static_cast<ui::TouchEvent::Type>(type)};

        if (event.type == ui::TouchEvent::Type::Start) {
            captured_widget = find_touch_widget(view, event);
            return captured_widget != nullptr;
        }
        if (captured_widget) {
            captured_widget->on_touch(event);
            if (event.type == ui::TouchEvent::Type::End) {
                captured_widget = nullptr;
            }
            return true;
        }
        return false;
    }

    static bool on_key_event(uint8_t key_val) {
        if (!context || !view) return false;
        const auto key = static_cast<ui::KeyEvent>(key_val);

        auto* focused = context->focus_manager().focus_widget();
        if (focused) {
            if (focused->on_key(key)) {
                return true;
            }
            context->focus_manager().update(view, key);
            if (context->focus_manager().focus_widget() != focused) {
                return true;
            }
            if (key == ui::KeyEvent::Up || key == ui::KeyEvent::Back) {
                focused->blur();
                return false;
            }
        } else {
            view->focus();
            return true;
        }
        return false;
    }

    static bool on_encoder(int32_t delta) {
        if (!context) return false;
        auto* focused = context->focus_manager().focus_widget();
        return focused ? focused->on_encoder(static_cast<ui::EncoderEvent>(delta)) : false;
    }

    static bool on_keyboard(uint8_t key) {
        if (!context) return false;
        auto* focused = context->focus_manager().focus_widget();
        return focused ? focused->on_keyboard(static_cast<ui::KeyboardEvent>(key)) : false;
    }
};

}  // namespace detail
}  // namespace standalone

#define STANDALONE_APP_MAIN(ViewClass, AppName, MenuLoc, IconColor, ...)                    \
    const standalone_application_api_t* _api = nullptr;                                     \
    uint16_t screen_height = 320;                                                           \
    uint16_t screen_width = 240;                                                            \
    extern "C" {                                                                            \
    __attribute__((section(".standalone_application_information"), used))                   \
    standalone_application_information_t _standalone_application_information = {            \
        CURRENT_STANDALONE_APPLICATION_API_VERSION,                                         \
        AppName,                                                                            \
        __VA_ARGS__,                                                                        \
        IconColor,                                                                          \
        MenuLoc,                                                                            \
        &standalone::detail::Host<ViewClass>::initialize,                                   \
        &standalone::detail::Host<ViewClass>::on_event,                                     \
        &standalone::detail::Host<ViewClass>::shutdown,                                     \
        &standalone::detail::Host<ViewClass>::paint_view_mirror,                            \
        &standalone::detail::Host<ViewClass>::on_touch_event,                               \
        &standalone::detail::Host<ViewClass>::on_focus,                                     \
        &standalone::detail::Host<ViewClass>::on_key_event,                                 \
        &standalone::detail::Host<ViewClass>::on_encoder,                                   \
        &standalone::detail::Host<ViewClass>::on_keyboard,                                  \
    };                                                                                      \
    void abort() {                                                                          \
        while (true) {                                                                      \
        }                                                                                   \
    }                                                                                       \
    void* malloc(size_t size) { return _api->malloc(size); }                                \
    void* calloc(size_t num, size_t size) { return _api->calloc(num, size); }               \
    void* realloc(void* p, size_t size) { return _api->realloc(p, size); }                  \
    void free(void* p) { _api->free(p); }                                                   \
    void* __wrap__malloc_r(void*, size_t size) { return _api->malloc(size); }               \
    void __wrap__free_r(void*, void* p) { _api->free(p); }                                  \
    }

#endif /* __STANDALONE_APP_MAIN_H__ */
