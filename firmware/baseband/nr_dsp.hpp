#ifndef __NR_DSP_HPP__
#define __NR_DSP_HPP__

#include <cstddef>
#include <cstdint>

#include "complex.hpp"
#include "nr_defs.hpp"

namespace nr {

struct PssTemplates {
    int8_t pss_fd[3][127]{};
    int8_t sss_x0[127]{};
    int8_t sss_x1[127]{};
    complex16_t pss_td[3][256]{};
    complex16_t pss_fft_dec2_a[3][256]{};
    complex16_t pss_fft_dec2_b[3][256]{};
};

struct PssResult {
    bool found{false};
    int32_t peak_pos{0};
    uint8_t nid2{0u};
    int32_t cfo_step_32{0};
    int16_t cfo_hz{0};
    uint16_t quality{0u};
};

struct PssCandidates {
    PssResult cand[2]{};
    uint8_t count{0u};
};

struct SssResult {
    bool found{false};
    uint16_t nid1{0u};
    uint8_t nid2{0u};
    uint16_t pci{0u};
    int16_t refined_cfo_hz{0};
    int16_t rsrp_dbm{-140};
    int8_t rssi_dbm{-120};
    int8_t rsrq_db{-20};
    int8_t snr_db{0};
};

struct PbchResult {
    bool dmrs_valid{false};
    bool mib_valid{false};
    uint8_t ssb_index{0u};
    uint8_t common_scs_khz{0u};
    uint8_t k_ssb{0u};
    uint8_t dmrs_type_a_pos{2u};
    uint8_t coreset0{0u};
    uint8_t search_space0{0u};
    uint16_t sfn{0u};
    int16_t dmrs_rsrp_dbm{-140};
    int8_t dmrs_snr_db{0};
    uint8_t flags{0u};
};

struct WorkScratch {
    complex16_t ofdm_fft[4][256]{};
    complex16_t dmrs_h[240]{};
    int8_t pbch_llr[864]{};
    int16_t polar_llr[1024]{};
    uint8_t polar_u[1024]{};
    int16_t sss_eq_re[128]{};
    int16_t sss_eq_im[128]{};
    int16_t sss_masked_re[128]{};
    int16_t sss_masked_im[128]{};
    complex16_t dmrs_pilots[60]{};
    int16_t info_abs[56]{};
    uint16_t info_pos[56]{};
    uint8_t fft_in_shift{7u};
};

void init_templates(PssTemplates& tpl, WorkScratch& scratch);

void fft_256(complex16_t* data, bool inverse);

PssCandidates detect_pss(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t scs_khz,
    int32_t search_start,
    int32_t search_end,
    WorkScratch& scratch);

PssResult track_pss_fine(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t scs_khz,
    uint8_t nid2,
    int32_t expected_pos,
    int32_t radius);

SssResult decode_sss_and_ssb_fft(
    const complex8_t* cap,
    size_t cap_len,
    const PssTemplates& tpl,
    uint8_t scs_khz,
    const PssResult& pss,
    WorkScratch& scratch);

PbchResult decode_pbch(
    uint16_t pci,
    WorkScratch& scratch);

}  // namespace nr

#endif
