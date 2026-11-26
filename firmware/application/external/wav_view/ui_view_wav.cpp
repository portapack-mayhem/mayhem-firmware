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

#include "ui_view_wav.hpp"
#include "audio.hpp"
#include "baseband_api.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "string_format.hpp"

using namespace portapack;
namespace ui::external_app::view_wav {

ViewWavView::ViewWavView(NavigationView&) {
    add_children({&labels_, &status_, &stage_, &reason_, &elapsed_, &config_before_,
                  &bits_before_, &config_fault_, &bits_fault_, &dao_, &state_, &i2s_,
                  &counts_, &errors_, &timing_, &button_play_, &field_volume_});
    button_play_.on_select = [this](Button&) {
        if (active_)
            stop(StopReason::User);
        else
            start();
    };
}
ViewWavView::~ViewWavView() {
    stop(StopReason::Exit);
}
void ViewWavView::focus() {
    button_play_.focus();
}

void ViewWavView::start() {
    stop(StopReason::Restart);
    // A new Play attempt is the only operation that clears the retained fault.
    diagnostics_ = {};
    first_fault_ = {};
    first_fault_valid_ = false;
    stop_reason_ = StopReason::None;
    // FIX A and FIX C: physical audio and restored gain, with output stopped.
    audio::set_rate(audio::Rate::Hz_48000);
    audio::headphone::set_volume(receiver_model.headphone_volume());
    previous_performance_request_ = shared_memory.request_m4_performance_counter;
    shared_memory.request_m4_performance_counter = 1;
    shared_memory.m4_performance_counter = 0;
    // No RF clock setter/model enable, BasebandThread or SGPIO producer.
    baseband::run_image(spi_flash::image_tag_audio_playback);
    active_ = true;  // Scratch may only be read after this image's ready handshake.
    if (snapshot() && diagnostics_.fault == 0 && diagnostics_.running) {
        audio::output::start();
        status_.set("Running");
        button_play_.set_text("Stop");
    } else {
        status_.set("Initialization fault");
        stop(StopReason::InitFault);
    }
    last_update_ = chTimeNow() - MS2ST(250);
    update_diagnostics();
}

void ViewWavView::stop(StopReason reason) {
    // Preserve the initiating reason even if shutdown itself encounters a fault.
    if (stop_reason_ == StopReason::None) stop_reason_ = reason;
    audio::output::stop();
    if (active_) {
        baseband::shutdown();  // Destructor detaches IRQ notification and joins worker.
        snapshot();            // Final stable snapshot, before another image can own it.
        shared_memory.request_m4_performance_counter = previous_performance_request_;
        active_ = false;
    }
    button_play_.set_text("Play");
    status_.set(diagnostics_.fault ? "Fault " + to_string_dec_uint(diagnostics_.fault) : "Stopped");
}

bool ViewWavView::snapshot() {
    static_assert(offsetof(SharedMemory, bb_data) % alignof(audio::playback::Diagnostics) == 0,
                  "Diagnostic scratch alignment");
    const auto& source = *reinterpret_cast<const volatile audio::playback::Diagnostics*>(shared_memory.bb_data.data);
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        const uint32_t before = source.sequence;
        if (before & 1) continue;
        __DMB();
        audio::playback::Diagnostics copy{};
        auto dst = reinterpret_cast<uint32_t*>(&copy);
        const auto src = reinterpret_cast<const volatile uint32_t*>(&source);
        for (size_t i = 1; i < sizeof(copy) / 4; ++i) dst[i] = src[i];
        __DMB();
        if (before != source.sequence) continue;
        if (copy.magic != audio::playback::diagnostics_magic ||
            copy.version != audio::playback::diagnostics_version || copy.bytes != sizeof(copy)) return false;
        copy.sequence = before;
        if (copy.fault && !first_fault_valid_) {
            first_fault_ = copy;
            first_fault_valid_ = true;
        }
        // A later cleanup snapshot must not erase or replace the original fault.
        diagnostics_ = first_fault_valid_ ? first_fault_ : copy;
        return true;
    }
    return false;
}

