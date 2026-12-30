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

#include "proc_wfm_audio.hpp"

#include "portapack_shared_memory.hpp"
#include "audio_output.hpp"
#include "dsp_fft.hpp"
#include "event_m4.hpp"
#include "audio_dma.hpp"

#include <cstdint>

void WfmStereoDecoder::process_rds_24k_block(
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
    static constexpr uint16_t kSynA = 0x0FC;
    static constexpr uint16_t kSynB = 0x198;
    static constexpr uint16_t kSynC = 0x168;
    static constexpr uint16_t kSynCp = 0x350;
    static constexpr uint16_t kSynD = 0x1B4;

    // Cache hot filter/Costas state in registers across the entire 16-sample block.
    float lx1i = rds_lx1i_, lx2i = rds_lx2i_, ly1i = rds_ly1i_, ly2i = rds_ly2i_;
    float lx1q = rds_lx1q_, lx2q = rds_lx2q_, ly1q = rds_ly1q_, ly2q = rds_ly2q_;
    uint32_t c_phase = rds_c_phase_;
    float c_freq = rds_c_freq_;
    float agc = rds_agc_;
    const float inv_agc = 1.0f / ((agc > 0.02f) ? agc : 0.02f);  // 1 vdiv per 16 samples!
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

        // 10-sample moving-sum half-symbol matched filter
        mf_sum += ir - rds_mf_buf_[mf_ptr];
        rds_mf_buf_[mf_ptr] = ir;
        if (++mf_ptr >= 10) mf_ptr = 0;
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

                rds_bit_hist_ = ((rds_bit_hist_ << 1) | bit) & 0x03FFFFFFU;
                rds_bcnt_++;

                if (rds_sync_ == 0U) {
                    if (calc_rds_syndrome(rds_bit_hist_) == kSynA) {
                        rds_ba_ = static_cast<uint16_t>((rds_bit_hist_ >> 10) & 0xFFFFU);
                        rds_sync_ = 1U;
                        rds_bcnt_ = 0U;
                    }
                } else if (rds_bcnt_ == 26U) {
                    const uint16_t syn = calc_rds_syndrome(rds_bit_hist_);
                    const uint16_t dat = static_cast<uint16_t>((rds_bit_hist_ >> 10) & 0xFFFFU);
                    rds_bcnt_ = 0U;

                    if (rds_sync_ == 1U && syn == kSynB) {
                        rds_bb_ = dat;
                        rds_sync_ = 2U;
                    } else if (rds_sync_ == 2U && (syn == kSynC || syn == kSynCp)) {
                        rds_bc_ = dat;
                        rds_c_prime_ = (syn == kSynCp);
                        rds_sync_ = 3U;
                    } else if (rds_sync_ == 3U && syn == kSynD) {
                        const RDSGroupMessage msg{rds_ba_, rds_bb_, rds_bc_, dat, rds_c_prime_, false, 0, rds_generation_};
                        shared_memory.application_queue.push(msg);
                        rds_sync_ = 4U;
                    } else if (rds_sync_ == 4U && syn == kSynA) {
                        rds_ba_ = dat;
                        rds_sync_ = 1U;
                    } else {
                        rds_sync_ = 0U;
                    }
                }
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

void WidebandFMAudio::execute(const buffer_c8_t& buffer) {
    if (!configured) {
        return;
    }

    // Only the processing thread applies frequency-only direction changes.
    if (requested_fs4_direction_.load(std::memory_order_relaxed) != applied_fs4_direction_)
        configure_fs4(decim_0_taps_);

    // Apply staged stereo/RDS resets on the processing thread at a buffer boundary
    // so live decoder state and filter taps are never mutated mid-execution.
    if (stereo_reset_pending_.exchange(false, std::memory_order_acq_rel)) {
        chSysLock();
        const auto lr_taps = pending_lr_taps_;
        chSysUnlock();
        stereo_enabled = requested_stereo_enabled_.load(std::memory_order_relaxed);
        lr_filter.configure(lr_taps);
        stereo_decoder.reset();
        stereo_status_timer = 0;
        last_stereo_locked = false;
        const WFMStereoStatusMessage status_msg{false, 0};
        shared_memory.application_queue.push(status_msg);
    }

    const uint32_t req_rds_gen = requested_rds_generation_.load(std::memory_order_acquire);
    if (req_rds_gen != applied_rds_generation_) {
        applied_rds_generation_ = req_rds_gen;
        stereo_decoder.set_rds_generation(req_rds_gen);
        stereo_decoder.reset_rds();
    }

    const auto decim_0_out = decim_0.execute(buffer, dst_buffer);
    const auto channel = decim_1.execute(decim_0_out, dst_buffer);

    // TODO: Feed channel_stats post-decimation data?
    feed_channel_stats(channel);

    spectrum_samples += channel.count;
    if (spectrum_samples >= spectrum_interval_samples) {
        spectrum_samples -= spectrum_interval_samples;
        channel_spectrum.feed(channel, channel_filter_low_f, channel_filter_high_f, channel_filter_transition);
    }

    /* 384kHz complex<int16_t>[256]  for wfm
     * -> FM demodulation
     * -> 384kHz int16_t[256] */
    /* TODO: To improve adjacent channel rejection, implement complex channel filter:
     *		pass < +/- 100kHz, stop > +/- 200kHz
     */

    /* 96kHz complex<int16_t>[64]  for wfmam NOAA
     * -> FM demodulation
     * -> 96kHz int16_t[64] */

    auto audio_oversampled = demod.execute(channel, work_audio_buffer);  // fs 384khz wfm , 96khz wfmam for NOAA

    /* 384kHz int16_t[256]     for wfm
     * -> 4th order CIC decimation by 2, gain of 1
     * -> 192kHz int16_t[128] */

    /* 96kHz int16_t[64]     for wfam
     * -> 4th order CIC decimation by 2, gain of 1
     * -> 48kHz int16_t[32] */

    auto audio_4fs = audio_dec_1.execute(audio_oversampled, work_audio_buffer);

    const bool is_wfm = (decim_1.decimation_factor() == 2);
    const bool run_stereo = is_wfm && stereo_enabled;
    buffer_s16_t lr_4fs{stereo_work_buffer.p, audio_4fs.count, audio_4fs.sampling_rate};
    if (run_stereo) {
        stereo_decoder.execute(audio_4fs, lr_4fs);
    } else if (is_wfm) {
        stereo_decoder.execute_rds_mono(audio_4fs);
    }

    /* 192kHz int16_t[128]   for wfm
     * -> 4th order CIC decimation by 2, gain of 1
     * -> 96kHz int16_t[64] */

    /* 48kHz int16_t[32]     for wfman
     * -> 4th order CIC decimation by 2, gain of 1
     * -> 24kHz int16_t[16] */

    auto audio_2fs = audio_dec_2.execute(audio_4fs, work_audio_buffer);

    // Input: 96kHz int16_t[64]
    // Skip audio_spectrum FFT while WFM stereo is active to keep generous M4 CPU margin.
    if (!run_stereo) {
        audio_spectrum_timer++;
        if (audio_spectrum_timer == 50) {
            audio_spectrum_timer = 0;
            audio_spectrum_state = FEED;
        }

        switch (audio_spectrum_state) {
            case FEED:
                // Convert audio to "complex" just so the FFT can be done :/
                for (size_t i = 0; i < 64; i++) {
                    complex_audio[i] = {(int16_t)(work_audio_buffer.p[i] / 32), (int16_t)0};
                }
                audio_spectrum_decimator.feed(
                    complex_audio_buffer,
                    [this](const buffer_c16_t& data) {
                        this->post_message(data);
                    });
                break;
            case FFT:
                // Spread the FFT workload in time to avoid making the audio skip
                // "8" comes from the log2() of the size of audio_spectrum: log2(256) = 8
                if (fft_step < 8) {
                    fft_c_preswapped(audio_spectrum, fft_step, fft_step + 1);
                    fft_step++;
                } else {
                    constexpr float mag_scale = 5.0f;
                    const size_t spectrum_end = spectrum.db.size();
                    for (size_t i = 0; i < spectrum_end; i++) {
                        // const auto corrected_sample = spectrum_window_hamming_3(audio_spectrum, i);
                        const auto corrected_sample = audio_spectrum[i];
                        const auto mag2 = magnitude_squared(corrected_sample * (1.0f / 32768.0f));
                        const float db = mag2_to_dbv_norm(mag2);
                        const unsigned int v = (db * mag_scale) + 255.0f;
                        spectrum.db[i] = std::max(0U, std::min(255U, v));
                    }
                    AudioSpectrumMessage message{&spectrum};
                    shared_memory.application_queue.push(message);
                    audio_spectrum_state = IDLE;
                }
                break;
            default:
                break;
        }
    }

    /* 96kHz int16_t[64]         for wfm
     * -> FIR filter, <15kHz (0.156fs) pass, >19kHz (0.198fs) stop, gain of 1
     * -> 48kHz int16_t[32] */

    /* 24kHz int16_t[16]          for wfmam
     * -> FIR filter, <4.5kHz (0.1875fs) pass, >5.2kHz (0.2166fs) stop, gain of 1
     * -> 12kHz int16_t[8] */

    auto audio = audio_filter.execute(audio_2fs, work_audio_buffer);

    /* -> 48kHz int16_t[32]  for wfm  ,   */
    /* -> 12kHz int16_t[8]   for wfmam ,  */

    if (decim_1.decimation_factor() == 2) {
        if (stereo_enabled) {
            auto lr_2fs = lr_dec_2.execute(lr_4fs, stereo_work_buffer);
            auto lr_audio = lr_filter.execute(lr_2fs, stereo_work_buffer);
            audio_output.write_stereo(audio, lr_audio, WfmStereoDecoder::kDiffGain, stereo_decoder.blend());

            stereo_status_timer++;
            const bool locked = stereo_decoder.locked();
            if (locked != last_stereo_locked || stereo_status_timer >= 225) {
                stereo_status_timer = 0;
                last_stereo_locked = locked;
                const WFMStereoStatusMessage msg{locked, stereo_decoder.blend_pct()};
                shared_memory.application_queue.push(msg);
            }
        } else {
            audio_output.write(audio);  // we are in original wfm , decim_1.decimation_factor == 2
        }
    } else {
        audio_output.apt_write(audio);  // we are in added wfmam (noaa), decim_1.decimation_factor == 8
    }
}

void WidebandFMAudio::post_message(const buffer_c16_t& data) {
    // This is called when audio_spectrum_decimator is filled up to 256 samples
    fft_swap(data, audio_spectrum);
    audio_spectrum_state = FFT;
    fft_step = 0;
}

void WidebandFMAudio::configure_fs4(const std::array<int16_t, 24>& taps) {
    // Keep the short first-stage update coherent with the processing thread.
    chSysLock();
    decim_0_taps_ = taps;
    const auto direction = requested_fs4_direction_.load(std::memory_order_relaxed);
    using Shift = dsp::decimate::FIRC8xR16x24FS4Decim4::Shift;
    decim_0.configure(decim_0_taps_, dsp::decimate::c8_to_c32_sat_scalar,
                      direction == RxFs4Direction::Up ? Shift::Up : Shift::Down);
    applied_fs4_direction_ = direction;
    chSysUnlock();
}

void WidebandFMAudio::on_message(const Message* const message) {
    switch (message->id) {
        case Message::ID::RxFs4Config:
            requested_fs4_direction_.store(
                static_cast<const RxFs4ConfigMessage*>(message)->direction,
                std::memory_order_relaxed);
            break;

        case Message::ID::UpdateSpectrum:
        case Message::ID::SpectrumStreamingConfig:
            channel_spectrum.on_message(message);
            break;

        case Message::ID::WFMConfigure:
            configure_wfm(*reinterpret_cast<const WFMConfigureMessage*>(message));
            break;

        case Message::ID::WFMAMConfigure:
            configure_wfmam(*reinterpret_cast<const WFMAMConfigureMessage*>(message));
            break;

        case Message::ID::WFMRdsReset:
            requested_rds_generation_.store(
                static_cast<const WFMRdsResetMessage*>(message)->generation,
                std::memory_order_release);
            break;

        case Message::ID::CaptureConfig:
            capture_config(*reinterpret_cast<const CaptureConfigMessage*>(message));
            break;

        default:
            break;
    }
}

void WidebandFMAudio::configure_wfm(const WFMConfigureMessage& message) {
    constexpr size_t decim_0_input_fs = baseband_fs;
    constexpr size_t decim_0_output_fs = decim_0_input_fs / decim_0.decimation_factor;
    constexpr size_t decim_1_input_fs = decim_0_output_fs;

    configure_fs4(message.decim_0_filter.taps);
    // decim_1.configure(message.decim_1_filter.taps);  // Original .

    // TODO dynamic decim1 ,  with decimation 2 / 8 and  16 x taps , / 32 taps .
    // Temptatively , I splitted, in two WidebandFMAudio::configure_wfm / WidebandFMAudio::configure_wfmam and dynamically /2, /8  (here /2)
    // decim_1.set<dsp::decimate::FIRC16xR16x16Decim2>().configure(message.decim_1_filter.taps);   // for wfm
    // decim_1.set<dsp::decimate::FIRC16xR16x32Decim8>().configure(taps_84k_wfmam_decim_1.taps); // for wfmam
    decim_1.set<dsp::decimate::FIRC16xR16x16Decim2>().configure(message.decim_1_filter.taps);  // for wfm
    size_t decim_1_output_fs = decim_1_input_fs / decim_1.decimation_factor();                 // wfm , decim_1.decimation_factor() = /2 , if applied after the line : decim_1.set<dsp::decimate::FIRC16xR16x16Decim2>().configure(message.decim_1_filter.taps);
    size_t demod_input_fs = decim_1_output_fs;

    spectrum_interval_samples = decim_1_output_fs / (message.stereo ? 20.0f : spectrum_rate_hz);
    spectrum_samples = 0;

    channel_filter_low_f = message.decim_1_filter.low_frequency_normalized * decim_1_input_fs;
    channel_filter_high_f = message.decim_1_filter.high_frequency_normalized * decim_1_input_fs;
    channel_filter_transition = message.decim_1_filter.transition_normalized * decim_1_input_fs;
    demod.configure(demod_input_fs, message.deviation);
    audio_filter.configure(message.audio_filter.taps);
    audio_output.configure(message.audio_hpf_config, message.audio_deemph_config);

    // Stage stereo filter/decoder reset for the processing thread at the next buffer boundary.
    chSysLock();
    pending_lr_taps_ = message.audio_filter.taps;
    chSysUnlock();
    requested_stereo_enabled_.store(message.stereo, std::memory_order_relaxed);
    stereo_reset_pending_.store(true, std::memory_order_release);

    channel_spectrum.set_decimation_factor(1);

    configured = true;
}

void WidebandFMAudio::configure_wfmam(const WFMAMConfigureMessage& message) {
    constexpr size_t decim_0_input_fs = baseband_fs;
    constexpr size_t decim_0_output_fs = decim_0_input_fs / decim_0.decimation_factor;
    constexpr size_t decim_1_input_fs = decim_0_output_fs;

    configure_fs4(message.decim_0_filter.taps);

    // decim_1.configure(message.decim_1_filter.taps);  // Original .
    // TODO dynamic decim1 ,  with decimation 2 / 8 and  16 x taps , / 32 taps .
    // Temptatively , I splitted, in two WidebandFMAudio::configure_wfm / WidebandFMAudio::configure_wfmam  and dynamically /2, /8 . (here /8)
    // decim_1.set<dsp::decimate::FIRC16xR16x16Decim2>().configure(message.decim_1_filter.taps);  // for wfm
    // decim_1.set<dsp::decimate::FIRC16xR16x32Decim8>().configure(message.decim_1_filter.taps);    // for wfmam
    decim_1.set<dsp::decimate::FIRC16xR16x32Decim8>().configure(message.decim_1_filter.taps);  // for wfmam
    size_t decim_1_output_fs = decim_1_input_fs / decim_1.decimation_factor();                 // wfmam,  decim_1.decimation_factor() = /8 ,if applied after the line, decim_1.set<dsp::decimate::FIRC16xR16x16Decim2>().configure(message.decim_1_filter.taps);
    size_t demod_input_fs = decim_1_output_fs;

    requested_stereo_enabled_.store(false, std::memory_order_relaxed);
    stereo_reset_pending_.store(true, std::memory_order_release);
    spectrum_interval_samples = decim_1_output_fs / spectrum_rate_hz;
    spectrum_samples = 0;

    channel_filter_low_f = message.decim_1_filter.low_frequency_normalized * decim_1_input_fs;
    channel_filter_high_f = message.decim_1_filter.high_frequency_normalized * decim_1_input_fs;
    channel_filter_transition = message.decim_1_filter.transition_normalized * decim_1_input_fs;
    demod.configure(demod_input_fs, message.deviation);
    audio_filter.configure(message.audio_filter.taps);
    audio_output.configure(message.audio_hpf_config, message.audio_deemph_config);

    channel_spectrum.set_decimation_factor(1);

    configured = true;
}

void WidebandFMAudio::capture_config(const CaptureConfigMessage& message) {
    if (message.config) {
        audio_output.set_stream(std::make_unique<StreamInput>(message.config));
    } else {
        audio_output.set_stream(nullptr);
    }
}

int main() {
    audio::dma::init_audio_out();

    EventDispatcher event_dispatcher{std::make_unique<WidebandFMAudio>()};
    event_dispatcher.run();
    return 0;
}
