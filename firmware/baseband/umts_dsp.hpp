#ifndef __UMTS_DSP_HPP__
#define __UMTS_DSP_HPP__

#include <cstddef>
#include <cstdint>

#include "complex.hpp"
#include "umts_defs.hpp"

namespace umts {

struct PschResult {
    bool found{false};
    uint16_t lag{0u};
    uint16_t quality{0u};
    int16_t coarse_cfo_hz{0};
};

struct SschResult {
    bool found{false};
    bool sttd{false};
    uint8_t scg{0u};
    uint8_t slot0_offset{0u};
    uint16_t quality{0u};
    int16_t refined_cfo_hz{0};
};

struct CpichResult {
    bool found{false};
    uint16_t psc{0u};
    int16_t rscp_dbm{-140};
    int8_t ecio_db{-24};
    int8_t snr_db{0};
    int16_t fine_cfo_hz{0};
    bool sttd{false};
};

struct GoldGen {
    uint32_t xi{1u};
    uint32_t xq{0x01008u};
    uint32_t yi{0x3FFFFu};
    uint32_t yq{0x2FAA8u};

    void init(uint16_t psc, uint32_t chip_offset);
    void step_chip(uint8_t& bi, uint8_t& bq);
};

struct SibReasm {
    uint8_t data[64];
    uint16_t bit_len{0u};
    uint8_t seg_count{0u};
    uint8_t next_idx{0u};
    bool active{false};
};

struct RrcState {
    SibReasm sib[3];
    uint16_t last_sfn_prime{0xFFFFu};
    uint8_t sfn_streak{0u};
    bool parity_locked{false};

    void reset();
};

struct ViterbiState {
    alignas(4) int16_t pm[2][256];
    uint32_t tb[270][8];
    int8_t tti_llrs[540];
    uint16_t step{0u};
    uint8_t cur_buf{0u};
    bool running{false};

    void start(const int8_t* frame0_270, const int8_t* frame1_270);
    void run_steps(uint16_t count);
    bool finish(uint8_t* out_bits_262);
};

struct WorkScratch {
    union {
        struct {
            uint32_t acc[kSamplesPerSlot];
            int16_t inner_i[kChipsPerSlot + kHeaderChips];
            int16_t inner_q[kChipsPerSlot + kHeaderChips];
        } psch;
        struct {
            int16_t scores[kSlotsPerFrame][16];
            int16_t signed_scores[kSlotsPerFrame][16];
        } ssch;
        struct {
            ViterbiState vit;
            int8_t frame_llrs[2][270];
            uint8_t dec_bits[262];
            uint32_t frame_code[kSlotsPerFrame * 160u];
        } bch;
    };
};

static_assert(sizeof(WorkScratch) == 31744u, "WorkScratch size changed");

void init_frame_code(uint16_t psc, uint32_t* code_2400);

int32_t fast_atan2_deg16(int32_t y, int32_t x);
int16_t cos_q14(uint16_t phase);
int16_t sin_q14(uint16_t phase);
int8_t rssi_dbm_from_power(uint32_t mean_pwr);
int16_t log10_approx_x10(uint32_t val);

void psch_clear_acc(uint32_t* acc);
void psch_accumulate_2slots(const complex8_t* samples,
                            size_t num_samples,
                            int16_t dc_i_q4,
                            int16_t dc_q_q4,
                            uint32_t* acc,
                            int16_t* inner_i,
                            int16_t* inner_q);
PschResult psch_find_peak(const complex8_t* samples,
                          size_t num_samples,
                          int16_t dc_i_q4,
                          int16_t dc_q_q4,
                          const uint32_t* acc,
                          uint8_t num_slots_acc);

SschResult detect_ssch(const complex8_t* headers_15x512,
                       int16_t dc_i_q4,
                       int16_t dc_q_q4,
                       int16_t cfo_hz,
                       WorkScratch& scratch);

CpichResult detect_cpich_psc(const complex8_t* two_slots,
                             size_t num_samples,
                             int16_t dc_i_q4,
                             int16_t dc_q_q4,
                             uint8_t scg,
                             int16_t coarse_cfo_hz,
                             int8_t rssi_dbm);

struct SlotDemodMetrics {
    int32_t cpich_h_i{0};
    int32_t cpich_h_q{0};
    int32_t cpich_h2_pwr{0};
    int32_t cpich_h1_pwr{0};
    int16_t cfo_err_hz{0};
    int16_t rscp_dbm{-140};
    int8_t ecio_db{-24};
    int8_t snr_db{0};
    int8_t timing_err{0};
};

void demod_slot_cpich_pccpch(const complex8_t* slot_samples,
                             size_t num_samples,
                             int16_t dc_i_q4,
                             int16_t dc_q_q4,
                             const uint32_t* slot_code_160,
                             int16_t cfo_hz,
                             bool use_sttd,
                             bool check_early_late,
                             int8_t* out_18_llrs,
                             int8_t rssi_dbm,
                             SlotDemodMetrics& metrics);

bool parse_bch_rrc(const uint8_t* bits_246, RrcState& rrc, CellInfo& info);

}  // namespace umts

#endif
