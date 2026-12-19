#ifndef __GSM_L1_L2_L3_HPP__
#define __GSM_L1_L2_L3_HPP__

#include <cstddef>
#include <cstdint>

#include "complex.hpp"
#include "gsm_defs.hpp"

namespace gsm {

struct SchSyncResult {
    bool found{false};
    int32_t best_offset{0};
    int32_t residual_dphi{0};
    uint16_t corr_quality{0};
    int8_t snr_db{0};
};

struct SchDecodeResult {
    bool valid{false};
    uint8_t bsic{0};
    uint8_t ncc{0};
    uint8_t bcc{0};
    uint32_t frame_number{0};
};

struct NormalBurstResult {
    bool found{false};
    int32_t timing_offset{0};
    int32_t phase_err{0};
    int8_t snr_db{0};
};

struct L3ParseResult {
    bool updated_cell{false};
    bool has_neighbors{false};
    NeighborList neighbors{};
};

int8_t log2_db_from_ratio(uint32_t num, uint32_t den);
int8_t sine_i8(uint8_t idx);

SchSyncResult correlate_and_demod_sch(
    const complex16_t* samples,
    size_t sample_count,
    int32_t search_start,
    int32_t search_end,
    int8_t soft_bits_out[78]);

NormalBurstResult correlate_and_demod_normal(
    const complex16_t* samples,
    size_t sample_count,
    int32_t expected_start,
    int32_t search_radius,
    uint8_t bcc,
    int8_t soft_bits_out[114]);

void viterbi_decode(
    const int8_t* soft_bits,
    size_t num_out_bits,
    uint8_t* out_bits);

SchDecodeResult decode_sch(const int8_t soft_bits[78]);

bool decode_bcch_block(
    const int8_t burst_soft[4][114],
    uint8_t l2_out[23]);

L3ParseResult parse_bcch_l3(
    const uint8_t l2[23],
    CellInfo& cell);

}  // namespace gsm

#endif
