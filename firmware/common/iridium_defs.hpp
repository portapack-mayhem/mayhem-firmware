#ifndef __IRIDIUM_DEFS_HPP__
#define __IRIDIUM_DEFS_HPP__

#include <cstdint>

namespace iridium {

constexpr uint32_t kFs = 2000000u;
constexpr uint32_t kBw = 1750000u;
constexpr uint32_t kDecim = 10u;
constexpr uint32_t kDecimFs = 200000u;
constexpr uint32_t kSymRate = 25000u;
constexpr uint32_t kSps = 8u;
constexpr uint32_t kDefaultFreqHz = 1626270833u;

constexpr uint8_t kFlagModeAlt = 0x01u;
constexpr uint8_t kFlagPagesValid = 0x02u;

struct IraPacket {
    int32_t doppler_hz{0};
    uint32_t last_tmsi{0u};
    int16_t pos_x_km{0};
    int16_t pos_y_km{0};
    int16_t pos_z_km{0};
    int16_t alt_km{0};
    int16_t lat_deg_x100{0};
    int16_t lon_deg_x100{0};
    uint16_t radius_km{0u};
    uint8_t sat_id{0u};
    uint8_t beam_id{0u};
    uint8_t slot{0u};
    uint8_t ra_interval{0u};
    uint8_t bch_errors{0u};
    uint8_t page_count{0u};
    uint8_t last_msc_id{0u};
    int8_t rssi_dbm{-120};
    int8_t snr_db{0};
    uint8_t flags{0u};
};

}  // namespace iridium

#endif
