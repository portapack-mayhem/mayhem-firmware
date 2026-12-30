#ifndef __UMTS_DEFS_HPP__
#define __UMTS_DEFS_HPP__

#include <cstdint>

namespace umts {

constexpr uint32_t kChipRate = 3840000u;
constexpr uint32_t kFs = 7680000u;
constexpr uint32_t kBw = 5000000u;
constexpr uint32_t kChipsPerSlot = 2560u;
constexpr uint32_t kSamplesPerSlot = 5120u;
constexpr uint32_t kSlotsPerFrame = 15u;
constexpr uint32_t kSamplesPerFrame = 76800u;
constexpr uint32_t kHeaderChips = 256u;
constexpr uint32_t kHeaderSamples = 512u;

enum class Band : uint8_t {
    B1_2100 = 0,
    B8_900 = 1,
    B2_1900 = 2,
    B5_850 = 3,
    B4_1700 = 4,
    All = 5,
};

enum class SyncState : uint8_t {
    Searching = 0,
    SlotLock = 1,
    FrameLock = 2,
    PscLock = 3,
    BchLock = 4,
};

constexpr uint8_t kFlagValidMib = 0x01u;
constexpr uint8_t kFlagValidSib1 = 0x02u;
constexpr uint8_t kFlagValidSib3 = 0x04u;
constexpr uint8_t kFlagSttd = 0x08u;
constexpr uint8_t kFlagSib4Present = 0x10u;
constexpr uint8_t kFlagValidRac = 0x20u;
constexpr uint8_t kFlagMnc3Digits = 0x40u;

struct CellInfo {
    uint32_t cell_id{0u};
    uint16_t psc{0u};
    uint16_t sfn{0u};
    uint16_t mcc{0u};
    uint16_t mnc{0u};
    uint16_t lac{0u};
    int16_t rscp_dbm{-140};
    int16_t cfo_hz{0};
    uint16_t psch_quality{0u};
    uint8_t scg{0u};
    uint8_t rac{0u};
    uint8_t mib_vtag{0u};
    int8_t ecio_db{-24};
    int8_t rssi_dbm{-120};
    int8_t snr_db{0};
    uint8_t flags{0u};
    uint8_t reserved{0u};
};

}  // namespace umts

#endif
