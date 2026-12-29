/*
 * Copyright (C) 2026 Mayhem firmware contributors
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

#include "proc_m17.hpp"

#include "audio_dma.hpp"
#include "event_m4.hpp"
#include "hal.h"
#include "portapack_shared_memory.hpp"

extern "C" {
#include "tables.h"
uint32_t fixed_atan2(int32_t y, int32_t x);  // From codec2
}

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>

static_assert(m17::MAX_PACKET_PAYLOAD == M17RxEventMessage::MAX_PACKET_PAYLOAD,
              "Packet payload sizes must match");
static_assert(m17::LSF_BYTES + 1u + m17::MAX_SMS_TEXT + 1u <= sizeof(shared_memory.bb_data.data),
              "M17 TX SMS payload must fit in shared_memory.bb_data");
static_assert(m17::LSF_BYTES + m17::MAX_META_TEXT <= sizeof(shared_memory.bb_data.data),
              "M17 TX META payload must fit in shared_memory.bb_data");

namespace {

// Keep RX and TX worker bodies noinline so LTO does not sum their local stack frames;
// 4 KiB working area gives >2.5 KiB margin for Codec 2 + ChibiOS FPU IRQ frames.
WORKING_AREA(m17_c2_wa, 4096);

constexpr int32_t kQ15Shift = 15;
constexpr int32_t kQ15Half = 1 << (kQ15Shift - 1);
constexpr uint32_t kRssiMinQ3 = 48u;   // -50 dBFS floor in log2_q3
constexpr uint32_t kRssiMaxQ3 = 118u;  // 0 dBFS ceiling in log2_q3
constexpr uint32_t kRssiRangeQ3 = kRssiMaxQ3 - kRssiMinQ3;
constexpr uint32_t kRssiBase = 31u;  // Minimum ui::RSSI display value (0.4 V)
#ifdef PRALINE
constexpr uint32_t kRssiSpan = 155u;  // ui::RSSI raw_max (186, 2.4 V) - raw_min (31)
#else
constexpr uint32_t kRssiSpan = 140u;  // ui::RSSI raw_max (171, 2.2 V) - raw_min (31)
#endif
constexpr uint32_t kMicFirDcGain = 12u;
constexpr uint32_t kMicGainScale = 10u;
constexpr uint8_t kMaxRxBoostShift = 3u;
constexpr uint8_t kMaxMicGainX10 = 40u;
constexpr uint8_t kMaxMicShiftBits = 2u;

void append_crc16(uint8_t* buf, size_t len) {
    const uint16_t c = CRC_M17(buf, static_cast<uint16_t>(len));
    buf[len] = static_cast<uint8_t>(c >> 8);
    buf[len + 1u] = static_cast<uint8_t>(c & 0xFFu);
}

constexpr int16_t mic_mult_q10(uint8_t gain_x10, uint8_t shift) {
    // acc >> 11 has DC gain 12; fold gain_x10/10, codec shift, and /12 into Q10
    constexpr uint32_t kDenom = kMicFirDcGain * kMicGainScale;
    return static_cast<int16_t>(((static_cast<uint32_t>(gain_x10) << (m17::Q10_SHIFT + shift)) + (kDenom >> 1)) / kDenom);
}

// 15-tap symmetric WLS LPF (96 kHz -> 48 kHz) in Q15 with inverse sinc^3 CIC-16 droop compensation
// (combined CIC*LPF flat within +-0.055 dB to +-5.2 kHz, -85 dB alias stopband, DC sum = 32767)
constexpr int16_t kLpfHalfQ15[8] = {
    -101,
    -437,
    -832,
    -565,
    1224,
    4521,
    7901,
    9345};

// 18-tap symmetric WLS 24 kHz audio LPF (fc = 3.2 kHz, -38.5 dB stopband >= 5.4 kHz).
// Each 3x polyphase branch sums to exact 32768 (zero 8 kHz pattern tone).
constexpr int16_t kAudioLpfHalfQ15[9] = {
    898,
    2055,
    1366,
    -1968,
    -5377,
    -3839,
    5627,
    19706,
    30684};

// Exploit even symmetry of the 18-tap audio LPF: h[i] == h[17 - i].
constexpr int16_t audio_lpf_at(size_t idx) {
    return kAudioLpfHalfQ15[(idx >= 9u) ? (17u - idx) : idx];
}

// Compiler fence for single-producer/single-consumer ring indices shared with c2_worker.
__attribute__((always_inline)) inline void ring_release() {
    std::atomic_signal_fence(std::memory_order_release);
}
__attribute__((always_inline)) inline void ring_acquire() {
    std::atomic_signal_fence(std::memory_order_acquire);
}

// Fast 100% integer log2(mag) in Q3 (8 units = 1 octave = 6 dB, 0.75 dB resolution) via 1-cycle CLZ.
// Shared by both ui::Audio (-32..0 dBFS) and logarithmic in-channel ui::RSSI (~50 dB dynamic range).
uint32_t log2_q3(uint32_t mag) {
    if (mag == 0u) return 0u;
    const uint32_t msb = 31u - static_cast<uint32_t>(__builtin_clz(mag));
    const uint32_t frac = (msb >= 3u) ? ((mag >> (msb - 3u)) & 7u) : ((mag << (3u - msb)) & 7u);
    return (msb << 3) | frac;
}

// Map PCM magnitude (0..32767) on a -32..0 dBFS speech/VU window to ui::Audio's -96..0 range.
// 120 = log2_q3(32768) = 0 dBFS; 77 ~= -32 dBFS; * 9 >> 2 stretches 43 Q3 steps onto 96 dB.
int32_t pcm_to_meter_db(uint32_t mag) {
    if (mag >= static_cast<uint32_t>(INT16_MAX)) return 0;
    const int32_t l = static_cast<int32_t>(log2_q3(mag));
    if (l <= 77) return -96;
    return ((l - 120) * 9) >> 2;
}

// application_queue.push() uses non-blocking chMtxTryLock, so BasebandThread never blocks
// if it preempts the lower-priority worker thread. Returns false if dropped on contention.
bool push_audio_stats(uint32_t mean_abs, uint32_t peak) {
    // For speech, RMS ~= 1.25 * mean(|x|); keep rms_db <= max_db for ui::Audio
    const int32_t max_db = pcm_to_meter_db(peak);
    const int32_t rms_db = std::min(pcm_to_meter_db(mean_abs + (mean_abs >> 2)), max_db);
    const AudioStatisticsMessage msg{AudioStatistics{rms_db, max_db, 1}};
    return shared_memory.application_queue.push(msg);
}

void push_rssi_stats(uint8_t rssi) {
    const RSSIStatisticsMessage rssi_msg{RSSIStatistics{rssi, rssi, rssi, 1}};
    shared_memory.application_queue.push(rssi_msg);
}

}  // namespace

/* M17Processor **********************************************************/

