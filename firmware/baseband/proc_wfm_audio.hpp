/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#ifndef __PROC_WFM_AUDIO_H__
#define __PROC_WFM_AUDIO_H__

#include <atomic>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"

#include "dsp_types.hpp"
#include "dsp_decimate.hpp"
#include "dsp_demodulate.hpp"
#include "block_decimator.hpp"

#include "audio_output.hpp"
#include "spectrum_collector.hpp"

#include <array>
#include <memory>
#include <tuple>
#include <variant>

/* Lightweight 19 kHz pilot PLL + coherent 38 kHz L-R stereo decoder running at
 * 192 kHz (after audio_dec_1, 128 samples/buffer). Uses a 256-entry float sine
 * LUT built from a 65-entry quarter-wave integer table (zero libm dependency). */
class WfmStereoDecoder {
   public:
    // Compensates 2x DSB-SC demod loss and audio_dec_1 CIC4 droop at 38 kHz:
    // 2.0 / cos^4(pi * 38000 / 384000) = 2.434265
    static constexpr float kDiffGain = 2.434265f;

    WfmStereoDecoder() {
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
        for (size_t i = 0; i < 256; i++) {
            const bool neg = (i >= 128);
            size_t p = i & 127;
            if (p > 64) p = 128 - p;
            const int16_t q = neg ? static_cast<int16_t>(-qsin[p]) : qsin[p];
            sin_lut_q15_[i] = q;
            sin_lut_[i] = static_cast<float>(q) * (1.0f / 32768.0f);
        }
        for (size_t i = 0; i < 256; i++) {
            const uint16_t c = static_cast<uint16_t>(sin_lut_q15_[(i + 64) & 255]);
            const uint16_t s = static_cast<uint16_t>(sin_lut_q15_[i]);
            cos_sin_q15_[i] = c | (static_cast<uint32_t>(s) << 16);
        }
    }

    void reset() {
        bpf_x1_ = bpf_x2_ = bpf_y1_ = bpf_y2_ = 0.0f;
        pll_phase_ = 0;
        pll_freq_ = 0.0f;
        pilot_coh_ = 0.0f;
        pilot_pwr_ = 0.0f;
        blend_ = 0.0f;
        locked_ = false;
        reset_rds();
    }

    void reset_rds() {
        rds_ii1_ = rds_ii2_ = rds_ic1_ = rds_ic2_ = 0;
        rds_qi1_ = rds_qi2_ = rds_qc1_ = rds_qc2_ = 0;
        rds_mono_phase_ = 0;
        rds_lx1i_ = rds_lx2i_ = rds_ly1i_ = rds_ly2i_ = 0.0f;
        rds_lx1q_ = rds_lx2q_ = rds_ly1q_ = rds_ly2q_ = 0.0f;
        rds_c_phase_ = 0;
        rds_c_freq_ = 0.0f;
        rds_agc_ = 0.2f;
        rds_mf_buf_.fill(0.0f);
        rds_mf_ptr_ = 0;
        rds_mf_sum_ = 0.0f;
        rds_t_phase_ = 0.0f;
        rds_prev_s_ = 0.0f;
        rds_mid_s_ = 0.0f;
        rds_prev_chip_ = 0.0f;
        rds_even_sc_ = 0.0f;
        rds_odd_sc_ = 0.0f;
        rds_half_cnt_ = 0;
        rds_last_d_ = 0;
        rds_bit_hist_ = 0;
        rds_sync_ = 0;
        rds_bcnt_ = 0;
        rds_ba_ = rds_bb_ = rds_bc_ = 0;
        rds_c_prime_ = false;
    }

    // Mix 57 kHz RDS subcarrier down to 24 kHz IQ via CIC2 /8 and run BPSK/syndrome decode.
    // Works in MONO mode too using free-running 57 kHz NCO (Costas loop tracks +/-60 Hz).
    void execute_rds_mono(const buffer_s16_t& mpx_4fs) {
        static constexpr uint32_t kNomInc57 = 1275068416U;  // 57000 * 2^32 / 192000
        const int16_t* const src = mpx_4fs.p;
        const size_t n = mpx_4fs.count;
        uint32_t ph = rds_mono_phase_;
        const uint32_t* const cs_lut = cos_sin_q15_.data();

        uint32_t ii1 = rds_ii1_, ii2 = rds_ii2_, ic1 = rds_ic1_, ic2 = rds_ic2_;
        uint32_t qi1 = rds_qi1_, qi2 = rds_qi2_, qc1 = rds_qc1_, qc2 = rds_qc2_;
        int32_t out_i[16];
        int32_t out_q[16];
        const size_t blocks = (n >> 3);
        const size_t n_blk = (blocks <= 16) ? blocks : 16;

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
            out_i[b] = static_cast<int32_t>(di1 - ic2);
            ic2 = di1;

            const uint32_t dq1 = qi2 - qc1;
            qc1 = qi2;
            out_q[b] = static_cast<int32_t>(dq1 - qc2);
            qc2 = dq1;
        }

