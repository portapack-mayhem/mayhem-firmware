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

/* M4 baseband processor for the PM17 external app image: half-duplex
 * 1.536 Msps IQ transceiver with fixed-point Codec 2 3200 voice worker
 * thread, packet SMS framing, audio DMA I/O, and RSSI/VU metering. */

#ifndef __PROC_M17_H__
#define __PROC_M17_H__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "message.hpp"
#include "m17_dsp.hpp"

extern "C" {
#include "codec2_mod.h"
}

#include <cstdint>

class M17Processor : public BasebandProcessor {
   public:
    M17Processor();
    ~M17Processor();

    M17Processor(const M17Processor&) = delete;
    M17Processor& operator=(const M17Processor&) = delete;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const msg) override;

   private:
    static constexpr size_t RF_FS = 1536000;
    static constexpr size_t DEMOD_FS = 48000;
    static constexpr size_t TX_IQ_PER_48K = RF_FS / DEMOD_FS;  // 32

    static constexpr size_t FM_RING_SIZE = 1024;  // 21.3 ms @ 48 kHz between BasebandThread and worker
    static constexpr size_t FM_RING_MASK = FM_RING_SIZE - 1u;
    static constexpr size_t PCM_RING_SIZE = 2048;
    static constexpr size_t PCM_RING_MASK = PCM_RING_SIZE - 1;
    static constexpr size_t TX_PCM_RING_SIZE = 1024;
    static constexpr size_t TX_PCM_RING_MASK = TX_PCM_RING_SIZE - 1;
    static constexpr size_t TX_SYM_SLOTS = 4;
    static constexpr size_t TX_SYM_MASK = TX_SYM_SLOTS - 1;
    // Fits either a full SMS packet ([PROTO_SMS, text..., NUL, CRC16]) or Voice META text
    static constexpr size_t MAX_TX_PAYLOAD = 1 + m17::MAX_SMS_TEXT + 1 + 2;
    static_assert(MAX_TX_PAYLOAD >= m17::MAX_META_TEXT, "TX payload buffer must fit META text");
    static constexpr size_t LPF_TAPS = 15;
    static constexpr size_t MIC_FIR_TAPS = 18;
    static constexpr size_t AUDIO_UPSAMP_FACTOR = 3;  // 24 kHz DMA / 8 kHz Codec 2
    static constexpr size_t AUDIO_UPSAMP_TAPS = MIC_FIR_TAPS / AUDIO_UPSAMP_FACTOR;
    static constexpr size_t CODEC2_FRAME_SAMPLES = 320;
    static constexpr size_t CODEC2_SUBFRAME_SAMPLES = CODEC2_FRAME_SAMPLES / 2u;  // 160
    static constexpr size_t CODEC2_SUBFRAME_BYTES = m17::STREAM_C2_BYTES / 2u;    // 8
    static constexpr size_t RX_PREBUF_SAMPLES = 480;
    static constexpr uint8_t RX_STATUS_DIV = 5;
    static constexpr uint8_t TX_DRAIN_BUFFERS = 12;  // ~16 ms of zero IQ after EOT before TXProgress(done)

    enum class TxStage : uint8_t {
        Preamble1 = 0,
        Preamble2 = 1,
        Lsf = 2,
        Payload = 3,
        Eot = 4,
        Done = 5,
    };

    // Persistent transceiver configuration and worker-thread lifecycle state
    struct CommonState {
        M17ConfigureMessage::Mode mode;
        int16_t mic_mult_q10;
        uint8_t rx_my_call[m17::CALLSIGN_BYTES];
        bool rx_filter_enabled;
        volatile uint8_t rx_boost_shift;
        Thread* c2_thread;
        volatile bool c2_shutdown;
    } state_;

    struct RxState {
        // RX gating/handoff flags and decimation, RSSI, status, and upsampler counters
        bool dst_ok;
        bool c2_voice;  // Current stream is unencrypted Codec 2 3200 voice (safe to decode)
        bool c2_pending;
        bool c2_reset;  // Re-init Codec 2 decoder before decoding the next voice call
        bool eot_flush;
        bool vu_clear_pending;
        volatile bool audio_active;
        volatile bool vu_ready;
        uint8_t lpf_decim;
        uint8_t status_div;
        uint8_t rssi_cnt;
        uint8_t upsamp_phase;

        // DSP filter/discriminator state, FM/PCM ring indices, RSSI/VU meters, and CIC-16 state
        int16_t upsamp_hist[AUDIO_UPSAMP_TAPS];
        size_t lpf_pos;
        int32_t fm_prev_i;
        int32_t fm_prev_q;
        uint32_t rssi_acc;
        volatile uint32_t fm_head;
        volatile uint32_t fm_tail;
        volatile uint32_t pcm_head;
        volatile uint32_t pcm_tail;
        uint32_t vu_mean;
        uint32_t vu_peak;
        uint32_t cic_i1, cic_i2, cic_i3;
        uint32_t cic_q1, cic_q2, cic_q3;
        uint32_t cic_ci1, cic_ci2, cic_ci3;
        uint32_t cic_cq1, cic_cq2, cic_cq3;

        // Channel LPF delay lines, FM/PCM ring buffers, M17 demodulator, and Codec 2 decoder
        int16_t lpf_i[LPF_TAPS * 2];
        int16_t lpf_q[LPF_TAPS * 2];
        uint8_t c2_buf[m17::STREAM_C2_BYTES];
        int16_t fm_ring[FM_RING_SIZE];
        int16_t pcm_ring[PCM_RING_SIZE];
        m17::M17Demodulator demod;
        codec2_decoder_t c2_dec;
    };

    struct TxState {
        // TX lifecycle/stop flags, drain/mic/LICH/META/packet counters, and framing stage
        volatile bool stop_req;
        volatile bool eof_queued;
        bool done_sent;
        bool vu_cleared;
        uint8_t drain_bufs;
        uint8_t tail_syms;
        uint8_t mic_fir_pos;
        uint8_t mic_decim_cnt;
        uint8_t lich_cnt;
        uint8_t meta_blocks;
        uint8_t meta_idx;
        uint8_t pkt_fn;
        TxStage stage;

        // Mic sample/VU accumulators, stream frame counter, and per-symbol 48 kHz RRC output
        int16_t pcm_8k_last;
        uint16_t fn;
        uint16_t vu_peak;
        uint16_t vu_cnt;
        int16_t dev_48k_q10[m17::RRC_SPS];

        // FM NCO state, symbol/mic ring indices, mic DC blocker, VU sum, and packet cursor
        uint32_t phase;
        int32_t prev_step;
        size_t dev_48k_idx;
        volatile uint32_t sym_head;
        volatile uint32_t sym_tail;
        size_t sym_idx;
        const void* last_rx_abuf;
        int32_t mic_dc_x;
        int32_t mic_dc_y_q8;
        volatile uint32_t pcm_8k_head;
        volatile uint32_t pcm_8k_tail;
        uint32_t vu_sum;
        size_t payload_len;
        size_t pkt_pos;

        // Active LSF, RRC/mic FIR filters, SMS/META payload, symbol/PCM rings, and Codec 2 encoder
        lsf_t lsf;
        m17::RrcTxFilter rrc;
        int16_t mic_fir[MIC_FIR_TAPS * 2];
        uint8_t payload[MAX_TX_PAYLOAD];  // Holds SMS packet bytes in TxPacket or META text in TxVoice
        int8_t sym_ring[TX_SYM_SLOTS][SYM_PER_FRA];
        int16_t pcm_8k_ring[TX_PCM_RING_SIZE];
        codec2_encoder_t c2_enc;
    };

    BinarySemaphore c2_sem_{};
    BasebandThread* bb_thread_{nullptr};

    // Half-duplex RX/TX state union
    union {
        RxState rx;
        TxState tx;
    } u_;

    M17RxEventMessage rx_msg_{};
    alignas(BasebandThread) uint8_t bb_storage_[sizeof(BasebandThread)];

    static msg_t c2_worker_entry(void* arg);

    static void on_lsf_cb(void* ctx, const uint8_t lsf[m17::LSF_BYTES], bool from_lich);
    static void on_stream_cb(void* ctx, uint16_t fn, const uint8_t codec2_16[m17::STREAM_C2_BYTES]);
    static void on_packet_cb(void* ctx, const uint8_t* payload, size_t len, bool crc_ok);
    static void on_eot_cb(void* ctx);

    void signal_c2();
    void push_rx_event(M17RxEventMessage::Kind kind, uint8_t flags = 0);

    void execute_rx(const buffer_c8_t& buffer);
    void feed_rx_audio();
    void update_rx_rssi(int32_t ch_mag);
    void execute_tx(const buffer_c8_t& buffer);
    bool next_tx_symbol();
    void capture_tx_mic();
    void c2_worker_loop();
    void decode_rx_codec2();
    void c2_rx_step();
    void c2_tx_step();
    bool tx_needs_voice_frame() const;
    void init_tx(M17ConfigureMessage::Mode mode, uint16_t payload_len, size_t max_len);
    bool feed_next_tx_frame();
    int8_t* acquire_tx_sym_slot();
    void commit_tx_sym_slot();
    void load_tx_meta_block(uint8_t block_idx);
    void start_c2_worker();
    void start_bb_thread(baseband::Direction dir);
    void start_rx();
    void start_tx_voice(uint16_t meta_len);
    void start_tx_packet(uint16_t payload_len);
};

#endif /* __PROC_M17_H__ */
