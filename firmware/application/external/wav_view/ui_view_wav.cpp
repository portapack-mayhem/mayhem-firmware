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
#include "ui_fileman.hpp"
#include "audio.hpp"
#include "baseband_api.hpp"
#include "portapack_shared_memory.hpp"
#include "audio_pcm.hpp"
#include "string_format.hpp"

using namespace portapack;
using namespace ui;

namespace ui::external_app::view_wav {

void ViewWavView::update_scale(int32_t new_scale) {
    if (!wav_reader->sample_rate()) return;
    scale = new_scale;
    ns_per_pixel = (1000000000UL / wav_reader->sample_rate()) * scale;
    refresh_waveform();
    refresh_measurements();
}

void ViewWavView::refresh_waveform() {
    // NB: We can't read from the file to update the waveform when playback is in progress, so defer til playback done.
    // (This only happens if the user messes with position or scale fields while playback is occurring)
    if (playback_in_progress) {
        waveform_update_needed = true;
        return;
    }

    uint8_t bits_per_sample = wav_reader->bits_per_sample();

    for (size_t i = 0; i < screen_width; i++) {
        waveform_buffer[i] = 0;
        const uint64_t index = position + i * uint64_t(scale);
        if (index >= wav_reader->sample_count()) continue;
        wav_reader->data_seek(index);
        uint8_t bytes[2]{};
        const size_t count = bits_per_sample / 8;
        const auto result = wav_reader->read(bytes, count);
        if (result.is_ok() && result.value() == count)
            waveform_buffer[i] = audio::pcm::decode(bytes, bits_per_sample);
    }

    waveform.set_dirty();

    // Window
    const uint64_t samples = std::max<uint32_t>(1, wav_reader->sample_count());
    const uint64_t w_start = std::min<uint64_t>(screen_width - 1, position * screen_width / samples);
    const uint64_t w_width = std::min<uint64_t>(screen_width - w_start - 1,
                                                uint64_t(scale) * screen_width * screen_width / samples);
    display.fill_rectangle({0, 10 * 16 + 1, screen_width, 16}, Theme::getInstance()->bg_darkest->background);
    display.fill_rectangle({(Coord)w_start, 21 * 8, (Dim)w_width + 1, 8}, Theme::getInstance()->bg_darkest->foreground);
    display.draw_line({0, 10 * 16 + 1}, {(Coord)w_start, 21 * 8}, Theme::getInstance()->bg_darkest->foreground);
    display.draw_line({screen_width - 1, 10 * 16 + 1}, {(Coord)(w_start + w_width), 21 * 8}, Theme::getInstance()->bg_darkest->foreground);
}

void ViewWavView::refresh_measurements() {
    uint64_t span_ns = ns_per_pixel * abs(field_cursor_b.value() - field_cursor_a.value());

    if (span_ns)
        text_delta.set(unit_auto_scale(span_ns, 0, 3) + "s (" + to_string_dec_uint(1000000000UL / span_ns) + "Hz)");
    else
        text_delta.set("0us ?Hz");
}

void ViewWavView::paint(Painter& painter) {
    // Waveform limits
    painter.draw_hline({0, 6 * 16 - 1}, screen_width, Theme::getInstance()->bg_medium->background);
    painter.draw_hline({0, 10 * 16}, screen_width, Theme::getInstance()->bg_medium->background);

    // Overall amplitude view, 0~127 to 0~255 color index
    for (size_t i = 0; i < screen_width; i++)
        painter.draw_vline({(Coord)i, 11 * 16}, 8, spectrum_rgb2_lut[amplitude_buffer[i] << 1]);
}

void ViewWavView::on_pos_time_changed() {
    if (!wav_reader->sample_rate()) return;
    position = (uint64_t)((field_pos_seconds.value() * 1000) + field_pos_milliseconds.value()) * wav_reader->sample_rate() / 1000;
    field_pos_milliseconds.set_range(0, ((uint32_t)field_pos_seconds.value() == wav_reader->ms_duration() / 1000) ? wav_reader->ms_duration() % 1000 : 999);
    if (!updating_position) {
        updating_position = true;  // prevent recursion
        field_pos_samples.set_value(position);
        updating_position = false;
    }
    refresh_waveform();
}

void ViewWavView::on_pos_sample_changed() {
    if (!wav_reader->sample_rate()) return;
    position = field_pos_samples.value();
    if (!updating_position) {
        updating_position = true;  // prevent recursion
        field_pos_seconds.set_value(field_pos_samples.value() / wav_reader->sample_rate());
        field_pos_milliseconds.set_value((field_pos_samples.value() * 1000ull / wav_reader->sample_rate()) % 1000);
        updating_position = false;
    }
    refresh_waveform();
}

void ViewWavView::load_wav(std::filesystem::path file_path) {
    uint32_t average;

    wav_file_path = file_path;

    text_filename.set(file_path.filename().string());
    auto ms_duration = wav_reader->ms_duration();
    text_duration.set(unit_auto_scale(ms_duration, 2, 3) + "s");

    wav_reader->rewind();

    text_samplerate.set(to_string_dec_uint(wav_reader->sample_rate()) + "Hz");
    text_bits_per_sample.set(to_string_dec_uint(wav_reader->bits_per_sample(), 2));
    text_title.set(wav_reader->title());

    // Fill amplitude buffer, world's worst downsampling
    uint8_t bits_per_sample = wav_reader->bits_per_sample();

    for (size_t i = 0; i < screen_width; i++) {
        average = 0;

        for (size_t s = 0; s < subsampling_factor; s++) {
            if (!wav_reader->sample_count()) continue;
            wav_reader->data_seek(uint64_t(i * subsampling_factor + s) * wav_reader->sample_count() /
                                  (screen_width * subsampling_factor));
            if (bits_per_sample == 8) {
                uint8_t sample{128};
                wav_reader->read(&sample, 1);
                average += sample / 2;
            } else {
                int16_t sample{0};
                wav_reader->read(&sample, 2);
                average += (abs(sample) >> 8);
            }
        }

        amplitude_buffer[i] = average / subsampling_factor;
    }

    reset_controls();
    update_scale(1);
}

void ViewWavView::reset_controls() {
    if (!wav_reader->sample_rate()) return;
    field_scale.set_value(1);
    field_pos_seconds.set_value(0);
    field_pos_samples.set_value(0);
    field_cursor_a.set_value(0);
    field_cursor_b.set_value(0);
    field_pos_seconds.set_range(0, wav_reader->ms_duration() / 1000);
    field_pos_milliseconds.set_range(0, (wav_reader->ms_duration() < 1000) ? wav_reader->ms_duration() % 1000 : 999);
    field_pos_samples.set_range(0, wav_reader->sample_count() ? wav_reader->sample_count() - 1 : 0);
    field_scale.set_range(1, std::max(1ul, std::min(99999ul, wav_reader->sample_count() / screen_width)));
}

bool ViewWavView::is_active() {
    return (bool)replay_thread;
}

void ViewWavView::stop() {
    audio::output::stop();
    audio_started_ = false;
    if (replay_thread) replay_thread.reset();  // Cancel waits, stop/join M4 worker.
    snapshot_diagnostics();                    // Keep the final first-fault/normal counters for DMA.
    button_play.set_bitmap(&bitmap_play);
    ready_signal = false;
    replay_finished_ = 0;
    playback_in_progress = false;
    if (waveform_update_needed) {
        waveform_update_needed = false;
        refresh_waveform();
    }
}

void ViewWavView::handle_replay_thread_done(const uint32_t return_code) {
    const auto count = pcm_.source_samples;
    stop();
    if (return_code == ReplayThread::READ_ERROR)
        file_error();
    else if (return_code == ReplayThread::END_OF_FILE)
        on_playback_progress(count);
}

void ViewWavView::file_error() {
    nav_.display_modal("Error", "WAV read/format error.\nPCM8/16 mono, 8-96 kHz.");
}

void ViewWavView::start_playback() {
    stop();
    if (wav_file_path.empty()) return;
    auto reader = std::make_unique<WAVFileReader>();
    if (!reader->open_pcm(wav_file_path)) {
        file_error();
        return;
    }
    pcm_.sample_rate = reader->sample_rate();
    pcm_.bits_per_sample = reader->bits_per_sample();
    pcm_.source_samples = reader->sample_count();
    pcm_.producer_eof = pcm_.started = pcm_.playback_done = pcm_.consumed_samples = pcm_.fault = 0;
    pcm_.fifo_buffers_empty = pcm_.fifo_buffers_full = nullptr;
    pcm_.baseband_bytes_received = 0;
    diagnostics_ = {};
    replay_finished_ = 0;
    playback_in_progress = true;
    button_play.set_bitmap(&bitmap_stop);
    progressbar.set_max(std::max<uint32_t>(1, pcm_.source_samples));
    progressbar.set_value(0);
    // FIX A and C, with the previous playback fully stopped. No RF rate setter.
    audio::set_rate(audio::Rate::Hz_48000);
    audio::headphone::set_volume(receiver_model.headphone_volume());
    replay_thread = std::make_unique<ReplayThread>(
        std::move(reader), read_size, buffer_count, &ready_signal,
        [this](uint32_t code) {
            replay_result_ = code;
            __DMB();
            replay_finished_ = 1;  // Polled, so old queued completion messages cannot stop a new Play.
        },
        false, false, &pcm_);
}

bool ViewWavView::snapshot_diagnostics() {
    const auto& source = *reinterpret_cast<const volatile audio::playback::Diagnostics*>(shared_memory.bb_data.data);
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        const uint32_t before = source.sequence;
        if (before & 1) continue;
        __DMB();
        audio::playback::Diagnostics copy{};
        auto* destination = reinterpret_cast<uint32_t*>(&copy);
        const auto* words = reinterpret_cast<const volatile uint32_t*>(&source);
        for (size_t i = 1; i < sizeof(copy) / 4; ++i) destination[i] = words[i];
        __DMB();
        if (before == source.sequence && copy.magic == audio::playback::diagnostics_magic &&
            copy.version == audio::playback::diagnostics_version && copy.bytes == sizeof(copy)) {
            diagnostics_ = copy;
            return true;
        }
    }
    return false;
}