        rds_ii1_ = ii1;
        rds_ii2_ = ii2;
        rds_ic1_ = ic1;
        rds_ic2_ = ic2;
        rds_qi1_ = qi1;
        rds_qi2_ = qi2;
        rds_qc1_ = qc1;
        rds_qc2_ = qc2;
        rds_mono_phase_ = ph;

        process_rds_24k_block(out_i, out_q, n_blk);
    }

    void execute(const buffer_s16_t& mpx_4fs, const buffer_s16_t& lr_4fs) {
        // RBJ constant-0-dB-peak 19 kHz BPF at fs = 192 kHz, Q = 20 (zero phase shift at 19 kHz)
        static constexpr float kBpfB0 = 0.014352936f;
        static constexpr float kBpfA1 = -1.602359897f;
        static constexpr float kBpfA2 = 0.971294128f;
        static constexpr uint32_t kNomInc = 425022805U;  // 19000 * 2^32 / 192000
        static constexpr float kPllKp = 22635926.35f;
        static constexpr float kPllKi = 10893.514f;
        static constexpr float kPllMaxDf = 2236962.1f;  // +/-100 Hz pull-in range
        static constexpr float kScaleIn = 1.0f / 32768.0f;
        static constexpr float kEnvAlpha = 0.022222f;  // ~30 ms TC (once per 128-sample block)
        static constexpr float kBlendAlpha = 0.05f;

        float x1 = bpf_x1_;
        float x2 = bpf_x2_;
        float y1 = bpf_y1_;
        float y2 = bpf_y2_;
        uint32_t phase = pll_phase_;
        float freq = pll_freq_;
        const float* const lut = sin_lut_.data();
        const int16_t* const lut16 = sin_lut_q15_.data();

        float coh_acc = 0.0f;
        float pwr_acc = 0.0f;

        const int16_t* const src = mpx_4fs.p;
        int16_t* const dst = lr_4fs.p;
        const size_t n = (mpx_4fs.count <= 128) ? mpx_4fs.count : 128;

        // Pass 1: 2x unrolled 19 kHz PLL + integer Q15 38 kHz mix.
        // Zero function calls inside this loop -> zero FPU register spills!
        uint8_t idx_buf[128];
        for (size_t i = 0; i + 1 < n; i += 2) {
            const int32_t s_in0 = src[i];
            const float xf0 = static_cast<float>(s_in0) * kScaleIn;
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
            phase += kNomInc + static_cast<uint32_t>(static_cast<int32_t>(kPllKp * err0 + freq));
            dst[i] = static_cast<int16_t>((s_in0 * static_cast<int32_t>(lut16[(idx0 << 1) & 255])) >> 15);

            const int32_t s_in1 = src[i + 1];
            const float xf1 = static_cast<float>(s_in1) * kScaleIn;
            const float p1 = kBpfB0 * (xf1 - x1) - kBpfA1 * y2 - kBpfA2 * y1;
            x1 = xf1;
            y1 = p1;

            const uint32_t idx1 = phase >> 24;
            idx_buf[i + 1] = static_cast<uint8_t>(idx1);
            const float c19_1 = lut[(idx1 + 64) & 255];

            const float err1 = p1 * c19_1;
            freq += kPllKi * err1;
            phase += kNomInc + static_cast<uint32_t>(static_cast<int32_t>(kPllKp * err1 + freq));
            dst[i + 1] = static_cast<int16_t>((s_in1 * static_cast<int32_t>(lut16[(idx1 << 1) & 255])) >> 15);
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

        const float inv_half_n = (n == 128) ? (1.0f / 64.0f) : (2.0f / static_cast<float>(n));
        pilot_coh_ += kEnvAlpha * (coh_acc * inv_half_n - pilot_coh_);
        pilot_pwr_ += kEnvAlpha * (pwr_acc * inv_half_n - pilot_pwr_);

        // Soft stereo blend driven by coherent 19 kHz pilot amplitude & SNR ratio.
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
        blend_ += kBlendAlpha * (target_blend - blend_);

        if (!locked_ && blend_ >= 0.45f) {
            locked_ = true;
        } else if (locked_ && blend_ <= 0.20f) {
            locked_ = false;
        }

        // Pass 2: Integer-only coherent 57 kHz (3 * 19 kHz) mix + CIC2 /8 -> 16 samples at 24 kHz.
        // All 8 CIC accumulators stay in CPU registers with zero branches inside the 8-sample loop.
        const uint32_t* const cs_lut = cos_sin_q15_.data();
        uint32_t ii1 = rds_ii1_, ii2 = rds_ii2_, ic1 = rds_ic1_, ic2 = rds_ic2_;
        uint32_t qi1 = rds_qi1_, qi2 = rds_qi2_, qc1 = rds_qc1_, qc2 = rds_qc2_;
        int32_t rds_out_i[16];
        int32_t rds_out_q[16];
        const size_t n_blk = n >> 3;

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

        rds_ii1_ = ii1;
        rds_ii2_ = ii2;
        rds_ic1_ = ic1;
        rds_ic2_ = ic2;
        rds_qi1_ = qi1;
        rds_qi2_ = qi2;
        rds_qc1_ = qc1;
        rds_qc2_ = qc2;

        // Pass 3: Single batched call for all 16 samples at 24 kHz.
        process_rds_24k_block(rds_out_i, rds_out_q, n_blk);
    }

    void set_rds_generation(const uint32_t generation) { rds_generation_ = generation; }
    float blend() const { return blend_; }
    bool locked() const { return locked_; }
    uint8_t blend_pct() const {
        const int32_t pct = static_cast<int32_t>(blend_ * 100.0f + 0.5f);
        return static_cast<uint8_t>(pct < 0 ? 0 : (pct > 100 ? 100 : pct));
    }

   private:
    static inline uint16_t calc_rds_syndrome(uint32_t vec) {
        uint32_t reg = 0;
        for (int i = 25; i >= 0; i--) {
            reg = (reg << 1) | ((vec >> i) & 1U);
            if (reg & 0x400U) reg ^= 0x5B9U;
        }
        return static_cast<uint16_t>(reg & 0x3FFU);
    }

    void process_rds_24k_block(const int32_t* const oi_buf, const int32_t* const oq_buf, const size_t count);

    std::array<float, 256> sin_lut_{};
    std::array<int16_t, 256> sin_lut_q15_{};
    std::array<uint32_t, 256> cos_sin_q15_{};
    float bpf_x1_{0.0f};
    float bpf_x2_{0.0f};
    float bpf_y1_{0.0f};
    float bpf_y2_{0.0f};
    uint32_t pll_phase_{0};
    float pll_freq_{0.0f};
    float pilot_coh_{0.0f};
    float pilot_pwr_{0.0f};
    float blend_{0.0f};
    bool locked_{false};

    // RDS 192 kHz -> 24 kHz CIC2 /8 + 24 kHz Costas/Gardner/Syndrome state
    uint32_t rds_ii1_{0}, rds_ii2_{0}, rds_ic1_{0}, rds_ic2_{0};
    uint32_t rds_qi1_{0}, rds_qi2_{0}, rds_qc1_{0}, rds_qc2_{0};
    uint32_t rds_mono_phase_{0};

    float rds_lx1i_{0.0f}, rds_lx2i_{0.0f}, rds_ly1i_{0.0f}, rds_ly2i_{0.0f};
    float rds_lx1q_{0.0f}, rds_lx2q_{0.0f}, rds_ly1q_{0.0f}, rds_ly2q_{0.0f};
    uint32_t rds_c_phase_{0};
    float rds_c_freq_{0.0f};
    float rds_agc_{0.2f};

    std::array<float, 10> rds_mf_buf_{};
    uint8_t rds_mf_ptr_{0};
    float rds_mf_sum_{0.0f};
    float rds_t_phase_{0.0f};
    float rds_prev_s_{0.0f};
    float rds_mid_s_{0.0f};
    float rds_prev_chip_{0.0f};
    float rds_even_sc_{0.0f};
    float rds_odd_sc_{0.0f};
    uint8_t rds_half_cnt_{0};
    uint8_t rds_last_d_{0};

    uint32_t rds_bit_hist_{0};
    uint8_t rds_sync_{0};
    uint8_t rds_bcnt_{0};
    uint16_t rds_ba_{0}, rds_bb_{0}, rds_bc_{0};
    bool rds_c_prime_{false};
    uint32_t rds_generation_{0};
};

