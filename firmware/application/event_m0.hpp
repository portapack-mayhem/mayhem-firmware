/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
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

#ifndef __EVENT_M0_H__
#define __EVENT_M0_H__

#include "event.hpp"

#include "ui_widget.hpp"
#include "ui_painter.hpp"

#include "portapack.hpp"
#include "portapack_shared_memory.hpp"

#include "message.hpp"

#include "touch.hpp"

#include "ch.h"

#include <cstdint>
#include <type_traits>

constexpr auto EVT_MASK_RTC_TICK = EVENT_MASK(0);
constexpr auto EVT_MASK_LCD_FRAME_SYNC = EVENT_MASK(1);
constexpr auto EVT_MASK_SWITCHES = EVENT_MASK(3);
constexpr auto EVT_MASK_ENCODER = EVENT_MASK(4);
constexpr auto EVT_MASK_TOUCH = EVENT_MASK(5);
constexpr auto EVT_MASK_APPLICATION = EVENT_MASK(6);
constexpr auto EVT_MASK_LOCAL = EVENT_MASK(7);
constexpr auto EVT_MASK_USB = EVENT_MASK(8);
constexpr auto EVT_MASK_STANDALONE_BB = EVENT_MASK(9);

class EventDispatcher {
   public:
    EventDispatcher(
        ui::Widget* const top_widget,
        ui::Context& context);

    EventDispatcher(const EventDispatcher&) = delete;
    EventDispatcher(EventDispatcher&&) = delete;
    EventDispatcher& operator=(const EventDispatcher&) = delete;
    EventDispatcher& operator=(EventDispatcher&&) = delete;

    void run();
    static void request_stop();

    static void set_display_sleep(const bool sleep);

    static void charge_deep_sleep(const bool sleep);

    /* Deliver pending M4 messages now, from inside a long-running handler
     * (e.g. a frame render) that would otherwise hold them up. */
    static void pump_application_queue();

    // Views that read the d-pad diagonals themselves (games, the on-screen keyboard)
    // turn the global chord gestures (Settings > Buttons, off by default) off while they are open: true from their
    // constructor, false from their destructor. Counted, so nested views (a keyboard
    // opened from a game) each keep their own request.
    static void set_chords_suppressed(const bool suppressed);

    static void set_standalone_baseband_callback(void (*callback)());

    static inline void check_fifo_isr() {
        if (!shared_memory.application_queue.is_empty()) {
            events_flag_isr(EVT_MASK_APPLICATION);
        }
    }

    static inline void events_flag(const eventmask_t events) {
        if (thread_event_loop) {
            chEvtSignal(thread_event_loop, events);
        }
    }

    static inline void events_flag_isr(const eventmask_t events) {
        if (thread_event_loop) {
            chEvtSignalI(thread_event_loop, events);
        }
    }

    template <typename T>
    static void send_message(T& message) {
        shared_memory.app_local_queue.push(message);
        events_flag(EVT_MASK_LOCAL);
    }

    void emulateTouch(ui::TouchEvent event);
    // True if the focused widget, or one that contains it, took the key.
    bool emulateKeyboard(ui::KeyboardEvent event);

    /* Runs fn(arg) on the event loop's own thread and returns when it has run.
     * For the serial shell: whatever builds or destroys a view belongs on the
     * thread, and the stack, that the views live on.
     * False if it has not run in that time. It still may later, so arg has to stay. */
    bool run_in_event_loop(void (*fn)(void*), void* arg, const systime_t timeout = TIME_INFINITE);

    template <typename F>
    void run_in_event_loop(F&& fn) {
        run_in_event_loop([](void* p) { (*static_cast<std::remove_reference_t<F>*>(p))(); }, &fn);
    }

    // True if something handles this message, such as the app that is open.
    static bool has_handler(const Message::ID id);

    void wait_finish_frame();
    void enter_shell_working_mode();
    void exit_shell_working_mode();

    ui::Widget* getTopWidget();
    ui::Widget* getFocusedWidget();

    static void drop_touch_capture() {
        captured_widget = nullptr;
    }

   private:
    static Thread* thread_event_loop;

    touch::Manager touch_manager{};
    ui::Widget* const top_widget;
    ui::Painter painter;
    ui::Context& context;
    uint32_t encoder_last = 0;
    static bool is_running;
    bool sd_card_present = false;
    static bool display_sleep;
    static uint8_t chords_suppressed;  // number of open views that turned the chords off
    bool in_key_event = false;
    bool combo_fired_ = false;  // latches a multi-key chord gesture so it fires once per press
    volatile bool waiting_for_frame = false;
    volatile bool waiting_for_shellmode = false;
    volatile bool shellmode_active = false;
    ui::TouchEvent* volatile injected_touch_event = nullptr;
    ui::KeyboardEvent* volatile injected_keyboard_event = nullptr;
    volatile bool injected_keyboard_taken = false;
    void (*volatile injected_call)(void*) = nullptr;
    void* volatile injected_call_arg = nullptr;

    eventmask_t wait();
    void dispatch(const eventmask_t events);

    void handle_application_queue();
    void handle_local_queue();
    void handle_rtc_tick();
    void handle_usb();
    void handle_usb_transfer();
    void handle_shell();

    static ui::Widget* touch_widget(ui::Widget* const w, ui::TouchEvent event);

    static ui::Widget* captured_widget;

    void on_touch_event(ui::TouchEvent event);
    bool on_keyboard_event(ui::KeyboardEvent event);

    // void blink_timer();
    void handle_lcd_frame_sync(bool screen_on);
    void handle_switches();
    void handle_switches_plain();
    void handle_switches_chords();
    void handle_encoder();
    void handle_touch();

    bool event_bubble_key(const ui::KeyEvent event);
    void event_bubble_encoder(const ui::EncoderEvent event);

    void init_message_queues();
};

class MessageHandlerRegistration {
   public:
    MessageHandlerRegistration(
        const Message::ID message_id,
        std::function<void(Message* const p)>&& callback);

    ~MessageHandlerRegistration();

   private:
    const Message::ID message_id;
};

#endif /*__EVENT_M0_H__*/