M17Processor::M17Processor()
    : state_{}, u_{} {
    state_.mic_mult_q10 = mic_mult_q10(10u, 0u);  // x1.0
    state_.rx_boost_shift = 2u;                   // x4 (+12 dB)
    chBSemInit(&c2_sem_, TRUE);
}

M17Processor::~M17Processor() {
    if (bb_thread_) {
        bb_thread_->~BasebandThread();
        bb_thread_ = nullptr;
    }
    audio::dma::disable();
    if (state_.c2_thread) {
        state_.c2_shutdown = true;
        signal_c2();
        chThdWait(state_.c2_thread);
        state_.c2_thread = nullptr;
    }
}

__attribute__((noinline)) void M17Processor::signal_c2() {
    chBSemSignal(&c2_sem_);
}

msg_t M17Processor::c2_worker_entry(void* arg) {
    static_cast<M17Processor*>(arg)->c2_worker_loop();
    return 0;
}

// Decode one 40 ms M17 voice frame (two 20 ms / 160-sample Codec 2 3200 bps subframes = 320
// samples @ 8 kHz) into pcm_ring and publish post-boost VU stats. Kept noinline so pcm160[160]
// never overlaps M17Demodulator::handle_frame()'s soft_bits[368] on the worker stack.
__attribute__((noinline)) void M17Processor::decode_rx_codec2() {
    auto& rx = u_.rx;
    if (rx.c2_reset) {
        rx.c2_reset = false;
        codec2_decoder_init(&rx.c2_dec);
    }
    int16_t pcm160[CODEC2_SUBFRAME_SAMPLES];
    uint16_t peak = 0;
    uint32_t sum_abs = 0;
    for (size_t sub = 0; sub < 2u; sub++) {
        codec2_decode(&rx.c2_dec, pcm160, &rx.c2_buf[sub * CODEC2_SUBFRAME_BYTES]);
        uint32_t h = rx.pcm_head;
        const uint32_t tail = rx.pcm_tail;
        for (size_t i = 0; i < CODEC2_SUBFRAME_SAMPLES; i++) {
            const uint16_t av = static_cast<uint16_t>(std::abs(static_cast<int32_t>(pcm160[i])));
            if (av > peak) peak = av;
            sum_abs += av;
            if ((h - tail) < PCM_RING_SIZE) {
                rx.pcm_ring[h & PCM_RING_MASK] = pcm160[i];
                h++;
            }
        }
        ring_release();
        rx.pcm_head = h;
        // Pre-buffer 480 samples (60 ms = 1.5 frames) before starting DMA playout so worker decode
        // latency and Audio-PLL vs RF-TCXO jitter never underrun; flush immediately if EOT already arrived.
        // Re-read rx.pcm_tail in case BasebandThread drained mid-loop.
        if (!rx.audio_active && ((h - rx.pcm_tail) >= RX_PREBUF_SAMPLES || rx.eot_flush)) {
            rx.audio_active = true;
        }
    }
    if (rx.eot_flush) {
        rx.eot_flush = false;
        rx.c2_reset = true;
    }
    // Pass boosted VU stats to BasebandThread (matches feed_rx_audio() << rx_boost_shift boost).
    // 320 samples: mean_abs = (sum_abs / 320) << boost_shift ~= (sum_abs * 51) >> (14 - boost_shift) (-0.03 dB).
    const uint8_t boost_shift = state_.rx_boost_shift;
    rx.vu_mean = (sum_abs * 51u) >> (14u - boost_shift);
    rx.vu_peak = static_cast<uint32_t>(peak) << boost_shift;
    ring_release();
    rx.vu_ready = true;
}

// Worker thread RX step: drain 48 kHz FM samples from BasebandThread and run M17Demodulator
// (RRC, sync correlation, Golay LICH, Viterbi, CRC) at low priority so DMA never misses a buffer.
__attribute__((noinline)) void M17Processor::c2_rx_step() {
    auto& rx = u_.rx;
    while (!state_.c2_shutdown) {
        const uint32_t t = rx.fm_tail;
        if (t == rx.fm_head) break;
        ring_acquire();
        const int16_t fm_q10 = rx.fm_ring[t & FM_RING_MASK];
        ring_release();
        rx.fm_tail = t + 1u;

        rx.demod.process_sample(fm_q10);
        if (rx.c2_pending) {
            rx.c2_pending = false;
            decode_rx_codec2();
        }
    }
}

bool M17Processor::tx_needs_voice_frame() const {
    const auto& tx = u_.tx;
    const uint32_t queued = tx.sym_head - tx.sym_tail;
    return (queued < 2u) || (queued < TX_SYM_SLOTS && (tx.pcm_8k_head - tx.pcm_8k_tail) >= CODEC2_FRAME_SAMPLES);
}

