// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone Cortex-M4 Wideband FM baseband processor (wfm_rx.ppbb).
// Uses Mayhem's WFM DSP pipeline and I2S audio DMA with zero message.hpp
// or portapack_shared_memory.hpp dependency.

#include "wfm_rx_ipc.hpp"
#include "standalone_baseband.hpp"

#include "audio_dma.hpp"
#include "dsp_decimate.hpp"
#include "dsp_demodulate.hpp"
#include "dsp_fir_taps.hpp"
#include "dsp_iir.hpp"
#include "dsp_iir_config.hpp"

#include "ch.h"

#include <array>
#include <cstdint>

namespace {

// Lightweight 19 kHz pilot PLL + coherent 38 kHz L-R stereo decoder at 192 kHz
// (ported from firmware/baseband/proc_wfm_audio.hpp, without RDS/shared_memory).
class WfmStereoDecoder {
   public:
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
        for (size_t i = 0; i < 256; ++i) {
            const bool neg = (i >= 128);
            size_t p = i & 127;
            if (p > 64) p = 128 - p;
            const int16_t q = neg ? static_cast<int16_t>(-qsin[p]) : qsin[p];
            sin_lut_q15_[i] = q;
            sin_lut_[i] = static_cast<float>(q) * (1.0f / 32768.0f);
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
    }

    void execute(const buffer_s16_t& mpx_4fs, const buffer_s16_t& lr_4fs) {
        static constexpr float kBpfB0 = 0.014352936f;
        static constexpr float kBpfA1 = -1.602359897f;
        static constexpr float kBpfA2 = 0.971294128f;
        static constexpr uint32_t kNomInc = 425022805U;  // 19000 * 2^32 / 192000
        static constexpr float kPllKp = 22635926.35f;
        static constexpr float kPllKi = 10893.514f;
        static constexpr float kPllMaxDf = 2236962.1f;
        static constexpr float kScaleIn = 1.0f / 32768.0f;
        static constexpr float kEnvAlpha = 0.022222f;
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

        for (size_t i = 0; i + 1 < n; i += 2) {
            const int32_t s_in0 = src[i];
            const float xf0 = static_cast<float>(s_in0) * kScaleIn;
            const float p0 = kBpfB0 * (xf0 - x2) - kBpfA1 * y1 - kBpfA2 * y2;
            x2 = xf0;
            y2 = p0;

            const uint32_t idx0 = phase >> 24;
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
    }

    float blend() const { return blend_; }
    bool locked() const { return locked_; }
    uint8_t blend_pct() const {
        const int pct = static_cast<int>(blend_ * 100.0f + 0.5f);
        if (pct < 0) return 0;
        if (pct > 100) return 100;
        return static_cast<uint8_t>(pct);
    }

   private:
    std::array<float, 256> sin_lut_{};
    std::array<int16_t, 256> sin_lut_q15_{};
    float bpf_x1_{0.0f}, bpf_x2_{0.0f}, bpf_y1_{0.0f}, bpf_y2_{0.0f};
    uint32_t pll_phase_{0};
    float pll_freq_{0.0f};
    float pilot_coh_{0.0f};
    float pilot_pwr_{0.0f};
    float blend_{0.0f};
    bool locked_{false};
};

class StandaloneWfmProcessor : public standalone_bb::Processor {
   public:
    StandaloneWfmProcessor() {
        apply_bandwidth(0);
        demod_.configure(384'000U, 75'000U);
        audio_filter_.configure(taps_64_lp_156_198.taps);
        lr_filter_.configure(taps_64_lp_156_198.taps);
        hpf_.configure(audio_48k_hpf_30hz_config);
        deemph_.configure(audio_48k_deemph_2122_6_config);
        hpf_diff_.configure(audio_48k_hpf_30hz_config);
        deemph_diff_.configure(audio_48k_deemph_2122_6_config);

        if (auto* ipc = standalone_bb::ipc<WfmRxIPC>()) {
            last_config_seq_ = ipc->config_seq;
            apply_bandwidth(ipc->bw_index);
            stereo_enabled_ = (ipc->stereo_en != 0);
        }
    }

    void on_signal() override {
        auto* ipc = standalone_bb::ipc<WfmRxIPC>();
        if (!ipc) {
            return;
        }
        if (ipc->config_seq != last_config_seq_) {
            last_config_seq_ = ipc->config_seq;
            pending_bw_ = ipc->bw_index;
            pending_stereo_ = (ipc->stereo_en != 0);
            reconfig_pending_ = true;
        }
    }