// Keep diagnostic string selection out of resident CSWTCH pointer tables:
// their pointers into this relocatable external app cannot be relocated there.
__attribute__((optimize("no-tree-switch-conversion")))
const char*
ViewWavView::stop_reason_name(StopReason reason) {
    switch (reason) {
        case StopReason::None:
            return "None";
        case StopReason::User:
            return "User";
        case StopReason::Restart:
            return "Restart";
        case StopReason::InitFault:
            return "InitFault";
        case StopReason::ObservedFault:
            return "ObservedFault";
        case StopReason::Exit:
            return "Exit";
    }
    return "Unknown";
}

__attribute__((optimize("no-tree-switch-conversion"))) void ViewWavView::update_diagnostics() {
    if (chTimeNow() - last_update_ < MS2ST(250)) return;
    last_update_ = chTimeNow();
    if (active_ && snapshot() && diagnostics_.fault) stop(StopReason::ObservedFault);
    const auto& d = diagnostics_;
    const auto& h = d.first_halt;
    const char* site = "None";
    switch (h.site) {
        case audio::playback::HaltSite::None:
            break;
        case audio::playback::HaltSite::PrepareWait:
            site = "PrepareWait";
            break;
        case audio::playback::HaltSite::SubmitWait:
            site = "SubmitWait";
            break;
        case audio::playback::HaltSite::SubmitCopy:
            site = "SubmitCopy";
            break;
        case audio::playback::HaltSite::SubmitResume:
            site = "SubmitResume";
            break;
        case audio::playback::HaltSite::StopWait:
            site = "StopWait";
            break;
        case audio::playback::HaltSite::ContinuousPrecheck:
            site = "Precheck";
            break;
        case audio::playback::HaltSite::ContinuousPostcheck:
            site = "Postcheck";
            break;
        case audio::playback::HaltSite::ContinuousCommit:
            site = "CopyBudget";
            break;
    }
    auto pair = [](uint32_t a, uint32_t b) {
        return to_string_dec_uint(a) + "/" + to_string_dec_uint(b);
    };
    auto bits = [](uint32_t config) {
        return std::string("E/H/A: ") + ((config & 1) ? "1/" : "0/") +
               ((config & (1U << 18)) ? "1/" : "0/") + ((config & (1U << 17)) ? "1" : "0");
    };
    stage_.set(std::string("At: ") + site);
    reason_.set(std::string("M0: ") + stop_reason_name(stop_reason_));
    elapsed_.set("Cycles: " + to_string_dec_uint(h.elapsed_cycles) +
                 " CPU: " + to_string_dec_uint(shared_memory.m4_performance_counter) + "%");
    config_before_.set("Before: " + to_string_hex(h.config_before, 8));
    bits_before_.set(bits(h.config_before));
    config_fault_.set("Fault: " + to_string_hex(h.config_at_fault, 8));
    bits_fault_.set(bits(h.config_at_fault));
    dao_.set("DAO: " + to_string_hex(h.i2s_dao, 8));
    state_.set("STATE: " + to_string_hex(h.i2s_state, 8));
    i2s_.set("STOP: " + to_string_dec_uint((h.i2s_dao >> 3) & 1) +
             " TX FIFO: " + to_string_dec_uint((h.i2s_state >> 16) & 15));
    counts_.set("C/S: " + pair(d.completions, d.submissions));
    errors_.set("P:" + to_string_dec_uint(d.position_rejections) +
                " D/U:" + pair(d.missed_deadlines, d.underruns) +
                " O/E:" + pair(d.ownership_errors, d.dma_errors));
    timing_.set("Copy/Commit: " + pair(d.max_copy_cycles, d.max_commit_cycles));
}
}  // namespace ui::external_app::view_wav