// Worker thread TX step: encode 320-sample (40 ms) 8 kHz mic frames into 16-byte Codec 2
// payloads, frame with rotating LICH/META and 15-bit FN (FN_EOS on stop), and queue the
// trailing EOT marker once PTT is released.
__attribute__((noinline)) void M17Processor::c2_tx_step() {
    auto& tx = u_.tx;
    int16_t pcm160[CODEC2_SUBFRAME_SAMPLES];
    uint8_t c2_16[m17::STREAM_C2_BYTES];

    while (!state_.c2_shutdown && !tx.eof_queued) {
        // Keep sym_ring filled (2..3 frames ahead) so 4800-baud TX never underruns!
        if (!tx.stop_req && !tx_needs_voice_frame()) break;

        if (!tx.stop_req) {
            const uint32_t avail_8k = tx.pcm_8k_head - tx.pcm_8k_tail;
            // Bound mic ring backlog to one 40 ms frame to cap TX latency if the worker lags
            if (avail_8k > 2u * CODEC2_FRAME_SAMPLES) {
                tx.pcm_8k_tail = tx.pcm_8k_head - CODEC2_FRAME_SAMPLES;
            }
            int16_t last = tx.pcm_8k_last;
            for (size_t sub = 0; sub < 2u; sub++) {
                uint32_t t = tx.pcm_8k_tail;
                const uint32_t head = tx.pcm_8k_head;
                ring_acquire();
                for (size_t i = 0; i < CODEC2_SUBFRAME_SAMPLES; i++) {
                    if (t != head) {
                        last = tx.pcm_8k_ring[t & TX_PCM_RING_MASK];
                        t++;
                    }
                    pcm160[i] = last;  // Sample-hold pad if mic ring briefly underruns
                }
                ring_release();
                tx.pcm_8k_tail = t;
                codec2_encode(&tx.c2_enc, &c2_16[sub * CODEC2_SUBFRAME_BYTES], pcm160);
            }
            tx.pcm_8k_last = last;
        } else {
            memset(c2_16, 0, sizeof(c2_16));
        }

        int8_t* dst = nullptr;
        while ((dst = acquire_tx_sym_slot()) == nullptr && !state_.c2_shutdown) chThdSleepMilliseconds(2);
        if (!dst) break;

        // Re-check stop_req after encoding: if PTT was released mid-frame, mark this speech
        // frame directly with FN_EOS rather than appending an extra silent frame.
        const bool eos = tx.stop_req;
        const uint16_t fn_field = static_cast<uint16_t>((tx.fn & m17::FN_MASK) | (eos ? m17::FN_EOS : 0u));
        gen_frame_i8(dst, c2_16, FRAME_STR, &tx.lsf, tx.lich_cnt, fn_field);
        commit_tx_sym_slot();

        tx.fn = static_cast<uint16_t>((tx.fn + 1u) & m17::FN_MASK);
        if (++tx.lich_cnt >= m17::LICH_CHUNKS) {
            tx.lich_cnt = 0;
            if (tx.meta_blocks > 1u) {
                if (++tx.meta_idx >= tx.meta_blocks) tx.meta_idx = 0;
                load_tx_meta_block(tx.meta_idx);
            }
        }

        if (eos) {
            tx.stage = TxStage::Eot;
            while (!tx.eof_queued && !state_.c2_shutdown) {
                if (!feed_next_tx_frame()) chThdSleepMilliseconds(2);
            }
        }
    }
}

void M17Processor::c2_worker_loop() {
    while (!state_.c2_shutdown) {
        chBSemWait(&c2_sem_);
        if (state_.c2_shutdown) break;

        if (state_.mode == M17ConfigureMessage::Mode::Rx) {
            c2_rx_step();
        } else if (state_.mode == M17ConfigureMessage::Mode::TxVoice) {
            c2_tx_step();
        }
    }
}

int8_t* M17Processor::acquire_tx_sym_slot() {
    auto& tx = u_.tx;
    if ((tx.sym_head - tx.sym_tail) >= TX_SYM_SLOTS) return nullptr;
    return tx.sym_ring[tx.sym_head & TX_SYM_MASK];
}

void M17Processor::commit_tx_sym_slot() {
    ring_release();
    u_.tx.sym_head = u_.tx.sym_head + 1u;
}

__attribute__((noinline)) void M17Processor::push_rx_event(
    M17RxEventMessage::Kind kind,
    uint8_t flags) {
    rx_msg_.kind = kind;
    rx_msg_.flags = flags;
    // Retry state-changing events (LSF, Packet, EOT) briefly if the 2 KiB application_queue
    // fills during a transient M0 stall (e.g., SD I/O); StreamStatus is periodic and droppable.
    if (shared_memory.application_queue.push(rx_msg_) || kind == M17RxEventMessage::Kind::StreamStatus) return;
    for (uint8_t tries = 0; tries < 25u && !state_.c2_shutdown; tries++) {
        chThdSleepMilliseconds(1);
        if (shared_memory.application_queue.push(rx_msg_)) return;
    }
}

void M17Processor::on_lsf_cb(void* ctx, const uint8_t lsf[m17::LSF_BYTES], bool from_lich) {
    auto* self = static_cast<M17Processor*>(ctx);
    auto& rx = self->u_.rx;
    bool dst_ok = true;
    if (self->state_.rx_filter_enabled) {
        static constexpr uint8_t kAll[m17::CALLSIGN_BYTES] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        dst_ok = (memcmp(lsf, kAll, m17::CALLSIGN_BYTES) == 0) ||
                 (memcmp(lsf, self->state_.rx_my_call, m17::CALLSIGN_BYTES) == 0);
    }
    if (!dst_ok) {
        if (rx.dst_ok) on_eot_cb(ctx);
        rx.dst_ok = false;
        return;
    }
    rx.dst_ok = true;

    if (!from_lich) {
        // Drop unplayed pre-buffered samples if a short voice stream ended without EOT.
        // Race-free because BasebandThread only advances pcm_tail while audio_active is true.
        if (!rx.audio_active) rx.pcm_head = rx.pcm_tail;
        rx.c2_reset = true;
    }
    rx.status_div = 0;
    rx.eot_flush = false;
    rx.c2_voice = (m17::lsf_type(lsf) & m17::TYPE_VOICE_MODE_MASK) == m17::TYPE_STREAM_VOICE_3200;
    memcpy(self->rx_msg_.lsf, lsf, m17::LSF_BYTES);
    self->push_rx_event(M17RxEventMessage::Kind::Lsf, from_lich ? M17RxEventMessage::FLAG_LICH : 0);
}

