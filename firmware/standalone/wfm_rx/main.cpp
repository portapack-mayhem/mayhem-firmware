// SPDX-License-Identifier: GPL-2.0-or-later
#include "standalone_app.hpp"
#include "wfm_rx_view.hpp"
#include "wfm_rx_ipc.hpp"

const standalone_application_api_t* _api = nullptr;
uint16_t screen_height = 320;
uint16_t screen_width = 240;

namespace {

// Lives in standalone app RAM (top of Bank 1, outside M4 RAM window).
WfmRxIPC g_ipc{};

ui::Context* g_context = nullptr;
WfmRxView* g_view = nullptr;
ui::Widget* g_captured_widget = nullptr;

ui::Widget* touch_widget(ui::Widget* const w, ui::TouchEvent event) {
    if (!w->hidden()) {
        const auto& children = w->children();
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            if (auto* hit = touch_widget(*it, event)) {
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

void initialize(const standalone_application_api_t& api) {
    _api = &api;
    screen_height = (_api->screen_height != nullptr) ? *_api->screen_height : 320;
    screen_width = (_api->screen_width != nullptr) ? *_api->screen_width : 240;

    g_context = new ui::Context();
    g_view = new WfmRxView(*g_context, {0, 16, static_cast<ui::Coord>(screen_width), static_cast<ui::Coord>(screen_height - 16)}, g_ipc);
    g_view->focus();
    g_view->set_dirty();
}

void on_event(const uint32_t& events) {
    if ((events & STANDALONE_EVENT_BASEBAND) && g_view) {
        g_view->on_baseband_event();
    }
}

void shutdown() {
    g_captured_widget = nullptr;
    delete g_view;
    g_view = nullptr;
    delete g_context;
    g_context = nullptr;
}

void paint_view_mirror() {
    if (!g_view) return;
    ui::Painter painter;
    painter.paint_widget_tree(g_view);
}

void on_focus() {
    if (g_view) {
        g_view->focus();
    }
}

bool on_touch_event(int x, int y, uint32_t type) {
    if (!g_view) return false;

    const ui::TouchEvent event{{static_cast<ui::Coord>(x), static_cast<ui::Coord>(y)}, static_cast<ui::TouchEvent::Type>(type)};
    if (event.type == ui::TouchEvent::Type::Start) {
        g_captured_widget = touch_widget(g_view, event);
        return g_captured_widget != nullptr;
    }

    if (g_captured_widget) {
        g_captured_widget->on_touch(event);
        if (event.type == ui::TouchEvent::Type::End) {
            g_captured_widget = nullptr;
        }
        return true;
    }
    return false;
}

bool on_key_event(uint8_t key_val) {
    if (!g_context || !g_view) return false;
    const auto key = static_cast<ui::KeyEvent>(key_val);

    auto* focused = g_context->focus_manager().focus_widget();
    if (focused) {
        if (focused->on_key(key)) {
            return true;
        }
        g_context->focus_manager().update(g_view, key);
        if (g_context->focus_manager().focus_widget() != focused) {
            return true;
        }
        // Let Up/Back bubble to Mayhem's top status bar / back button
        if (key == ui::KeyEvent::Up || key == ui::KeyEvent::Back) {
            focused->blur();
            return false;
        }
    } else {
        g_view->focus();
        return true;
    }
    return false;
}

bool on_encoder(int32_t delta) {
    if (!g_context) return false;
    auto* focused = g_context->focus_manager().focus_widget();
    if (focused) {
        return focused->on_encoder(static_cast<ui::EncoderEvent>(delta));
    }
    return false;
}

bool on_keyboard(uint8_t key) {
    if (!g_context) return false;
    auto* focused = g_context->focus_manager().focus_widget();
    if (focused) {
        return focused->on_keyboard(static_cast<ui::KeyboardEvent>(key));
    }
    return false;
}

}  // namespace

extern "C" {
__attribute__((section(".standalone_application_information"), used))
standalone_application_information_t _standalone_application_information = {
    /*.header_version = */ CURRENT_STANDALONE_APPLICATION_API_VERSION,
    /*.app_name = */ "WFM Standalone",
    /*.bitmap_data = */ {
        0x00, 0x00, 0x00, 0x00, 0x08, 0x10, 0x04, 0x20,
        0x22, 0x44, 0x12, 0x48, 0x92, 0x49, 0x92, 0x49,
        0x12, 0x48, 0x22, 0x44, 0x84, 0x21, 0x88, 0x11,
        0x80, 0x01, 0xC0, 0x03, 0xE0, 0x07, 0x00, 0x00,
    },
    /*.icon_color = */ 0x000007E0,  // Green (RX)
    /*.menu_location = */ app_location_t::RX,
    /*.initialize = */ initialize,
    /*.on_event = */ on_event,
    /*.shutdown = */ shutdown,
    /*.PaintViewMirror = */ paint_view_mirror,
    /*.OnTouchEvent = */ on_touch_event,
    /*.OnFocus = */ on_focus,
    /*.OnKeyEvent = */ on_key_event,
    /*.OnEncoder = */ on_encoder,
    /*.OnKeyboard = */ on_keyboard,
};

void abort() {
    while (true) {
    }
}

void* malloc(size_t size) {
    return _api->malloc(size);
}
void* calloc(size_t num, size_t size) {
    return _api->calloc(num, size);
}
void* realloc(void* p, size_t size) {
    return _api->realloc(p, size);
}
void free(void* p) {
    _api->free(p);
}
void* __wrap__malloc_r(size_t size) {
    return _api->malloc(size);
}
void __wrap__free_r(void* p) {
    _api->free(p);
}
}