void ViewWavView::poll_playback() {
    if (!is_active() || chTimeNow() - last_update_ < MS2ST(50)) return;
    last_update_ = chTimeNow();
    if (pcm_.started) snapshot_diagnostics();
    if (diagnostics_.fault || pcm_.fault) {
        stop();
        nav_.display_modal("Audio DMA fault", "Playback stopped.\nSelect DMA for diagnostics.");
        return;
    }
    if (replay_finished_) {
        __DMB();
        handle_replay_thread_done(replay_result_);
        return;
    }
    if (pcm_.started && !audio_started_) {
        __DMB();
        audio::output::start();
        audio_started_ = true;
    }
    on_playback_progress(pcm_.consumed_samples);
}

void ViewWavView::show_diagnostics() {
    if (is_active() && pcm_.started) snapshot_diagnostics();
    const auto& d = diagnostics_;
    const std::string body = "C/S " + to_string_dec_uint(d.completions) + "/" + to_string_dec_uint(d.submissions) +
                             "\nFault " + to_string_dec_uint(d.fault ? d.fault : pcm_.fault) + " P " + to_string_dec_uint(d.position_rejections) +
                             "\nD/U " + to_string_dec_uint(d.missed_deadlines) + "/" + to_string_dec_uint(d.underruns) +
                             " O/E " + to_string_dec_uint(d.ownership_errors) + "/" + to_string_dec_uint(d.dma_errors) +
                             "\nCopy/commit cycles\n" + to_string_dec_uint(d.max_copy_cycles) + "/" + to_string_dec_uint(d.max_commit_cycles) +
                             "\nWorker/latency cycles\n" + to_string_dec_uint(d.max_worker_cycles) + "/" + to_string_dec_uint(d.max_latency_cycles) +
                             "\nStack free/size\n" + to_string_dec_uint(d.worker_stack_free_bytes) + "/" + to_string_dec_uint(d.worker_stack_bytes) +
                             "\nSite/cycles " + to_string_dec_uint(uint32_t(d.first_halt.site)) + "/" + to_string_dec_uint(d.first_halt.elapsed_cycles) +
                             "\nCFG " + to_string_hex(d.first_halt.config_before, 8) + "/" + to_string_hex(d.first_halt.config_at_fault, 8) +
                             "\nDAO " + to_string_hex(d.first_halt.i2s_dao, 8) + " S " + to_string_hex(d.first_halt.i2s_state, 8);
    nav_.display_modal("Audio DMA", body, INFO, nullptr, true);
}