void M17Processor::on_stream_cb(void* ctx, uint16_t fn, const uint8_t codec2_16[m17::STREAM_C2_BYTES]) {
    auto* self = static_cast<M17Processor*>(ctx);
    auto& rx = self->u_.rx;
    if (!rx.dst_ok) return;

    if (rx.c2_voice) {
        memcpy(rx.c2_buf, codec2_16, m17::STREAM_C2_BYTES);
        rx.c2_pending = true;
    }

    if (++rx.status_div >= RX_STATUS_DIV) {
        rx.status_div = 0;
        self->rx_msg_.frame_number = static_cast<uint16_t>(fn & 0x7FFFu);
        self->push_rx_event(M17RxEventMessage::Kind::StreamStatus);
    }
}

void M17Processor::on_packet_cb(void* ctx, const uint8_t* payload, size_t len, bool crc_ok) {
    auto* self = static_cast<M17Processor*>(ctx);
    if (!self->u_.rx.dst_ok) return;

    len = std::min<size_t>(len, M17RxEventMessage::MAX_PACKET_PAYLOAD);
    self->rx_msg_.packet.len = static_cast<uint16_t>(len);
    memcpy(self->rx_msg_.packet.data, payload, len);
    self->push_rx_event(M17RxEventMessage::Kind::Packet,
                        crc_ok ? M17RxEventMessage::FLAG_CRC_OK : 0);
}

void M17Processor::on_eot_cb(void* ctx) {
    auto* self = static_cast<M17Processor*>(ctx);
    auto& rx = self->u_.rx;
    const bool was_ok = rx.dst_ok;
    // Flush any remaining pre-buffered or pending-decode speech samples; feed_rx_audio() auto-mutes on drain.
    rx.eot_flush = rx.c2_pending;
    if (!rx.c2_pending) rx.c2_reset = true;
    if (rx.pcm_head != rx.pcm_tail) rx.audio_active = true;
    rx.dst_ok = !self->state_.rx_filter_enabled;
    if (!was_ok) return;

    self->push_rx_event(M17RxEventMessage::Kind::EndOfTx);
}

void M17Processor::start_c2_worker() {
    // Below BasebandThread (NORMALPRIO + 20), RSSIThread (+10), and EventDispatcher (NORMALPRIO).
    state_.c2_thread = chThdCreateStatic(m17_c2_wa, sizeof(m17_c2_wa), NORMALPRIO - 10, c2_worker_entry, this);
}

void M17Processor::start_bb_thread(baseband::Direction dir) {
    bb_thread_ = new (bb_storage_) BasebandThread(RF_FS, this, dir, true);
}

void M17Processor::start_rx() {
    memset(&u_.rx, 0, sizeof(u_.rx));
    state_.mode = M17ConfigureMessage::Mode::Rx;
    u_.rx.dst_ok = !state_.rx_filter_enabled;
    m17::M17Demodulator::Callbacks cb{this, on_lsf_cb, on_stream_cb, on_packet_cb, on_eot_cb};
    u_.rx.demod.set_callbacks(cb);

    u_.rx.c2_reset = true;
    audio::dma::init_audio_out();
    push_audio_stats(0u, 0u);
    start_c2_worker();
    start_bb_thread(baseband::Direction::Receive);
}

void M17Processor::load_tx_meta_block(uint8_t block_idx) {
    auto& tx = u_.tx;
    tx.meta_blocks = m17::encode_meta_text_block(
        reinterpret_cast<const char*>(tx.payload), tx.payload_len, block_idx, tx.lsf.meta);
    append_crc16(reinterpret_cast<uint8_t*>(&tx.lsf), m17::LSF_BODY_BYTES);
}

void M17Processor::init_tx(M17ConfigureMessage::Mode mode, uint16_t payload_len, size_t max_len) {
    memset(&u_.tx, 0, sizeof(u_.tx));
    auto& tx = u_.tx;
    tx.dev_48k_idx = m17::RRC_SPS;
    tx.sym_idx = SYM_PER_FRA;
    state_.mode = mode;
    memcpy(&tx.lsf, shared_memory.bb_data.data, m17::LSF_BYTES);
    append_crc16(reinterpret_cast<uint8_t*>(&tx.lsf), m17::LSF_BODY_BYTES);
    tx.payload_len = std::min<size_t>(payload_len, max_len);
    memcpy(tx.payload, &shared_memory.bb_data.data[m17::LSF_BYTES], tx.payload_len);
    // Reset RX RSSI and audio bars so pre-TX levels do not stay frozen during TX
    push_rssi_stats(kRssiBase);
    push_audio_stats(0u, 0u);
    feed_next_tx_frame();
    feed_next_tx_frame();
}

void M17Processor::start_tx_voice(uint16_t meta_len) {
    init_tx(M17ConfigureMessage::Mode::TxVoice, meta_len, m17::MAX_META_TEXT);
    auto& tx = u_.tx;
    if (tx.payload_len > 0u) load_tx_meta_block(0u);
    feed_next_tx_frame();  // LSF frame after the 2 preamble frames queued by init_tx()

    // LSF already carried META block 0; preload block 1 so the first stream superframe's LICH
    // delivers block 1 immediately instead of repeating block 0 for 240 ms.
    if (tx.meta_blocks > 1u) {
        tx.meta_idx = 1u;
        load_tx_meta_block(1u);
    }

    codec2_encoder_init(&tx.c2_enc);
    // Pre-seed 160 samples (20 ms) of silence so pcm_8k_ring stays centered against Audio-PLL vs RF-clock jitter
    tx.pcm_8k_head = CODEC2_SUBFRAME_SAMPLES;
    start_c2_worker();

    audio::dma::init_audio_in();
    start_bb_thread(baseband::Direction::Transmit);
}

void M17Processor::start_tx_packet(uint16_t payload_len) {
    init_tx(M17ConfigureMessage::Mode::TxPacket, payload_len, MAX_TX_PAYLOAD - m17::CRC_BYTES);
    auto& tx = u_.tx;
    append_crc16(tx.payload, tx.payload_len);
    tx.payload_len += m17::CRC_BYTES;
    start_bb_thread(baseband::Direction::Transmit);
}

