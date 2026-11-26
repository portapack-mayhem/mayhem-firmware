/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
 * Copyright (C) 2024 Mark Thompson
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

#pragma once

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "audio_playback_diagnostics.hpp"

namespace ui::external_app::view_wav {
// Temporary Phase 1 launcher. WAV browsing/playback remains in the checkpoint branch.
class ViewWavView : public View {
   public:
    explicit ViewWavView(NavigationView& nav);
    ~ViewWavView();
    void focus() override;
    std::string title() const override { return "1 kHz DMA test"; }

   private:
    void start();
    enum class StopReason { None,
                            User,
                            Restart,
                            InitFault,
                            ObservedFault,
                            Exit };
    void stop(StopReason reason);
    static const char* stop_reason_name(StopReason reason);
    void update_diagnostics();
    bool snapshot();
    // Use the receiver's current persisted volume. No per-app SD settings are
    // loaded/saved in this tone-only experiment, which performs no SD access.
    bool active_{false};
    uint8_t previous_performance_request_{0};
    systime_t last_update_{0};
    audio::playback::Diagnostics diagnostics_{};
    audio::playback::Diagnostics first_fault_{};
    bool first_fault_valid_{false};
    StopReason stop_reason_{StopReason::None};
    Labels labels_{
        {{0, 0}, "1 kHz DMA test [cont]", Theme::getInstance()->fg_light->foreground},
        {{0, 16}, "48 ksps / PCM16 / 50% peak", Theme::getInstance()->fg_light->foreground},
        {{120, 256}, "Vol:", Theme::getInstance()->fg_light->foreground}};
    Text status_{{0, 32, 240, 16}, "Stopped"};
    Text stage_{{0, 48, 240, 16}, "At: None"};
    Text reason_{{0, 64, 240, 16}, "M0: None"};
    Text elapsed_{{0, 80, 240, 16}, "Cycles: 0 CPU: 0%"};
    Text config_before_{{0, 96, 240, 16}, "Before: 00000000"};
    Text bits_before_{{0, 112, 240, 16}, "E/H/A: 0/0/0"};
    Text config_fault_{{0, 128, 240, 16}, "Fault: 00000000"};
    Text bits_fault_{{0, 144, 240, 16}, "E/H/A: 0/0/0"};
    Text dao_{{0, 160, 240, 16}, "DAO: 00000000"};
    Text state_{{0, 176, 240, 16}, "STATE: 00000000"};
    Text i2s_{{0, 192, 240, 16}, "STOP: 0 TX FIFO: 0"};
    Text counts_{{0, 208, 240, 16}, "C/S: 0/0"};
    Text errors_{{0, 224, 240, 16}, "P:0 D/U:0/0 O/E:0/0"};
    Text timing_{{0, 240, 240, 16}, "Copy/Commit: 0/0"};
    Button button_play_{{0, 256, 96, 16}, "Play"};
    AudioVolumeField field_volume_{{184, 256}};
    MessageHandlerRegistration frame_sync_{
        Message::ID::DisplayFrameSync,
        [this](const Message*) { update_diagnostics(); }};
};
}  // namespace ui::external_app::view_wav
