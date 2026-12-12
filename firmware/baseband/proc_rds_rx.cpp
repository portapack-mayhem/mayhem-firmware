#include "proc_rds_rx.hpp"
#include "portapack_shared_memory.hpp"
#include "dsp_fir_taps.hpp"
#include "event_m4.hpp"

RDSProcessor::RDSProcessor() {
    static constexpr int16_t qsin[65] = {
        0, 804, 1608, 2410, 3212, 4011, 4808, 5602,
        6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
        12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
        18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
        23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
        27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
        30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
        32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
        32767};
    int16_t sin_q15[256];
    for (size_t i = 0; i < 256; i++) {
        const bool neg = (i >= 128);
        size_t p = i & 127;
        if (p > 64) p = 128 - p;
        const int16_t q = neg ? static_cast<int16_t>(-qsin[p]) : qsin[p];
        sin_q15[i] = q;
        sin_lut_[i] = static_cast<float>(q) * (1.0f / 32768.0f);
    }
    for (size_t i = 0; i < 256; i++) {
        const uint16_t c = static_cast<uint16_t>(sin_q15[(i + 64) & 255]);
        const uint16_t s = static_cast<uint16_t>(sin_q15[i]);
        cos_sin_q15_[i] = c | (static_cast<uint32_t>(s) << 16);
    }

    decim_0.configure(taps_200k_wfm_decim_0.taps);
    decim_channel.configure(taps_200k_wfm_decim_1.taps);
    demod_fm.configure(mpx_fs, 75000);

    baseband_thread.start();
}