    void execute(const buffer_c8_t& buffer) override {
        if (reconfig_pending_) {
            reconfig_pending_ = false;
            if (pending_bw_ != current_bw_) {
                apply_bandwidth(pending_bw_);
            }
            if (pending_stereo_ != stereo_enabled_) {
                stereo_enabled_ = pending_stereo_;
                stereo_decoder_.reset();
            }
        }

        // 3.072 MHz complex8[2048] -> fs/4 shift down + decim /4 -> 768 kHz complex16[512]
        const auto decim_0_out = decim_0_.execute(buffer, dst_buffer_);
        // 768 kHz complex16[512] -> decim /2 -> 384 kHz complex16[256]
        const auto channel = decim_1_.execute(decim_0_out, dst_buffer_);

        // Channel signal magnitude estimate (average |I| + |Q| across the 384 kHz channel)
        uint32_t rf_mag_sum = 0;
        for (size_t i = 0; i < channel.count; i += 4) {
            int32_t re = channel.p[i].real();
            int32_t im = channel.p[i].imag();
            if (re < 0) re = -re;
            if (im < 0) im = -im;
            rf_mag_sum += static_cast<uint32_t>(re + im);
        }
        const uint32_t rf_avg = rf_mag_sum >> 6;  // / 64 samples

        // 384 kHz complex16[256] -> FM demod -> 384 kHz int16[256]
        auto audio_oversampled = demod_.execute(channel, work_audio_buffer_);

        // 384 kHz -> 192 kHz int16[128]
        auto audio_4fs = audio_dec_1_.execute(audio_oversampled, work_audio_buffer_);

        buffer_s16_t lr_4fs{stereo_work_.data(), audio_4fs.count, audio_4fs.sampling_rate};
        if (stereo_enabled_) {
            stereo_decoder_.execute(audio_4fs, lr_4fs);
        }

        // 192 kHz -> 96 kHz int16[64] -> 48 kHz int16[32]
        auto audio_2fs = audio_dec_2_.execute(audio_4fs, work_audio_buffer_);
        auto audio_sum = audio_filter_.execute(audio_2fs, work_audio_buffer_);

        constexpr float kScale = 32768.0f;
        constexpr float kInvScale = 1.0f / kScale;
        const size_t n = (audio_sum.count < 32) ? audio_sum.count : 32;

        std::array<float, 32> sum_f{};
        for (size_t i = 0; i < n; ++i) {
            sum_f[i] = static_cast<float>(audio_sum.p[i]) * kInvScale;
        }
        const buffer_f32_t sum_buf{sum_f.data(), n, WfmRxIPC::kAudioSampleRate};
        hpf_.execute_in_place(sum_buf);
        deemph_.execute_in_place(sum_buf);

        uint32_t audio_mag_sum = 0;
        auto dma_buf = audio::dma::tx_empty_buffer();

        if (stereo_enabled_) {
            auto lr_2fs = lr_dec_2_.execute(lr_4fs, stereo_work_buffer_);
            auto lr_audio = lr_filter_.execute(lr_2fs, stereo_work_buffer_);

            std::array<float, 32> diff_f{};
            const float diff_scale = kInvScale * WfmStereoDecoder::kDiffGain;
            for (size_t i = 0; i < n; ++i) {
                diff_f[i] = static_cast<float>(lr_audio.p[i]) * diff_scale;
            }
            const buffer_f32_t diff_buf{diff_f.data(), n, WfmRxIPC::kAudioSampleRate};
            hpf_diff_.execute_in_place(diff_buf);
            deemph_diff_.execute_in_place(diff_buf);

            const float blend = stereo_decoder_.blend();
            const size_t out_n = (dma_buf.p && dma_buf.count <= n) ? dma_buf.count : 0;
            for (size_t i = 0; i < out_n; ++i) {
                const float s = sum_f[i];
                const float d = diff_f[i] * blend;
                const int16_t l = static_cast<int16_t>(__SSAT(static_cast<int32_t>((s + d) * kScale), 16));
                const int16_t r = static_cast<int16_t>(__SSAT(static_cast<int32_t>((s - d) * kScale), 16));
                dma_buf.p[i].left = l;
                dma_buf.p[i].right = r;
                audio_mag_sum += static_cast<uint32_t>(l < 0 ? -l : l);
            }
        } else {
            const size_t out_n = (dma_buf.p && dma_buf.count <= n) ? dma_buf.count : 0;
            for (size_t i = 0; i < out_n; ++i) {
                const int16_t s = static_cast<int16_t>(__SSAT(static_cast<int32_t>(sum_f[i] * kScale), 16));
                dma_buf.p[i].left = s;
                dma_buf.p[i].right = s;
                audio_mag_sum += static_cast<uint32_t>(s < 0 ? -s : s);
            }
        }

        // Smooth meters & publish telemetry to M0 at ~23 Hz (48000 / 32 / 64 = 23.4 Hz)
        rf_smooth_ += (static_cast<int32_t>(rf_avg) - rf_smooth_) >> 3;
        const int32_t audio_avg = static_cast<int32_t>(audio_mag_sum >> 5);
        audio_smooth_ += (audio_avg - audio_smooth_) >> 3;

        const uint32_t blocks = ++blocks_;
        if ((blocks & 63U) == 0U) {
            if (auto* ipc = standalone_bb::ipc<WfmRxIPC>()) {
                // Compress channel magnitude into a readable 0..100 bar
                uint32_t rf_pct = static_cast<uint32_t>(rf_smooth_ > 0 ? rf_smooth_ : 0) / 80U;
                if (rf_pct > 100U) rf_pct = 100U;

                uint32_t aud_pct = static_cast<uint32_t>(audio_smooth_ > 0 ? audio_smooth_ : 0) / 140U;
                if (aud_pct > 100U) aud_pct = 100U;

                ipc->audio_blocks = blocks;
                ipc->missed_buffers = standalone_bb::missed_buffers();
                ipc->rf_level = static_cast<uint16_t>(rf_pct);
                ipc->audio_level = static_cast<uint16_t>(aud_pct);
                ipc->stereo_locked = (stereo_enabled_ && stereo_decoder_.locked()) ? 1U : 0U;
                ipc->stereo_blend = stereo_enabled_ ? stereo_decoder_.blend_pct() : 0U;
                standalone_bb::signal_host();
            }
        }
    }

