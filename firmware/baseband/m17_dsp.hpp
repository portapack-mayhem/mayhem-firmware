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

/* Integer Q10/Q15 M17 4FSK baseband DSP: polyphase RRC TX pulse shaper
 * and RX matched filter, syncword correlator, LICH/LSF/stream/packet frame
 * decoder backed by libm17. */

#ifndef __M17_DSP_H__
#define __M17_DSP_H__

#include <cstddef>
#include <cstdint>

#include "m17_common.hpp"
#include "libm17/m17.h"

namespace m17 {

static_assert(sizeof(lsf_t) == LSF_BYTES, "lsf_t must be 30 packed bytes");

// Unified fixed-point representation: Q10 (1.0 = 1024 = 800 Hz; ideal symbols: +-1024, +-3072)
constexpr int32_t Q10_SHIFT = 10;
constexpr int32_t Q10_ONE = 1 << Q10_SHIFT;

// RRC filter parameters (48 kHz, 4800 baud, alpha = 0.5, span = 8 symbols)
constexpr size_t RRC_SPS = 10;
constexpr size_t RRC_TAPS = 81;
constexpr size_t RRC_POLY_LEN = 9;

// 4FSK RRC pulse shaper (TX) using Q15 RRC taps -> Q10 frequency deviation output.
class RrcTxFilter {
   public:
    void reset();
    // Push one symbol in {-3,-1,+1,+3} and generate RRC_SPS (10) Q10 samples at 48 kHz (1024 = 800 Hz).
    void push_symbol(int8_t sym, int16_t out_q10[RRC_SPS]);

   private:
    // Circular symbol history and write cursor for polyphase RRC filtering
    int8_t sym_hist_[RRC_POLY_LEN];
    size_t pos_;
};

// M17 RX Demodulator + Frame Decoder backed by libm17 (48 kHz Q10 FM discriminator input).
class M17Demodulator {
   public:
    struct Callbacks {
        void* ctx;
        void (*on_lsf)(void* ctx, const uint8_t lsf[LSF_BYTES], bool from_lich);
        void (*on_stream)(void* ctx, uint16_t fn, const uint8_t codec2_16[STREAM_C2_BYTES]);
        void (*on_packet)(void* ctx, const uint8_t* payload, size_t len, bool crc_ok);
        void (*on_eot)(void* ctx);
    };

    void reset();
    void set_callbacks(const Callbacks& cb) { cb_ = cb; }

    // Process one 48 kHz FM discriminator sample in Q10 (1024 = 800 Hz; ideal symbols: +-1024, +-3072).
    void process_sample(int16_t fm_q10);

   private:
    enum class SyncKind : uint8_t { None = 0,
                                    Lsf = 1,
                                    Stream = 2,
                                    Packet = 3,
                                    Eot = 4 };
    enum class LinkState : uint8_t { Idle = 0,
                                     Stream = 1,
                                     Packet = 2 };
    enum class RxPhase : uint8_t { Acquire = 0,
                                   TrackSync = 1,
                                   Collect = 2 };

    struct SyncCandidate {
        SyncKind kind;
        int16_t score;
        int16_t dc;
        int16_t gain;
    };

    // Hot RX state machine, sync/LICH tracking, and frame/packet counters (first for compact Thumb-2 offsets)
    RxPhase rx_phase_;
    bool lsf_valid_;
    SyncKind active_kind_;
    LinkState link_state_;
    uint8_t gap_samples_;
    uint8_t track_best_gap_;
    uint8_t missed_syncs_;
    uint8_t lich_mask_;      // LICH chunks collected towards lich_lsf_ (bit n = counter n)
    uint8_t lich_cur_mask_;  // Subset of lich_mask_ received in the current superframe
    uint8_t bad_frames_;
    uint8_t pkt_expected_fn_;

    // Locked DC/gain tracking, pending sync peak, filter/symbol cursors, and packet length
    int16_t active_dc_;
    int16_t active_gain_;
    SyncCandidate pending_;
    int pending_countdown_;
    int32_t active_inv_gain_q14_;
    int32_t dc_err_acc_;
    int32_t gain_err_acc_;
    size_t rrc_pos_;
    size_t sync_pos_;
    size_t sym_delay_;
    size_t sym_count_;
    uint32_t idle_samples_;
    size_t pkt_len_;

    Callbacks cb_;

    // Active LSF and in-progress LICH reassembly buffers
    uint8_t lsf_[LSF_BYTES];
    uint8_t lich_lsf_[LSF_BYTES];

    // Packet reassembly buffer (matches M17RxEventMessage::MAX_PACKET_PAYLOAD)
    uint8_t pkt_buf_[MAX_PACKET_PAYLOAD];

    // Doubled 81-tap Q10 RRC matched filter, 80-sample sync window, payload symbols, and Viterbi workspace
    int16_t rrc_buf_[RRC_TAPS * 2];
    static constexpr size_t SYNC_WIN = SYM_PER_SWD * RRC_SPS;
    int16_t sync_buf_[SYNC_WIN * 2];
    int16_t pld_symbs_[SYM_PER_PLD];
    viterbi_ctx_t vctx_;

    int16_t run_rrc(int16_t x_q10);
    SyncCandidate correlate_sync() const;
    void start_collecting(const SyncCandidate& cand, size_t delay, bool smooth);
    void commit_pending_sync(size_t delay, bool smooth);
    void collect_symbol(int16_t y);
    void track_locked_sync();
    void acquire_sync();
    __attribute__((noinline)) void handle_frame();
    bool decode_lsf_frame(const uint16_t soft_bits[2 * SYM_PER_PLD]);
    bool decode_stream_frame(const uint16_t soft_bits[2 * SYM_PER_PLD]);
    void decode_packet_frame(const uint16_t soft_bits[2 * SYM_PER_PLD]);
    void handle_lich_chunk(const uint8_t lich[LICH_CHUNK_BYTES], uint8_t lich_cnt);
    void emit_eot();
};

}  // namespace m17

#endif /* __M17_DSP_H__ */