template <typename... Args>
class MultiDecimator {
   public:
    /* Dispatches to the underlying type's execute. */
    template <typename Source, typename Destination>
    Destination execute(
        const Source& src,
        const Destination& dst) {
        return std::visit(
            [&src, &dst](auto&& arg) -> Destination {
                return arg.execute(src, dst);
            },
            decimator_);
    }

    size_t decimation_factor() const {
        return std::visit(
            [](auto&& arg) -> size_t {
                return arg.decimation_factor;
            },
            decimator_);
    }

    /* Sets this decimator to a new instance of the specified decimator type.
     * NB: The instance is returned by-ref so 'configure' can easily be called. */
    template <typename Decimator>
    Decimator& set() {
        decimator_ = Decimator{};
        return std::get<Decimator>(decimator_);
    }

   private:
    std::variant<Args...> decimator_{};
};

class WidebandFMAudio : public BasebandProcessor {
   public:
    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t baseband_fs = 3072000;
    static constexpr auto spectrum_rate_hz = 50.0f;

    std::array<complex16_t, 512> dst{};
    const buffer_c16_t dst_buffer{
        dst.data(),
        dst.size()};
    // work_audio_buffer and dst_buffer use the same data pointer
    const buffer_s16_t work_audio_buffer{
        (int16_t*)dst.data(),
        sizeof(dst) / sizeof(int16_t)};

