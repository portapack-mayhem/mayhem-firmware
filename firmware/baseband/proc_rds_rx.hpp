#ifndef __PROC_RDS_RX_H__
#define __PROC_RDS_RX_H__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"
#include "dsp_decimate.hpp"
#include "dsp_demodulate.hpp"
#include "message.hpp"

#include <array>
#include <cstdint>

class RDSProcessor : public BasebandProcessor {
   public:
    RDSProcessor();
    void execute(const buffer_c8_t& buffer) override;

   private:
    static constexpr size_t baseband_fs = 3072000;
    static constexpr size_t mpx_fs = 384000;

    std::array<complex16_t, 512> dst_0{};
    const buffer_c16_t dst_buffer_0{dst_0.data(), dst_0.size()};

    // 384 kHz fixed-point FM demod output (256 samples), decimated in-place to 192 kHz (128 samples).
    std::array<int16_t, 256> mpx_audio{};
    const buffer_s16_t mpx_buffer{mpx_audio.data(), mpx_audio.size()};

    // 3072 -> 768 -> 384 kHz with the WFM audio filters, then 384 -> 192 kHz CIC4 /2.
    dsp::decimate::FIRC8xR16x24FS4Decim4 decim_0{};
    dsp::decimate::FIRC16xR16x16Decim2 decim_channel{};
    dsp::demodulate::FM demod_fm{};
    dsp::decimate::DecimateBy2CIC4Real mpx_decim{};

    // 256-entry sine LUTs built from a 65-entry quarter-wave integer table (zero libm dependency).
    std::array<float, 256> sin_lut_{};
    std::array<uint32_t, 256> cos_sin_q15_{};

    // 19 kHz pilot BPF + PLL (provides coherent 3 * 19 kHz = 57 kHz LO when pilot is locked).
    float bpf_x1_{0.0f};
    float bpf_x2_{0.0f};
    float bpf_y1_{0.0f};
    float bpf_y2_{0.0f};
    uint32_t pll_phase_{0};
    float pll_freq_{0.0f};
    float pilot_coh_{0.0f};
    float pilot_pwr_{0.0f};
    float pilot_blend_{0.0f};
    bool pilot_locked_{false};

    // 192 kHz -> 24 kHz CIC2 /8 + free-running 57 kHz NCO fallback when no 19 kHz pilot is present.
    uint32_t rds_ii1_{0}, rds_ii2_{0}, rds_ic1_{0}, rds_ic2_{0};
    uint32_t rds_qi1_{0}, rds_qi2_{0}, rds_qc1_{0}, rds_qc2_{0};
    uint32_t rds_mono_phase_{0};

    // 24 kHz 2nd-order Butterworth LPF (fc = 2.4 kHz), AGC, and BPSK Costas loop (+/-60 Hz).
    float rds_lx1i_{0.0f}, rds_lx2i_{0.0f}, rds_ly1i_{0.0f}, rds_ly2i_{0.0f};
    float rds_lx1q_{0.0f}, rds_lx2q_{0.0f}, rds_ly1q_{0.0f}, rds_ly2q_{0.0f};
    uint32_t rds_c_phase_{0};
    float rds_c_freq_{0.0f};
    float rds_agc_{0.2f};

    // 10-sample moving-sum half-symbol matched filter, Gardner timing recovery, and Manchester decoder.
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

    enum class SyncState : uint8_t {
        UNSYNCED = 0,
        EXPECT_B = 1,
        EXPECT_C = 2,
        EXPECT_D = 3,
        EXPECT_A = 4
    };
    SyncState sync_state_{SyncState::UNSYNCED};
    uint32_t bit_history_{0};
    uint8_t bits_counted_{0};
    uint16_t block_a_{0};
    uint16_t block_b_{0};
    uint16_t block_c_{0};
    bool is_c_prime_{false};

    static constexpr uint16_t SYNDROME_A = 0x00FC;
    static constexpr uint16_t SYNDROME_B = 0x0198;
    static constexpr uint16_t SYNDROME_C = 0x0168;
    static constexpr uint16_t SYNDROME_Cp = 0x0350;
    static constexpr uint16_t SYNDROME_D = 0x01B4;

    void process_rds_24k_block(const int32_t* const oi_buf, const int32_t* const oq_buf, const size_t count);
    void process_bit(uint8_t bit);
    static uint16_t calc_syndrome(uint32_t vec);

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive, false};
    RSSIThread rssi_thread{};
};

#endif  // __PROC_RDS_RX_H__
