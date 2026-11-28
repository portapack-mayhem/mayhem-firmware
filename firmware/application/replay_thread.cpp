/*
 * Copyright (C) 2016 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#include "replay_thread.hpp"

#include "baseband_api.hpp"
#include "buffer_exchange.hpp"
#include "portapack.hpp"
#include "audio_playback_config.hpp"
#include "audio_pcm.hpp"
#include "lpc43xx_cpp.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

// StreamBuffer reads at capacity-size. Valid Replay bytes must therefore be
// right-aligned when the SD read is short; do not expose the stale remainder.
static inline void align_replay_buffer(void* data, size_t capacity, size_t used) {
    if (used && used != capacity)
        memmove(static_cast<uint8_t*>(data) + capacity - used, data, used);
}

struct BasebandReplay {
    BasebandReplay(ReplayConfig* const config) {
        baseband::replay_start(config);
    }

    ~BasebandReplay() {
        baseband::replay_stop();
    }
};

// ReplayThread ///////////////////////////////////////////////////////////

ReplayThread::ReplayThread(
    std::unique_ptr<stream::Reader> reader,
    size_t read_size,
    size_t buffer_count,
    bool* ready_signal,
    std::function<void(uint32_t return_code)> terminate_callback,
    bool iq_reconstruction,
    bool input_is_c8,
    audio::playback::PcmReplayConfig* pcm)
    : config{read_size, buffer_count, input_is_c8},
      pcm{pcm},
      reader{std::move(reader)},
      ready_sig{ready_signal},
      terminate_callback{std::move(terminate_callback)},
      iq_reconstruction{iq_reconstruction} {
    // Need significant stack for FATFS
    thread = chThdCreateFromHeap(NULL, 1024, NORMALPRIO + 10, ReplayThread::static_fn, this);
    if (!thread && pcm && this->terminate_callback) this->terminate_callback(READ_ERROR);
}

ReplayThread::~ReplayThread() {
    if (thread) {
        BufferExchange::terminate_and_wake(thread, buffers);
        chThdWait(thread);
        thread = nullptr;
    }
}

msg_t ReplayThread::static_fn(void* arg) {
    auto obj = static_cast<ReplayThread*>(arg);
    const auto return_code = obj->run();
    if (return_code != TERMINATED &&
        (return_code == READ_ERROR || !chThdShouldTerminate()) &&
        obj->terminate_callback) {
        obj->terminate_callback(return_code);
    }
    return 0;
}

uint32_t ReplayThread::run() {
    if (pcm && !audio::pcm::valid_format(pcm->sample_rate, pcm->bits_per_sample)) return READ_ERROR;
    ReplayConfig* selected = pcm ? pcm : &config;
    BasebandReplay replay{selected};
    BufferExchange exchange{selected, buffers};
    if (pcm) return run_pcm(exchange);

    // ReplayThread also serves audio/GPS and legacy IQ callers.
    // Preserve their existing reader/lifecycle behavior unless explicitly opted in.
    if (!iq_reconstruction) {
        StreamBuffer* prefill_buffer{nullptr};

        // Wait for baseband FIFO allocation and the application ready signal.
        while (!(*ready_sig) && !chThdShouldTerminate()) {
            chThdSleep(100);
        };
        if (chThdShouldTerminate()) return TERMINATED;

        constexpr size_t block_size = 512;

        // While empty buffers fifo is not empty...
        while (!exchange.empty() && !chThdShouldTerminate()) {
            prefill_buffer = exchange.get_prefill();

            if (prefill_buffer == nullptr) {
                exchange.put_app(prefill_buffer);
            } else {
                size_t blocks = config.read_size / block_size;

                for (size_t c = 0; c < blocks; c++) {
                    auto read_result = reader->read(&((uint8_t*)prefill_buffer->data())[c * block_size], block_size);
                    if (read_result.is_error()) {
                        return READ_ERROR;
                    }
                }

                prefill_buffer->set_size(config.read_size);

                exchange.put(prefill_buffer);
            }
        };

        if (chThdShouldTerminate()) return TERMINATED;
        baseband::set_fifo_data(nullptr);

        while (!chThdShouldTerminate()) {
            auto buffer = exchange.get();
            if (!buffer || chThdShouldTerminate()) return TERMINATED;

            auto read_result = reader->read(buffer->data(), buffer->capacity());
            if (read_result.is_error()) {
                return READ_ERROR;
            } else {
                if (read_result.value() == 0) {
                    return END_OF_FILE;
                }
            }

            buffer->set_size(buffer->capacity());

            exchange.put(buffer);
        }

        return TERMINATED;
    }

    // Wait for allocation, but allow Stop to cancel even before FIFOData.
    while (!(*ready_sig)) {
        if (chThdShouldTerminate()) return TERMINATED;
        chThdSleepMilliseconds(1);
    }

    bool eof = false;
    // Preserve block-sized prefill reads and publish only complete IQ samples.
    // The alignment helper preserves StreamBuffer's existing read cursor.
    auto fill_buffer = [&](StreamBuffer* buffer, size_t block_size) {
        size_t used = 0;
        while (used < buffer->capacity() && !eof) {
            if (chThdShouldTerminate()) return false;
            const auto count = std::min(block_size, buffer->capacity() - used);
            auto result = reader->read(static_cast<uint8_t*>(buffer->data()) + used, count);
            if (result.is_error()) return false;
            if (result.value() == 0) eof = true;
            used += result.value();
        }
        used -= used % (config.input_is_c8 ? sizeof(complex8_t) : sizeof(complex16_t));  // ignore an incomplete trailing IQ sample
        align_replay_buffer(buffer->data(), buffer->capacity(), used);
        buffer->set_size(used);
        return true;
    };

    while (!exchange.empty()) {
        auto* buffer = exchange.get_prefill();
        if (!buffer) break;
        if (!fill_buffer(buffer, 512))
            return chThdShouldTerminate() ? TERMINATED : READ_ERROR;
        exchange.put(buffer);
    }
    if (chThdShouldTerminate()) return TERMINATED;
    baseband::set_fifo_data(nullptr);

    while (!eof && !chThdShouldTerminate()) {
        auto* buffer = exchange.get();
        if (!buffer || chThdShouldTerminate()) return TERMINATED;
        if (!fill_buffer(buffer, buffer->capacity()))
            return chThdShouldTerminate() ? TERMINATED : READ_ERROR;
        exchange.put(buffer);
    }
    if (chThdShouldTerminate()) return TERMINATED;

    // Wait for all source buffers to be consumed before notifying the UI (which
    // disables TX). Then allow the FIR zero tail and four DMA slots to drain.
    while (config.fifo_buffers_empty->len() < config.buffer_count) {
        if (chThdShouldTerminate()) return TERMINATED;
        chThdSleepMilliseconds(1);
    }
    const auto rate = portapack::transmitter_model.sampling_rate();
    const auto drain_ms = rate ? (uint64_t{6 * 2048 * 1000} + rate - 1) / rate + 1 : 1;
    for (uint64_t elapsed = 0; elapsed < drain_ms; ++elapsed) {
        if (chThdShouldTerminate()) return TERMINATED;
        chThdSleepMilliseconds(1);
    }
    return END_OF_FILE;
}

// PCM only: publish exact valid bytes and retain the config until codec drain.
// No change to legacy or IQ reconstruction branches above.
uint32_t ReplayThread::run_pcm(BufferExchange& exchange) {
    audio::pcm::Input input;
    if (!audio::pcm::valid_format(pcm->sample_rate, pcm->bits_per_sample) ||
        !input.reset(pcm->source_samples * (pcm->bits_per_sample / 8), pcm->bits_per_sample / 8)) return READ_ERROR;
    auto fill = [&](StreamBuffer* buffer) {
        size_t used = 0;
        const auto status = input.fill(static_cast<uint8_t*>(buffer->data()), buffer->capacity(), used, [this](void* data, size_t count, size_t& actual) {
                auto result = reader->read(data, count);
                if (result.is_error()) return false;
                actual = result.value();
                return true; }, [] { return chThdShouldTerminate(); });
        if (status != audio::pcm::FillResult::Ready) return false;
        align_replay_buffer(buffer->data(), buffer->capacity(), used);
        buffer->set_size(used);
        return true;
    };
    // Including zero-length buffers is intentional: even a one-sample file
    // fully primes the existing exchange before the worker/DMA is started.
    while (!exchange.empty()) {
        if (chThdShouldTerminate()) return TERMINATED;
        auto* buffer = exchange.get_prefill();
        if (!buffer || !fill(buffer)) return chThdShouldTerminate() ? TERMINATED : READ_ERROR;
        if (!exchange.put(buffer)) return READ_ERROR;
    }
    if (!input.remaining()) {
        __DMB();
        pcm->producer_eof = 1;
    }
    if (chThdShouldTerminate()) return TERMINATED;
    baseband::set_fifo_data(nullptr);  // PAPL starts only after complete prefill.
    while (input.remaining()) {
        auto* buffer = exchange.get();  // Existing cancellable sleep/wakeup path.
        if (!buffer || chThdShouldTerminate()) return TERMINATED;
        if (!fill(buffer)) return chThdShouldTerminate() ? TERMINATED : READ_ERROR;
        if (!exchange.put(buffer)) return READ_ERROR;
    }
    __DMB();
    pcm->producer_eof = 1;
    while (!pcm->playback_done) {
        if (chThdShouldTerminate()) return TERMINATED;
        chThdSleepMilliseconds(1);
    }
    __DMB();
    return END_OF_FILE;
}