// Unified TX framing state machine:
//   Preamble1..2: 2x 40 ms Preamble (80 ms AFC/AGC lock for both Voice and Packet)
//   Lsf:          40 ms Link Setup Frame
//   Payload:      Packet chunks here (Voice frames are queued via c2_tx_step)
//   Eot:          40 ms End of Transmission marker
bool M17Processor::feed_next_tx_frame() {
    int8_t* dst = acquire_tx_sym_slot();
    if (!dst) return false;

    auto& tx = u_.tx;
    switch (tx.stage) {
        case TxStage::Preamble1:
        case TxStage::Preamble2: {
            uint32_t cnt = 0;
            gen_preamble_i8(dst, &cnt, PREAM_LSF);
            tx.stage = (tx.stage == TxStage::Preamble1) ? TxStage::Preamble2 : TxStage::Lsf;
            break;
        }
        case TxStage::Lsf:
            gen_frame_i8(dst, nullptr, FRAME_LSF, &tx.lsf, 0, 0);
            tx.stage = TxStage::Payload;
            break;
        case TxStage::Payload: {
            if (state_.mode != M17ConfigureMessage::Mode::TxPacket) return false;
            uint8_t frame_data[m17::PACKET_CHUNK_BYTES + 1u]{};
            const size_t rem = tx.payload_len - tx.pkt_pos;
            const bool is_last = (rem <= m17::PACKET_CHUNK_BYTES);
            const size_t copy_n = is_last ? rem : m17::PACKET_CHUNK_BYTES;
            memcpy(frame_data, &tx.payload[tx.pkt_pos], copy_n);
            const uint8_t meta_n = is_last ? static_cast<uint8_t>(rem) : tx.pkt_fn;
            frame_data[m17::PACKET_CHUNK_BYTES] = static_cast<uint8_t>(
                (is_last ? m17::PACKET_TRAILER_EOF : 0u) |
                ((meta_n & m17::PACKET_TRAILER_FN_MASK) << m17::PACKET_TRAILER_FN_SHIFT));
            gen_frame_i8(dst, frame_data, FRAME_PKT, &tx.lsf, 0, 0);
            tx.pkt_pos += copy_n;
            if (is_last) {
                tx.stage = TxStage::Eot;
            } else {
                tx.pkt_fn++;
            }
            break;
        }
        case TxStage::Eot: {
            uint32_t cnt = 0;
            gen_eot_i8(dst, &cnt);
            tx.stage = TxStage::Done;
            break;
        }
        default:
            return false;
    }

    commit_tx_sym_slot();
    if (tx.stage == TxStage::Done) tx.eof_queued = true;
    return true;
}

void M17Processor::feed_rx_audio() {
    auto& rx = u_.rx;
    if (rx.vu_ready) {
        ring_acquire();
        const uint32_t mean = rx.vu_mean;
        const uint32_t peak = rx.vu_peak;
        rx.vu_ready = false;
        rx.vu_clear_pending = false;
        push_audio_stats(mean, peak);
    } else if (rx.vu_clear_pending && push_audio_stats(0u, 0u)) {
        rx.vu_clear_pending = false;
    }

    // Feed 24 kHz audio DMA buffer (32 stereo samples/callback @ 750 Hz, 3x upsampled from 8 kHz Codec 2)
    auto abuf = audio::dma::tx_empty_buffer();
    if (!abuf.p) return;

    if (!rx.audio_active) {
        memset(abuf.p, 0, abuf.count * sizeof(*abuf.p));
        return;
    }

    const uint8_t boost_shift = state_.rx_boost_shift;  // Selectable 1x/2x/4x/8x Codec 2 boost into soft-knee limiter
    constexpr int32_t kLimiterKnee = 16384;             // 0.5 FS soft-knee onset
    constexpr int32_t kLimiterSpan = 32768;             // Input headroom above knee where slope reaches 0
    constexpr int32_t kLimiterShift = 16;               // log2(2 * kLimiterSpan)

    for (size_t i = 0; i < abuf.count; i++) {
        // 3x polyphase upsampler (8 kHz -> 24 kHz): shift in a new 8 kHz sample at phase 0,
        // then evaluate the 6-tap branch (6 * 3 = 18 taps, each branch sums to 32768 = 2^15).
        if (rx.upsamp_phase == 0u) {
            const uint32_t tail = rx.pcm_tail;
            if (tail == rx.pcm_head) {
                rx.audio_active = false;
                memset(rx.upsamp_hist, 0, sizeof(rx.upsamp_hist));
                memset(&abuf.p[i], 0, (abuf.count - i) * sizeof(*abuf.p));
                rx.vu_clear_pending = !push_audio_stats(0u, 0u);
                return;
            }
            ring_acquire();
            for (size_t k = AUDIO_UPSAMP_TAPS - 1u; k > 0u; k--) rx.upsamp_hist[k] = rx.upsamp_hist[k - 1u];
            rx.upsamp_hist[0] = rx.pcm_ring[tail & PCM_RING_MASK];
            ring_release();
            rx.pcm_tail = tail + 1u;
        }
        int32_t acc = 0;
        for (size_t k = 0; k < AUDIO_UPSAMP_TAPS; k++) {
            acc += static_cast<int32_t>(rx.upsamp_hist[k]) * audio_lpf_at(rx.upsamp_phase + k * AUDIO_UPSAMP_FACTOR);
        }
        const int32_t smp = (acc + kQ15Half) >> kQ15Shift;
        rx.upsamp_phase = (rx.upsamp_phase == AUDIO_UPSAMP_FACTOR - 1u)
                              ? 0u
                              : static_cast<uint8_t>(rx.upsamp_phase + 1u);
        // C1-smooth quadratic soft-knee limiter: K + d - d^2 / (2*S) smoothly compresses
        // [0.5 FS .. 1.5 FS] -> [0.5 FS .. 1.0 FS] (unit slope at K=16384, zero slope at d=S=32768)
        const int32_t x = smp * (1 << boost_shift);
        int32_t ax = std::abs(x);
        if (ax > kLimiterKnee) {
            const int32_t d = ax - kLimiterKnee;
            ax = (d >= kLimiterSpan)
                     ? INT16_MAX
                     : std::min<int32_t>(kLimiterKnee + d - ((d * d) >> kLimiterShift), INT16_MAX);
        }
        const int16_t s16 = static_cast<int16_t>((x < 0) ? -ax : ax);
        abuf.p[i].left = s16;
        abuf.p[i].right = s16;
    }
}

