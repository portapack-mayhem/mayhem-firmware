#ifndef __LTE_DEFS_HPP__
#define __LTE_DEFS_HPP__

#include <cstddef>
#include <cstdint>

namespace lte {

static constexpr uint32_t kBasebandFs = 1920000u;
static constexpr uint32_t kBasebandBw = 1750000u;
static constexpr size_t kFftSize = 128u;
static constexpr uint32_t kSlotSamples = 960u;
static constexpr uint32_t kHalfFrameSamples = 9600u;
static constexpr uint32_t kFrameSamples = 19200u;

enum class Band : uint8_t {
    B1 = 0,
    B3 = 1,
    B7 = 2,
    B8 = 3,
    B20 = 4,
    B28 = 5,
    B2 = 6,
    B4 = 7,
    B5 = 8,
    B12 = 9,
    B13 = 10,
    B38 = 11,
    B40 = 12,
    B41 = 13,
    ALL = 14,
};

enum class SyncState : uint8_t {
    Searching = 0,
    PssLock = 1,
    SssLock = 2,
    MibLock = 3,
};

struct CellInfo {
    uint16_t pci{0u};
    uint16_t sfn{0u};
    int16_t cfo_hz{0};
    int16_t rsrp_dbm{-140};
    int8_t rssi_dbm{-120};
    int8_t rsrq_db{-20};
    int8_t snr_db{0};
    uint8_t nid1{0u};
    uint8_t nid2{0u};
    uint8_t bw_idx{0xFFu};
    uint8_t tx_antennas{0u};
    uint8_t phich_dur{0u};
    uint8_t phich_ng{0u};
    uint8_t flags{0u};

    static constexpr uint8_t kFlagValidSss = 1u << 0;
    static constexpr uint8_t kFlagValidMib = 1u << 1;
    static constexpr uint8_t kFlagTdd = 1u << 2;
    static constexpr uint8_t kFlagExtCp = 1u << 3;
};

}  // namespace lte

#endif