void RDSProcessor::execute(const buffer_c8_t& buffer) {
    // 3072 kHz -> 768 kHz -> 384 kHz -> FM demod -> 192 kHz (128 samples/block)
    const auto decim_0_out = decim_0.execute(buffer, dst_buffer_0);
    const auto channel = decim_channel.execute(decim_0_out, dst_buffer_0);
    feed_channel_stats(channel);
    const auto mpx_out = demod_fm.execute(channel, mpx_buffer);
    const auto mpx_4fs = mpx_decim.execute(mpx_out, mpx_buffer);

    // Pass 1: 2x unrolled 19 kHz pilot BPF + PLL at 192 kHz to recover a coherent 57 kHz reference.
    static constexpr float kBpfB0 = 0.014352936f;
    static constexpr float kBpfA1 = -1.602359897f;
    static constexpr float kBpfA2 = 0.971294128f;
    static constexpr uint32_t kNomInc19 = 425022805U;    // 19000 * 2^32 / 192000
    static constexpr uint32_t kNomInc57 = 1275068416U;   // 57000 * 2^32 / 192000
    static constexpr float kPllKp = 22635926.35f;
    static constexpr float kPllKi = 10893.514f;
    static constexpr float kPllMaxDf = 2236962.1f;       // +/-100 Hz pull-in range
    static constexpr float kScaleIn = 1.0f / 32768.0f;
    static constexpr float kEnvAlpha = 0.022222f;        // ~30 ms TC (once per 128-sample block)
    static constexpr float kBlendAlpha = 0.05f;

    float x1 = bpf_x1_;
    float x2 = bpf_x2_;
    float y1 = bpf_y1_;
    float y2 = bpf_y2_;
    uint32_t phase = pll_phase_;
    float freq = pll_freq_;
    const float* const lut = sin_lut_.data();

    float coh_acc = 0.0f;
    float pwr_acc = 0.0f;

    const int16_t* const src = mpx_4fs.p;
    const size_t n = (mpx_4fs.count <= 128) ? mpx_4fs.count : 128;

    uint8_t idx_buf[128];
    for (size_t i = 0; i + 1 < n; i += 2) {
        const float xf0 = static_cast<float>(src[i]) * kScaleIn;
        const float p0 = kBpfB0 * (xf0 - x2) - kBpfA1 * y1 - kBpfA2 * y2;
        x2 = xf0;
        y2 = p0;

        const uint32_t idx0 = phase >> 24;
        idx_buf[i] = static_cast<uint8_t>(idx0);
        const float s19_0 = lut[idx0];
        const float c19_0 = lut[(idx0 + 64) & 255];

        const float err0 = p0 * c19_0;
        coh_acc += p0 * s19_0;
        pwr_acc += p0 * p0;
        freq += kPllKi * err0;
        phase += kNomInc19 + static_cast<uint32_t>(static_cast<int32_t>(kPllKp * err0 + freq));

        const float xf1 = static_cast<float>(src[i + 1]) * kScaleIn;
        const float p1 = kBpfB0 * (xf1 - x1) - kBpfA1 * y2 - kBpfA2 * y1;
        x1 = xf1;
        y1 = p1;

        const uint32_t idx1 = phase >> 24;
        idx_buf[i + 1] = static_cast<uint8_t>(idx1);
        const float c19_1 = lut[(idx1 + 64) & 255];

        const float err1 = p1 * c19_1;
        freq += kPllKi * err1;
        phase += kNomInc19 + static_cast<uint32_t>(static_cast<int32_t>(kPllKp * err1 + freq));
    }

    if (freq > kPllMaxDf) {
        freq = kPllMaxDf;
    } else if (freq < -kPllMaxDf) {
        freq = -kPllMaxDf;
    }

    bpf_x1_ = x1;
    bpf_x2_ = x2;
    bpf_y1_ = y1;
    bpf_y2_ = y2;
    pll_phase_ = phase;
    pll_freq_ = freq;

    if (n >= 2) {
        const float inv_half_n = (n == 128) ? (1.0f / 64.0f) : (2.0f / static_cast<float>(n));
        pilot_coh_ += kEnvAlpha * (coh_acc * inv_half_n - pilot_coh_);
        pilot_pwr_ += kEnvAlpha * (pwr_acc * inv_half_n - pilot_pwr_);

        float target_blend = 0.0f;
        if (pilot_coh_ > 0.012f && pilot_pwr_ > 1e-6f) {
            const float coh_ratio = (2.0f * pilot_coh_ * pilot_coh_) / pilot_pwr_;
            if (coh_ratio > 0.25f) {
                float r_norm = (coh_ratio - 0.25f) * (1.0f / 0.40f);
                if (r_norm > 1.0f) r_norm = 1.0f;
                float a_norm = (pilot_coh_ - 0.012f) * (1.0f / 0.013f);
                if (a_norm > 1.0f) a_norm = 1.0f;
                target_blend = (r_norm < a_norm) ? r_norm : a_norm;
            }
        }
        pilot_blend_ += kBlendAlpha * (target_blend - pilot_blend_);

        if (!pilot_locked_ && pilot_blend_ >= 0.45f) {
            pilot_locked_ = true;
        } else if (pilot_locked_ && pilot_blend_ <= 0.20f) {
            pilot_locked_ = false;
        }
    }

    // Pass 2: Integer-only 57 kHz mix + CIC2 /8 -> 16 samples at 24 kHz.
    // Uses coherent 3 * 19 kHz when the stereo pilot is locked, otherwise falls back
    // to a free-running 57 kHz NCO so mono/pilotless RDS stations still decode cleanly.
    const uint32_t* const cs_lut = cos_sin_q15_.data();
    uint32_t ii1 = rds_ii1_, ii2 = rds_ii2_, ic1 = rds_ic1_, ic2 = rds_ic2_;
    uint32_t qi1 = rds_qi1_, qi2 = rds_qi2_, qc1 = rds_qc1_, qc2 = rds_qc2_;
    int32_t rds_out_i[16];
    int32_t rds_out_q[16];
    const size_t n_blk = n >> 3;

    if (pilot_locked_) {
        for (size_t b = 0; b < n_blk; b++) {
            const int16_t* const sp = src + (b << 3);
            const uint8_t* const ip = idx_buf + (b << 3);
            for (size_t k = 0; k < 8; k++) {
                const int32_t mpx = sp[k];
                const uint32_t idx = ip[k];
                const uint32_t cs = cs_lut[(idx + (idx << 1)) & 255U];
                const int32_t c57 = static_cast<int16_t>(cs & 0xFFFFU);
                const int32_t s57 = static_cast<int16_t>(cs >> 16);
                ii1 += static_cast<uint32_t>((mpx * c57) >> 15);
                ii2 += ii1;
                qi1 += static_cast<uint32_t>((mpx * s57) >> 15);
                qi2 += qi1;
            }
            const uint32_t di1 = ii2 - ic1;
            ic1 = ii2;
            rds_out_i[b] = static_cast<int32_t>(di1 - ic2);
            ic2 = di1;

            const uint32_t dq1 = qi2 - qc1;
            qc1 = qi2;
            rds_out_q[b] = static_cast<int32_t>(dq1 - qc2);
            qc2 = dq1;
        }
        rds_mono_phase_ = phase * 3U;
    } else {
        uint32_t ph = rds_mono_phase_;
        for (size_t b = 0; b < n_blk; b++) {
            const int16_t* const sp = src + (b << 3);
            for (size_t k = 0; k < 8; k++) {
                const int32_t mpx = sp[k];
                const uint32_t cs = cs_lut[ph >> 24];
                ph += kNomInc57;
                const int32_t c57 = static_cast<int16_t>(cs & 0xFFFFU);
                const int32_t s57 = static_cast<int16_t>(cs >> 16);
                ii1 += static_cast<uint32_t>((mpx * c57) >> 15);
                ii2 += ii1;
                qi1 += static_cast<uint32_t>((mpx * s57) >> 15);
                qi2 += qi1;
            }
            const uint32_t di1 = ii2 - ic1;
            ic1 = ii2;
            rds_out_i[b] = static_cast<int32_t>(di1 - ic2);
            ic2 = di1;

            const uint32_t dq1 = qi2 - qc1;
            qc1 = qi2;
            rds_out_q[b] = static_cast<int32_t>(dq1 - qc2);
            qc2 = dq1;
        }
        rds_mono_phase_ = ph;
    }

    rds_ii1_ = ii1;
    rds_ii2_ = ii2;
    rds_ic1_ = ic1;
    rds_ic2_ = ic2;
    rds_qi1_ = qi1;
    rds_qi2_ = qi2;
    rds_qc1_ = qc1;
    rds_qc2_ = qc2;

    // Pass 3: 24 kHz Butterworth LPF, AGC, Costas loop, matched filter, Gardner TED & syndrome decode.
    process_rds_24k_block(rds_out_i, rds_out_q, n_blk);
}

