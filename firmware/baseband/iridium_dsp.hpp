#ifndef __IRIDIUM_DSP_HPP__
#define __IRIDIUM_DSP_HPP__

#include <cstddef>
#include <cstdint>

#include "complex.hpp"
#include "iridium_defs.hpp"

namespace iridium {

constexpr size_t kBurstCapLen = 2048u;

struct WorkScratch {
    complex16_t work[kBurstCapLen];
    complex16_t mf[kBurstCapLen];
    uint16_t syn1[31];
    bool syn_ready{false};
};

int8_t rssi_dbm_from_power(uint32_t mean_pwr);
uint32_t isqrt32(uint32_t n);
int32_t fast_atan2_deg16(int32_t y, int32_t x);
int16_t cos_q14(uint16_t phase);
int16_t sin_q14(uint16_t phase);

void init_bch_table(WorkScratch& scratch);

bool decode_ira_burst(const complex16_t* samples,
                      size_t count,
                      int8_t burst_rssi_dbm,
                      WorkScratch& scratch,
                      IraPacket& out_pkt);

}  // namespace iridium

#endif
