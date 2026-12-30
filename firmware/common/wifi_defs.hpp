#ifndef __WIFI_DEFS_HPP__
#define __WIFI_DEFS_HPP__

#include <cstdint>

namespace wifi {

constexpr uint32_t kDsssFs = 11000000u;
constexpr uint32_t kDsssBw = 14000000u;
constexpr uint8_t kMinChannel = 1u;
constexpr uint8_t kMaxChannel2g = 13u;

inline constexpr uint64_t channel_to_freq_hz(uint8_t ch) {
    if (ch >= 1u && ch <= 13u) {
        return 2407000000ULL + static_cast<uint64_t>(ch) * 5000000ULL;
    }
    if (ch == 14u) {
        return 2484000000ULL;
    }
    return 2412000000ULL;
}

enum class Security : uint8_t {
    Open = 0,
    Wep = 1,
    Wpa = 2,
    Wpa2Psk = 3,
    Wpa2Ent = 4,
    WpaWpa2 = 5,
    Wpa2Wpa3 = 6,
    Wpa3Sae = 7,
};

constexpr uint8_t kFlagFcsOk = 0x01u;
constexpr uint8_t kFlagProbeResp = 0x02u;
constexpr uint8_t kFlagWps = 0x04u;
constexpr uint8_t kFlagHt11n = 0x08u;
constexpr uint8_t kFlagVht11ac = 0x10u;
constexpr uint8_t kFlagHe11ax = 0x20u;
constexpr uint8_t kFlagHidden = 0x40u;

struct BeaconPacket {
    uint8_t bssid[6]{};
    uint8_t ds_channel{0u};
    uint8_t ssid_len{0u};
    char ssid[33]{};
    uint16_t beacon_int{0u};
    uint16_t cap_info{0u};
    int8_t rssi_db{-96};
    Security security{Security::Open};
    uint8_t flags{0u};
    uint8_t reserved{0u};
};

}  // namespace wifi

#endif
