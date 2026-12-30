#ifndef __NR_DEFS_HPP__
#define __NR_DEFS_HPP__

#include <cstddef>
#include <cstdint>

namespace nr {

static constexpr uint32_t kFs15k = 3840000u;
static constexpr uint32_t kBw15k = 3500000u;
static constexpr uint32_t kFs30k = 7680000u;
static constexpr uint32_t kBw30k = 7000000u;
static constexpr size_t kFftSize = 256u;
static constexpr uint32_t kCpSamples = 18u;
static constexpr uint32_t kSymStride = 274u;
static constexpr uint32_t kSsbSamples = 1096u;
static constexpr uint32_t kPeriod15kSamples = 76800u;
static constexpr uint32_t kPeriod30kSamples = 153600u;

enum class Band : uint8_t {
    N78 = 0,
    N28 = 1,
    N1 = 2,
    N3 = 3,
    N7 = 4,
    N8 = 5,
    N20 = 6,
    N41 = 7,
    N77 = 8,
    N71 = 9,
    N2 = 10,
    N5 = 11,
    N66 = 12,
    N40 = 13,
    ALL = 14,
};

enum class SyncState : uint8_t {
    Searching = 0,
    PssLock = 1,
    SssLock = 2,
    DmrsLock = 3,
    MibLock = 4,
};

struct CellInfo {
    uint16_t pci{0u};
    uint16_t nid1{0u};
    uint16_t sfn{0u};
    int16_t cfo_hz{0};
    int16_t rsrp_dbm{-140};
    int8_t rssi_dbm{-120};
    int8_t rsrq_db{-20};
    int8_t snr_db{0};
    uint8_t nid2{0u};
    uint8_t ssb_index{0u};
    uint8_t ssb_scs_khz{30u};
    uint8_t common_scs_khz{0u};
    uint8_t k_ssb{0u};
    uint8_t dmrs_type_a_pos{2u};
    uint8_t coreset0{0u};
    uint8_t search_space0{0u};
    uint8_t flags{0u};

    static constexpr uint8_t kFlagValidSss = 1u << 0;
    static constexpr uint8_t kFlagValidDmrs = 1u << 1;
    static constexpr uint8_t kFlagValidMib = 1u << 2;
    static constexpr uint8_t kFlagHalfFrame = 1u << 3;
    static constexpr uint8_t kFlagCellBarred = 1u << 4;
    static constexpr uint8_t kFlagIntraNotAllowed = 1u << 5;
    static constexpr uint8_t kFlagLmax4 = 1u << 6;
    static constexpr uint8_t kFlagSib1Present = 1u << 7;
};

}  // namespace nr

#endif
