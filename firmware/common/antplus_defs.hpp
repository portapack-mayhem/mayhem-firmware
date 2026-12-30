#ifndef __ANTPLUS_DEFS_HPP__
#define __ANTPLUS_DEFS_HPP__

#include <cstdint>

namespace antplus {

constexpr uint32_t kFs = 4000000u;
constexpr uint32_t kBw = 4000000u;
constexpr uint32_t kDecimFs = 2000000u;
constexpr uint32_t kDefaultFreqHz = 2457000000u;

constexpr uint8_t kDevPower = 11u;
constexpr uint8_t kDevControl = 16u;
constexpr uint8_t kDevFec = 17u;
constexpr uint8_t kDevLev = 20u;
constexpr uint8_t kDevEnv = 25u;
constexpr uint8_t kDevMuscleO2 = 31u;
constexpr uint8_t kDevShifting = 34u;
constexpr uint8_t kDevBikeLight = 35u;
constexpr uint8_t kDevRadar = 40u;
constexpr uint8_t kDevWeight = 119u;
constexpr uint8_t kDevHrm = 120u;
constexpr uint8_t kDevBikeSpdCad = 121u;
constexpr uint8_t kDevBikeCad = 122u;
constexpr uint8_t kDevBikeSpd = 123u;
constexpr uint8_t kDevStride = 124u;

constexpr uint8_t kFlagLsbFirst = 0x01u;
constexpr uint8_t kFlagExtended = 0x02u;

struct Packet {
    uint16_t device_id{0u};
    uint8_t device_type{0u};
    uint8_t trans_type{0u};
    uint8_t msg_type{0x4Eu};
    int8_t max_db{-96};
    uint8_t flags{0u};
    uint8_t reserved{0u};
    uint8_t data[8]{};
};

}  // namespace antplus

#endif