void M17Processor::update_rx_rssi(int32_t ch_mag) {
    auto& rx = u_.rx;
    // Logarithmic in-channel RF S-meter (~11.7 Hz over 64 blocks = 4096 post-LPF samples):
    // Maps log2_q3(mean(|fi|+|fq|)) from kRssiMinQ3 (-50 dBFS) .. kRssiMaxQ3 (0 dBFS) onto ui::RSSI's full span.
    rx.rssi_acc += static_cast<uint32_t>(ch_mag >> 6);
    if (++rx.rssi_cnt >= 64u) {
        const uint32_t norm = std::clamp<uint32_t>(log2_q3(rx.rssi_acc >> 6), kRssiMinQ3, kRssiMaxQ3) - kRssiMinQ3;
        const uint32_t scaled = (kRssiSpan == 2u * kRssiRangeQ3)
                                    ? (norm << 1)
                                    : ((norm * kRssiSpan + (kRssiRangeQ3 >> 1)) / kRssiRangeQ3);
        push_rssi_stats(static_cast<uint8_t>(kRssiBase + scaled));
        rx.rssi_acc = 0;
        rx.rssi_cnt = 0;
    }
}

void M17Processor::execute_rx(const buffer_c8_t& buffer) {
    auto& rx = u_.rx;
    // ReceiverModel tunes LO to target_freq - fs/4 (-384 kHz), placing the desired signal
    // at +fs/4 (+384 kHz). Translate by -fs/4 ({1, -j, -1, +j}) directly into the 3rd-order
    // CIC /16 (which also puts HackRF's DC spike onto a CIC null at -384 kHz!), then
    // 15-tap WLS LPF /2 (48 kHz) -> integer fixed_atan2 FM discriminator -> fm_ring for c2_worker.
    uint32_t i1 = rx.cic_i1, i2 = rx.cic_i2, i3 = rx.cic_i3;
    uint32_t q1 = rx.cic_q1, q2 = rx.cic_q2, q3 = rx.cic_q3;
    uint32_t fm_h = rx.fm_head;
    const uint32_t fm_t = rx.fm_tail;
    int32_t ch_mag = 0;

    for (size_t base = 0; base < buffer.count; base += 16u) {
        const auto* p = &buffer.p[base];
        // -fs/4 rotation {1, -j, -1, +j} -> (I,Q), (Q,-I), (-I,-Q), (-Q,I) into 3 cascaded
        // modulo-2^32 CIC integrators (2's-complement wrap is exact across comb subtraction)
        auto cic_step = [&](int32_t re, int32_t im) __attribute__((always_inline)) {
            i1 += static_cast<uint32_t>(re);
            i2 += i1;
            i3 += i2;
            q1 += static_cast<uint32_t>(im);
            q2 += q1;
            q3 += q2;
        };
        for (size_t k = 0; k < 16u; k += 4u) {
            cic_step(p[k].real(), p[k].imag());
            cic_step(p[k + 1].imag(), -p[k + 1].real());
            cic_step(-p[k + 2].real(), -p[k + 2].imag());
            cic_step(-p[k + 3].imag(), p[k + 3].real());
        }

        // 3-stage CIC comb at 96 kHz (decimation R = 16, DC gain R^3 = 4096)
        const uint32_t di1 = i3 - rx.cic_ci1;
        rx.cic_ci1 = i3;
        const uint32_t di2 = di1 - rx.cic_ci2;
        rx.cic_ci2 = di1;
        const uint32_t di3 = di2 - rx.cic_ci3;
        rx.cic_ci3 = di2;

        const uint32_t dq1 = q3 - rx.cic_cq1;
        rx.cic_cq1 = q3;
        const uint32_t dq2 = dq1 - rx.cic_cq2;
        rx.cic_cq2 = dq1;
        const uint32_t dq3 = dq2 - rx.cic_cq3;
        rx.cic_cq3 = dq2;

        // Scale CIC-16 output (max |di3| <= 128 * 16^3 = 524288) by >> 5 -> [-16384, +16384]
        const size_t lp = rx.lpf_pos + LPF_TAPS;
        const int16_t vi = static_cast<int16_t>(static_cast<int32_t>(di3) >> 5);
        const int16_t vq = static_cast<int16_t>(static_cast<int32_t>(dq3) >> 5);
        rx.lpf_i[rx.lpf_pos] = vi;
        rx.lpf_i[lp] = vi;
        rx.lpf_q[rx.lpf_pos] = vq;
        rx.lpf_q[lp] = vq;

        // /2 decimation (96 kHz -> 48 kHz) via 15-tap symmetric WLS LPF (double-buffered
        // delay line, pre-added symmetric pairs around center tap 7)
        if ((rx.lpf_decim ^= 1u) == 0u) {
            constexpr size_t kLpfHalf = LPF_TAPS / 2u;
            int32_t fi_acc = static_cast<int32_t>(rx.lpf_i[lp - kLpfHalf]) * kLpfHalfQ15[kLpfHalf];
            int32_t fq_acc = static_cast<int32_t>(rx.lpf_q[lp - kLpfHalf]) * kLpfHalfQ15[kLpfHalf];
            const int16_t* ia = &rx.lpf_i[lp];
            const int16_t* ib = &rx.lpf_i[lp - (LPF_TAPS - 1u)];
            const int16_t* qa = &rx.lpf_q[lp];
            const int16_t* qb = &rx.lpf_q[lp - (LPF_TAPS - 1u)];
            for (size_t t = 0; t < kLpfHalf; t++) {
                fi_acc += (static_cast<int32_t>(ia[-static_cast<ptrdiff_t>(t)]) + ib[t]) * kLpfHalfQ15[t];
                fq_acc += (static_cast<int32_t>(qa[-static_cast<ptrdiff_t>(t)]) + qb[t]) * kLpfHalfQ15[t];
            }
            const int32_t fi = (fi_acc + kQ15Half) >> kQ15Shift;
            const int32_t fq = (fq_acc + kQ15Half) >> kQ15Shift;
            ch_mag += std::abs(fi) + std::abs(fq);  // L1 envelope for in-channel RSSI

            // Conjugate-product FM discriminator: z[n] * conj(z[n-1])
            const int32_t d_re = fi * rx.fm_prev_i + fq * rx.fm_prev_q;
            const int32_t d_im = fq * rx.fm_prev_i - fi * rx.fm_prev_q;
            rx.fm_prev_i = fi;
            rx.fm_prev_q = fq;

            // fixed_atan2 full turn = 2^32 = 48 kHz; Q10 (1024 = 800 Hz) = angle * 60 * 1024 / 2^32 = angle * 15 / 2^20
            const int32_t angle = static_cast<int32_t>(fixed_atan2(d_im, d_re));
            const int16_t fm_q10 = static_cast<int16_t>(((angle >> 12) * 15 + 128) >> 8);
            if ((fm_h - fm_t) < FM_RING_SIZE) {
                rx.fm_ring[fm_h & FM_RING_MASK] = fm_q10;
                fm_h++;
            }
        }

        if (++rx.lpf_pos >= LPF_TAPS) rx.lpf_pos = 0;
    }

    rx.cic_i1 = i1;
    rx.cic_i2 = i2;
    rx.cic_i3 = i3;
    rx.cic_q1 = q1;
    rx.cic_q2 = q2;
    rx.cic_q3 = q3;
    ring_release();
    rx.fm_head = fm_h;
    signal_c2();

    feed_rx_audio();
    update_rx_rssi(ch_mag);
}