    std::array<complex16_t, 64> complex_audio{};
    const buffer_c16_t complex_audio_buffer{
        complex_audio.data(),
        complex_audio.size()};

    dsp::decimate::FIRC8xR16x24FS4Decim4 decim_0{};
    std::array<int16_t, 24> decim_0_taps_{};
    std::atomic<RxFs4Direction> requested_fs4_direction_{RxFs4Direction::Down};
    RxFs4Direction applied_fs4_direction_{RxFs4Direction::Down};
    void configure_fs4(const std::array<int16_t, 24>& taps);
    // dsp::decimate::FIRC16xR16x16Decim2 decim_1{};   //original condition , before adding wfmam

    // decim_1 will handle different types of FIR filters depending on selection.
    MultiDecimator<
        dsp::decimate::FIRC16xR16x16Decim2,
        dsp::decimate::FIRC16xR16x32Decim8>
        decim_1{};

    // dsp::decimate::FIRC16xR16x32Decim8 decim_1{}; // For FMAM

    int32_t channel_filter_low_f = 0;
    int32_t channel_filter_high_f = 0;
    int32_t channel_filter_transition = 0;

    dsp::demodulate::FM demod{};
    dsp::decimate::DecimateBy2CIC4Real audio_dec_1{};
    dsp::decimate::DecimateBy2CIC4Real audio_dec_2{};
    dsp::decimate::FIR64AndDecimateBy2Real audio_filter{};

    bool stereo_enabled{false};
    std::atomic<bool> requested_stereo_enabled_{false};
    std::atomic<bool> stereo_reset_pending_{false};
    std::array<int16_t, 64> pending_lr_taps_{};
    std::atomic<uint32_t> requested_rds_generation_{0};
    uint32_t applied_rds_generation_{0};
    WfmStereoDecoder stereo_decoder{};
    std::array<int16_t, 128> stereo_work{};
    const buffer_s16_t stereo_work_buffer{
        stereo_work.data(),
        stereo_work.size()};
    dsp::decimate::DecimateBy2CIC4Real lr_dec_2{};
    dsp::decimate::FIR64AndDecimateBy2Real lr_filter{};
    uint32_t stereo_status_timer{0};
    bool last_stereo_locked{false};

    AudioOutput audio_output{};

    // For fs=96kHz FFT streaming
    BlockDecimator<complex16_t, 256> audio_spectrum_decimator{1};
    std::array<std::complex<float>, 256> audio_spectrum{};
    uint32_t audio_spectrum_timer{0};
    enum AudioSpectrumState {
        IDLE = 0,
        FEED,
        FFT
    };
    AudioSpectrumState audio_spectrum_state{IDLE};
    AudioSpectrum spectrum{};
    uint32_t fft_step{0};

    SpectrumCollector channel_spectrum{};
    size_t spectrum_interval_samples = 0;
    size_t spectrum_samples = 0;

    bool configured{false};

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive};
    RSSIThread rssi_thread{};

    void configure_wfm(const WFMConfigureMessage& message);
    void configure_wfmam(const WFMAMConfigureMessage& message);
    void capture_config(const CaptureConfigMessage& message);
    void post_message(const buffer_c16_t& data);
};

#endif /*__PROC_WFM_AUDIO_H__*/
