#ifndef __LTE_DSP_HPP__
#define __LTE_DSP_HPP__

#include <cstddef>
#include <cstdint>

#include "complex.hpp"
#include "lte_defs.hpp"

namespace lte {

struct PssTemplates {
    complex16_t pss_fd[3][62]{};
    complex16_t pss_td[3][128]{};
    complex16_t pss_fft_dec2[3][128]{};
};

struct PssResult {
    bool found{false};
    int32_t peak_pos{0};
    uint8_t nid2{0u};
    int32_t cfo_step_32{0};
    int16_t cfo_hz{0};
    uint16_t quality{0u};
};

struct SssResult {
    bool found{false};
    uint8_t nid1{0u};
    uint8_t nid2{0u};
    uint16_t pci{0u};
    bool is_tdd{false};
    bool ext_cp{false};
    uint8_t subframe{0u};
    int8_t snr_db{0};
};

struct PbchResult {
    bool valid{false};
    uint8_t bw_idx{0xFFu};
    uint8_t tx_antennas{0u};
    uint8_t phich_dur{0u};
    uint8_t phich_ng{0u};
    uint16_t sfn{0u};
};

struct CrsMetrics {
    bool valid{false};
    int16_t rsrp_dbm{-140};
    int8_t rssi_dbm{-120};
    int8_t rsrq_db{-20};
    int8_t snr_db{0};
};

struct WorkScratch {
    complex16_t pbch_fft[4][128]{};
    complex16_t h[4][72]{};
    complex16_t re_y[240]{};
    int32_t tmp_i[240]{};
    int32_t tmp_q[240]{};
    uint8_t re_k[240]{};
    int8_t soft_bits[480]{};
    uint64_t trace[120]{};
};

void init_pss_templates(PssTemplates& tpl, WorkScratch& scratch);

void fft_128(complex16_t* data, bool inverse);

PssResult detect_pss(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    int32_t search_start,
    int32_t search_end,
    WorkScratch& scratch);

PssResult track_pss_fine(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t nid2,
    int32_t expected_pos,
    int32_t radius);

SssResult decode_sss(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    const PssResult& pss,
    WorkScratch& scratch);

void process_crs_and_pbch(
    const complex8_t* cap,
    size_t cap_len,
    int32_t pss_pos,
    int32_t cfo_step_32,
    const SssResult& sss,
    WorkScratch& scratch,
    CrsMetrics& out_crs,
    PbchResult& out_pbch);

}  // namespace lte

#endif