void ViewWavView::on_playback_progress(const uint32_t progress) {
    progressbar.set_value(progress);
    field_pos_samples.set_value(progress);
}

ViewWavView::ViewWavView(
    NavigationView& nav)
    : nav_(nav) {
    waveform_buffer.resize(screen_width);
    amplitude_buffer.resize(screen_width);
    waveform.set_length(screen_width);
    waveform.set_data((int16_t*)waveform_buffer.data());
    for (auto& v : waveform_buffer) v = 0;
    for (auto& v : amplitude_buffer) v = 0;
    baseband::run_image(portapack::spi_flash::image_tag_audio_playback);
    wav_reader = std::make_unique<WAVFileReader>();

    add_children({&labels,
                  &text_filename,
                  &text_samplerate,
                  &text_title,
                  &text_duration,
                  &text_bits_per_sample,
                  &button_open,
                  &button_play,
                  &button_diagnostics,
                  &waveform,
                  &progressbar,
                  &field_pos_seconds,
                  &field_pos_milliseconds,
                  &field_pos_samples,
                  &field_scale,
                  &field_cursor_a,
                  &field_cursor_b,
                  &text_delta,
                  &field_volume});

    reset_controls();

    button_diagnostics.on_select = [this](Button&) { show_diagnostics(); };
    button_open.on_select = [this, &nav](Button&) {
        stop();
        auto open_view = nav.push<FileLoadView>(".WAV");
        open_view->on_changed = [this, &nav](std::filesystem::path file_path) {
            // Can't show new dialogs in an on_changed handler, so use continuation.
            nav.set_on_pop([this, &nav, file_path]() {
                auto selected = std::make_unique<WAVFileReader>();
                if (!selected->open_pcm(file_path)) {
                    file_error();
                    return;
                }
                wav_reader = std::move(selected);
                if ((wav_reader->channels() != 1) || ((wav_reader->bits_per_sample() != 8) && (wav_reader->bits_per_sample() != 16))) {
                    nav_.display_modal("Error", "Wrong format.\nWav viewer only accepts\n8 or 16-bit mono files.");
                    return;
                }
                load_wav(file_path);
                field_pos_seconds.focus();
            });
        };
    };

    button_play.on_select = [this, &nav](ImageButton&) {
        if (this->is_active())
            stop();
        else
            start_playback();
    };

    field_scale.on_change = [this](int32_t value) {
        update_scale(value);
    };
    field_pos_seconds.on_change = [this](int32_t) {
        on_pos_time_changed();
    };
    field_pos_milliseconds.on_change = [this](int32_t) {
        on_pos_time_changed();
    };
    field_pos_samples.on_change = [this](int32_t) {
        on_pos_sample_changed();
    };

    field_cursor_a.on_change = [this](int32_t v) {
        waveform.set_cursor(0, v);
        refresh_measurements();
    };
    field_cursor_b.on_change = [this](int32_t v) {
        waveform.set_cursor(1, v);
        refresh_measurements();
    };
}

void ViewWavView::focus() {
    button_open.focus();
}

ViewWavView::~ViewWavView() {
    stop();
    baseband::shutdown();
}

} /* namespace ui::external_app::view_wav */