// TX mic chain (24 kHz -> 8 kHz): DMA right channel -> 45 Hz DC blocker -> 18-tap symmetric
// WLS anti-alias FIR /3 -> gain & codec shift -> 8 kHz ring buffer + 31 Hz VU meter.
void M17Processor::capture_tx_mic() {
    auto& tx = u_.tx;
    if (tx.stop_req) {
        if (!tx.vu_cleared && push_audio_stats(0u, 0u)) {
            tx.vu_cleared = true;
        }
        return;
    }

    auto abuf = audio::dma::rx_empty_buffer();
    if (abuf.p && abuf.p != tx.last_rx_abuf) {
        tx.last_rx_abuf = abuf.p;
        for (size_t i = 0; i < abuf.count; i++) {
            const int32_t raw = abuf.p[i].right;
            // 1-pole DC blocker (fc ~ 45 Hz @ 24 kHz): y_q8 = (x - prev_x)*256 + (253/256)*prev_y_q8
            // Q8 state avoids the negative arithmetic-shift limit cycle of integer >> 8.
            const int32_t dc_y_q8 =
                (raw - tx.mic_dc_x) * 256 + tx.mic_dc_y_q8 - ((tx.mic_dc_y_q8 * 3 + 128) >> 8);
            tx.mic_dc_x = raw;
            tx.mic_dc_y_q8 = dc_y_q8;

            const int16_t s_dc = static_cast<int16_t>(__SSAT((dc_y_q8 + 128) >> 8, 16));
            const size_t mp = static_cast<size_t>(tx.mic_fir_pos) + MIC_FIR_TAPS;
            tx.mic_fir[tx.mic_fir_pos] = s_dc;
            tx.mic_fir[mp] = s_dc;
            if (++tx.mic_fir_pos >= MIC_FIR_TAPS) tx.mic_fir_pos = 0;

            if (++tx.mic_decim_cnt >= AUDIO_UPSAMP_FACTOR) {
                tx.mic_decim_cnt = 0;
                // Evaluate 18-tap symmetric WLS anti-alias FIR only at the 8 kHz decimated rate
                // (reuses kAudioLpfHalfQ15, fc = 3.2 kHz, -38.5 dB stopband >= 5.4 kHz, DC sum = 3 * 32768)
                int32_t acc = 0;
                const int16_t* ma = &tx.mic_fir[mp];
                const int16_t* mb = &tx.mic_fir[mp - (MIC_FIR_TAPS - 1u)];
                for (size_t t = 0; t < MIC_FIR_TAPS / 2u; t++) {
                    // >> 2 per folded pair prevents int32_t overflow across 9 taps
                    acc += ((static_cast<int32_t>(ma[-static_cast<ptrdiff_t>(t)]) + mb[t]) * kAudioLpfHalfQ15[t]) >> 2;
                }
                // acc >> 11 has DC gain 12; mic_mult_q10 folds user gain, codec shift, and /12 into Q10
                const int32_t s = __SSAT(((acc >> 11) * state_.mic_mult_q10 + (m17::Q10_ONE >> 1)) >> m17::Q10_SHIFT, 16);

                const uint16_t av = static_cast<uint16_t>(std::abs(s));
                if (av > tx.vu_peak) tx.vu_peak = av;
                tx.vu_sum += av;
                tx.vu_cnt++;

                const uint32_t h = tx.pcm_8k_head;
                if ((h - tx.pcm_8k_tail) < TX_PCM_RING_SIZE) {
                    tx.pcm_8k_ring[h & TX_PCM_RING_MASK] = static_cast<int16_t>(s);
                    ring_release();
                    tx.pcm_8k_head = h + 1u;
                }
            }
        }
    }

    if (tx_needs_voice_frame()) {
        signal_c2();
    }

    if (tx.vu_cnt >= 256u) {
        // 256 samples @ 8 kHz = 32 ms (~31 Hz): drive the same ui::Audio bar used on RX
        push_audio_stats(tx.vu_sum >> 8, tx.vu_peak);
        tx.vu_sum = 0;
        tx.vu_peak = 0;
        tx.vu_cnt = 0;
    }
}