void RDSProcessor::process_rds_24k_block(
    const int32_t* const oi_buf,
    const int32_t* const oq_buf,
    const size_t count) {
    // 2nd-order Butterworth LPF at fc = 2.4 kHz, fs = 24 kHz
    static constexpr float kCicScale = 25.0f / 2097152.0f;
    static constexpr float kLpB0 = 0.06745527f;
    static constexpr float kLpB1 = 0.13491055f;
    static constexpr float kLpA1 = -1.14298050f;
    static constexpr float kLpA2 = 0.41280160f;
    // BPSK Costas loop at 24 kHz (+/-60 Hz pull-in)
    static constexpr float kCostasKp = 17089132.0f;
    static constexpr float kCostasKi = 205069.6f;
    static constexpr float kCostasMaxDf = 10737418.0f;
    static constexpr float kSps = 24000.0f / 2375.0f;  // 10.105263 samples/half-symbol

    // Cache hot filter/Costas state in registers across the entire 16-sample block.
    float lx1i = rds_lx1i_, lx2i = rds_lx2i_, ly1i = rds_ly1i_, ly2i = rds_ly2i_;
    float lx1q = rds_lx1q_, lx2q = rds_lx2q_, ly1q = rds_ly1q_, ly2q = rds_ly2q_;
    uint32_t c_phase = rds_c_phase_;
    float c_freq = rds_c_freq_;
    float agc = rds_agc_;
    const float inv_agc = 1.0f / ((agc > 0.02f) ? agc : 0.02f);  // 1 vdiv per 16 samples
    float mf_sum = rds_mf_sum_;
    uint8_t mf_ptr = rds_mf_ptr_;
    float t_phase = rds_t_phase_;
    const float* const lut = sin_lut_.data();

    for (size_t k = 0; k < count; k++) {
        const float xi = static_cast<float>(oi_buf[k]) * kCicScale;
        const float xq = static_cast<float>(oq_buf[k]) * kCicScale;

        float yi = kLpB0 * (xi + lx2i) + kLpB1 * lx1i - kLpA1 * ly1i - kLpA2 * ly2i;
        lx2i = lx1i;
        lx1i = xi;
        ly2i = ly1i;
        ly1i = yi;

        float yq = kLpB0 * (xq + lx2q) + kLpB1 * lx1q - kLpA1 * ly1q - kLpA2 * ly2q;
        lx2q = lx1q;
        lx1q = xq;
        ly2q = ly1q;
        ly1q = yq;

        const float mag = (yi >= 0.0f ? yi : -yi) + (yq >= 0.0f ? yq : -yq);
        agc += 0.002f * (mag - agc);
        yi *= inv_agc;
        yq *= inv_agc;

        const uint32_t cidx = c_phase >> 24;
        const float sp = lut[cidx];
        const float cp = lut[(cidx + 64) & 255];
        const float ir = yi * cp + yq * sp;
        const float qr = -yi * sp + yq * cp;

        const float cerr = (ir >= 0.0f) ? qr : -qr;
        c_freq += kCostasKi * cerr;
        c_phase += static_cast<uint32_t>(static_cast<int32_t>(kCostasKp * cerr + c_freq));

        // 10-sample moving-sum half-symbol matched filter (re-summed on wrap to prevent float drift)
        mf_sum += ir - rds_mf_buf_[mf_ptr];
        rds_mf_buf_[mf_ptr] = ir;
        if (++mf_ptr >= 10) {
            mf_ptr = 0;
            mf_sum = rds_mf_buf_[0] + rds_mf_buf_[1] + rds_mf_buf_[2] + rds_mf_buf_[3] + rds_mf_buf_[4] +
                     rds_mf_buf_[5] + rds_mf_buf_[6] + rds_mf_buf_[7] + rds_mf_buf_[8] + rds_mf_buf_[9];
        }
        const float mf_out = mf_sum * 0.1f;

        // Gardner timing recovery at 2375 Hz
        const float prev_t = t_phase;
        t_phase += 1.0f;
        if (prev_t < (kSps * 0.5f) && t_phase >= (kSps * 0.5f)) {
            rds_mid_s_ = mf_out;
        }
        if (t_phase >= kSps) {
            t_phase -= kSps;
            const float cur_s = mf_out;
            const float ted = rds_mid_s_ * (rds_prev_s_ - cur_s);
            t_phase -= 0.15f * ted;
            if (t_phase < -2.0f)
                t_phase = -2.0f;
            else if (t_phase > kSps + 2.0f)
                t_phase = kSps + 2.0f;
            rds_prev_s_ = cur_s;

            // Dual-parity Manchester boundary detector + differential decoding
            const float diff = rds_prev_chip_ - cur_s;
            const float adiff = (diff >= 0.0f) ? diff : -diff;
            if ((rds_half_cnt_ & 1U) == 0U) {
                rds_even_sc_ += 0.05f * (adiff - rds_even_sc_);
            } else {
                rds_odd_sc_ += 0.05f * (adiff - rds_odd_sc_);
            }

            const bool use_even = (rds_even_sc_ >= rds_odd_sc_);
            const bool is_even = ((rds_half_cnt_ & 1U) == 0U);
            if (is_even == use_even) {
                const uint8_t d_bit = (rds_prev_chip_ > cur_s) ? 1U : 0U;
                const uint8_t bit = d_bit ^ rds_last_d_;
                rds_last_d_ = d_bit;
                process_bit(bit);
            }
            rds_prev_chip_ = cur_s;
            rds_half_cnt_++;
        }
    }

    if (c_freq > kCostasMaxDf)
        c_freq = kCostasMaxDf;
    else if (c_freq < -kCostasMaxDf)
        c_freq = -kCostasMaxDf;

    rds_lx1i_ = lx1i;
    rds_lx2i_ = lx2i;
    rds_ly1i_ = ly1i;
    rds_ly2i_ = ly2i;
    rds_lx1q_ = lx1q;
    rds_lx2q_ = lx2q;
    rds_ly1q_ = ly1q;
    rds_ly2q_ = ly2q;
    rds_c_phase_ = c_phase;
    rds_c_freq_ = c_freq;
    rds_agc_ = agc;
    rds_mf_sum_ = mf_sum;
    rds_mf_ptr_ = mf_ptr;
    rds_t_phase_ = t_phase;
}