   private:
    void apply_bandwidth(uint8_t idx) {
        using Shift = dsp::decimate::FIRC8xR16x24FS4Decim4::Shift;
        if (idx > 2U) idx = 0U;
        current_bw_ = idx;
        if (idx == 0U) {
            decim_0_.configure(taps_200k_wfm_decim_0.taps, dsp::decimate::c8_to_c32_sat_scalar, Shift::Down);
            decim_1_.configure(taps_200k_wfm_decim_1.taps);
        } else if (idx == 1U) {
            decim_0_.configure(taps_180k_wfm_decim_0.taps, dsp::decimate::c8_to_c32_sat_scalar, Shift::Down);
            decim_1_.configure(taps_180k_wfm_decim_1.taps);
        } else {
            decim_0_.configure(taps_80k_wfm_decim_0.taps, dsp::decimate::c8_to_c32_sat_scalar, Shift::Down);
            decim_1_.configure(taps_80k_wfm_decim_1.taps);
        }
    }

    std::array<complex16_t, 512> dst_{};
    const buffer_c16_t dst_buffer_{dst_.data(), dst_.size()};
    const buffer_s16_t work_audio_buffer_{
        reinterpret_cast<int16_t*>(dst_.data()),
        sizeof(dst_) / sizeof(int16_t)};

    std::array<int16_t, 128> stereo_work_{};
    const buffer_s16_t stereo_work_buffer_{stereo_work_.data(), stereo_work_.size()};

    dsp::decimate::FIRC8xR16x24FS4Decim4 decim_0_{};
    dsp::decimate::FIRC16xR16x16Decim2 decim_1_{};
    dsp::demodulate::FM demod_{};
    dsp::decimate::DecimateBy2CIC4Real audio_dec_1_{};
    dsp::decimate::DecimateBy2CIC4Real audio_dec_2_{};
    dsp::decimate::FIR64AndDecimateBy2Real audio_filter_{};

    WfmStereoDecoder stereo_decoder_{};
    dsp::decimate::DecimateBy2CIC4Real lr_dec_2_{};
    dsp::decimate::FIR64AndDecimateBy2Real lr_filter_{};

    IIRBiquadFilter hpf_{};
    IIRBiquadFilter deemph_{};
    IIRBiquadFilter hpf_diff_{};
    IIRBiquadFilter deemph_diff_{};

    uint32_t last_config_seq_{0};
    volatile bool reconfig_pending_{false};
    volatile uint8_t pending_bw_{0};
    volatile bool pending_stereo_{true};

    uint8_t current_bw_{0};
    bool stereo_enabled_{true};
    uint32_t blocks_{0};
    int32_t rf_smooth_{0};
    int32_t audio_smooth_{0};
};

}  // namespace

int main() {
    audio::dma::init_audio_out();

    static StandaloneWfmProcessor processor;
    standalone_bb::run(processor, baseband::Direction::Receive, WfmRxIPC::kBasebandSampleRate, true);

    audio::dma::disable();
    return 0;
}