// Feed the next 4FSK symbol into the RRC pulse shaper; returns false once EOT + RRC tail have aired.
bool M17Processor::next_tx_symbol() {
    auto& tx = u_.tx;
    int8_t sym = 0;
    if (tx.sym_idx >= SYM_PER_FRA) {
        if (tx.sym_tail == tx.sym_head) {
            if (!tx.eof_queued) {
                memset(tx.dev_48k_q10, 0, sizeof(tx.dev_48k_q10));
                tx.dev_48k_idx = 0;
                return true;
            }
            // Flush the 81-tap RRC pulse shaper (RRC_POLY_LEN - 1 = 8 zero symbols) before muting IQ
            if (tx.tail_syms >= m17::RRC_POLY_LEN - 1u) return false;
            tx.tail_syms++;
        } else {
            ring_acquire();
            tx.sym_idx = 0;
        }
    }
    if (tx.sym_idx < SYM_PER_FRA) {
        sym = tx.sym_ring[tx.sym_tail & TX_SYM_MASK][tx.sym_idx++];
        if (tx.sym_idx >= SYM_PER_FRA) {
            ring_release();
            tx.sym_tail = tx.sym_tail + 1u;
        }
    }
    tx.rrc.push_symbol(sym, tx.dev_48k_q10);
    tx.dev_48k_idx = 0;
    return true;
}

void M17Processor::execute_tx(const buffer_c8_t& buffer) {
    auto& tx = u_.tx;
    if (state_.mode == M17ConfigureMessage::Mode::TxVoice) {
        capture_tx_mic();
    } else if (state_.mode == M17ConfigureMessage::Mode::TxPacket) {
        if (!tx.eof_queued && (tx.sym_head - tx.sym_tail) < 2u) {
            feed_next_tx_frame();
        }
    }

    // buffer.count (2048) is an exact multiple of TX_IQ_PER_48K (32), so each outer
    // iteration emits 32 IQ samples using pure integer linear phase interpolation.
    uint32_t phase = tx.phase;
    int32_t prev_step = tx.prev_step;
    auto* out = buffer.p;

    for (size_t base = 0; base < buffer.count; base += TX_IQ_PER_48K) {
        if (tx.dev_48k_idx >= m17::RRC_SPS && !next_tx_symbol()) {
            memset(static_cast<void*>(&out[base]), 0, (buffer.count - base) * sizeof(*out));
            tx.phase = phase;
            tx.prev_step = prev_step;
            if (!tx.done_sent) {
                if (tx.drain_bufs < TX_DRAIN_BUFFERS) ++tx.drain_bufs;
                if (tx.drain_bufs >= TX_DRAIN_BUFFERS) {
                    // Flush trailing zero-IQ buffers so final EOT symbols clear HackRF DMA before notifying M0
                    TXProgressMessage msg{};
                    msg.done = true;
                    tx.done_sent = shared_memory.application_queue.push(msg);
                }
            }
            return;
        }

        // Convert Q10 deviation (1024 = 800 Hz) to 32-bit NCO step @ 1.536 Msps:
        // step / f_q10 = (800 / 1024) * (2^32 / 1536000) = 32768 / 15 = 139810.133 / 64 (0.95 ppm)
        const int32_t target_step = (static_cast<int32_t>(tx.dev_48k_q10[tx.dev_48k_idx++]) * 139810 + 32) >> 6;
        // 32x linear frequency interpolation (48 kHz -> 1.536 Msps) suppresses 48 kHz ZOH images
        int32_t step = prev_step;
        const int32_t dstep = (target_step - prev_step + 16) >> 5;
        prev_step = target_step;

        auto* p = &out[base];
        for (size_t sub = 0; sub < TX_IQ_PER_48K; sub++) {
            step += dstep;
            phase += static_cast<uint32_t>(step);
            // Top 10 bits of 32-bit phase index the 1024-entry Q15 cos/sin table; >> 8 yields int8_t IQ
            const int32_t cs = c2m_cos_sin_at(phase >> 22);
            p[sub] = {static_cast<int8_t>(cos_q15(cs) >> 8), static_cast<int8_t>(sin_q15(cs) >> 8)};
        }
    }

    tx.phase = phase;
    tx.prev_step = prev_step;
}

void M17Processor::execute(const buffer_c8_t& buffer) {
    if (state_.mode == M17ConfigureMessage::Mode::Rx) {
        execute_rx(buffer);
    } else if (state_.mode == M17ConfigureMessage::Mode::TxVoice ||
               state_.mode == M17ConfigureMessage::Mode::TxPacket) {
        execute_tx(buffer);
    } else {
        memset(static_cast<void*>(buffer.p), 0, buffer.count * sizeof(*buffer.p));
    }
}

void M17Processor::on_message(const Message* const msg) {
    if (msg->id != Message::ID::M17Configure) return;
    using Mode = M17ConfigureMessage::Mode;
    const auto& m = *static_cast<const M17ConfigureMessage*>(msg);

    switch (m.mode) {
        case Mode::TxStop:
            if (state_.mode == Mode::TxVoice) {
                u_.tx.stop_req = true;
                signal_c2();
            }
            break;

        case Mode::RxBoost:
            state_.rx_boost_shift = std::min<uint8_t>(m.rx_boost_shift, kMaxRxBoostShift);
            break;

        case Mode::Rx:
            if (state_.mode == Mode::Idle) {
                memcpy(state_.rx_my_call, shared_memory.bb_data.data, m17::CALLSIGN_BYTES);
                state_.rx_filter_enabled = (m.rx_filter_enabled != 0u);
                state_.rx_boost_shift = std::min<uint8_t>(m.rx_boost_shift, kMaxRxBoostShift);
                start_rx();
            }
            break;

        case Mode::TxVoice:
            if (state_.mode == Mode::Idle) {
                const uint8_t gain_x10 = std::min<uint8_t>(m.mic_gain_x10, kMaxMicGainX10);
                const uint8_t shift = std::min<uint8_t>(m.mic_shift_bits, kMaxMicShiftBits);
                state_.mic_mult_q10 = mic_mult_q10(gain_x10, shift);
                start_tx_voice(m.tx_payload_len);
            }
            break;

        case Mode::TxPacket:
            if (state_.mode == Mode::Idle) {
                start_tx_packet(m.tx_payload_len);
            }
            break;

        default:
            break;
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<M17Processor>()};
    event_dispatcher.run();
    return 0;
}