void RDSProcessor::process_bit(uint8_t bit) {
    bit_history_ = ((bit_history_ << 1) | (bit & 0x01U)) & 0x03FFFFFFU;
    bits_counted_++;

    if (sync_state_ == SyncState::UNSYNCED) {
        if (calc_syndrome(bit_history_) == SYNDROME_A) {
            block_a_ = static_cast<uint16_t>((bit_history_ >> 10) & 0xFFFFU);
            sync_state_ = SyncState::EXPECT_B;
            bits_counted_ = 0;
        }
    } else if (bits_counted_ == 26U) {
        const uint16_t syndrome = calc_syndrome(bit_history_);
        const uint16_t data = static_cast<uint16_t>((bit_history_ >> 10) & 0xFFFFU);
        bits_counted_ = 0;

        if (sync_state_ == SyncState::EXPECT_B && syndrome == SYNDROME_B) {
            block_b_ = data;
            sync_state_ = SyncState::EXPECT_C;
        } else if (sync_state_ == SyncState::EXPECT_C && (syndrome == SYNDROME_C || syndrome == SYNDROME_Cp)) {
            block_c_ = data;
            is_c_prime_ = (syndrome == SYNDROME_Cp);
            sync_state_ = SyncState::EXPECT_D;
        } else if (sync_state_ == SyncState::EXPECT_D && syndrome == SYNDROME_D) {
            const RDSGroupMessage msg{block_a_, block_b_, block_c_, data, is_c_prime_, false, 0, 0};
            shared_memory.application_queue.push(msg);
            sync_state_ = SyncState::EXPECT_A;
        } else if (sync_state_ == SyncState::EXPECT_A && syndrome == SYNDROME_A) {
            block_a_ = data;
            sync_state_ = SyncState::EXPECT_B;
        } else {
            // Preserve partial-packet reporting for the external rds_rx diagnostic view.
            if (sync_state_ == SyncState::EXPECT_C) {
                const RDSGroupMessage dbg_msg{block_a_, block_b_, 0, 0, false, true, 777, 0};
                shared_memory.application_queue.push(dbg_msg);
            } else if (sync_state_ == SyncState::EXPECT_D) {
                const RDSGroupMessage dbg_msg{block_a_, block_b_, block_c_, 0, false, true, 888, 0};
                shared_memory.application_queue.push(dbg_msg);
            }

            if (syndrome == SYNDROME_A) {
                block_a_ = data;
                sync_state_ = SyncState::EXPECT_B;
            } else {
                sync_state_ = SyncState::UNSYNCED;
            }
        }
    }
}

uint16_t RDSProcessor::calc_syndrome(uint32_t vec) {
    uint32_t reg = 0;
    for (int i = 25; i >= 0; i--) {
        reg = (reg << 1) | ((vec >> i) & 1U);
        if (reg & 0x400U) reg ^= 0x5B9U;
    }
    return static_cast<uint16_t>(reg & 0x3FFU);
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<RDSProcessor>()};
    event_dispatcher.run();
    return 0;
}
