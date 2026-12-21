/*
 * Region and deny tables for tx_guard.hpp. Sources: ERC/REC 70-03 (EU),
 * 47 CFR 15.249 and 15.231(e) (US), RSS-210 Issue 11 (CA).
 *
 * GPL-3.0-or-later.
 */

#ifndef SATELLITE_TX_REGIONS_HPP
#define SATELLITE_TX_REGIONS_HPP

#include <cstdint>

namespace ui::external_app::satellite_tx::guard {

// kHz: every edge is a whole kHz, and 32 bits keep the table small
struct Band {
    uint32_t lo_khz;
    uint32_t hi_khz;
};

struct Region {
    char name[9];
    Band bands[3];
    uint8_t band_count;
    uint32_t max_bw_hz;      // 0 = no class limit
    uint8_t duty_pct;        // 0 = no duty-cycle limit
    bool lab;                // bench row: the RF amp is allowed here
    uint16_t max_tx_ms;      // one transmission; 0 = app cap (60 s)
    uint8_t gap_factor;      // silence >= gap_factor x airtime; 0 = none
    uint16_t min_gap_ms;     // silence >= min_gap_ms; 0 = none
    uint8_t tx_gain_cap_db;  // TX VGA gain cap
};

inline constexpr uint8_t region_count = 9;

inline constexpr Region regions[region_count] = {
    {"CUSTOM", {{1000u, 6000000u}}, 1, 0u, 0, true, 0, 0, 0, 47},
    {"EU433-LP", {{433050u, 434790u}}, 1, 0u, 0, false, 0, 0, 0, 37},
    {"EU868", {{868000u, 868600u}}, 1, 0u, 1, false, 0, 0, 0, 37},
    {"US915", {{902000u, 928000u}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"US2400", {{2400000u, 2483500u}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"US433", {{433050u, 434790u}}, 1, 1082000u, 0, false, 1000, 30, 10000, 12},
    {"CA915", {{902000u, 928000u}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"CA2400", {{2400000u, 2483500u}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"CA433", {{433050u, 434790u}}, 1, 1082000u, 0, false, 1000, 30, 10000, 12},
};

// Hard deny list: wins over every region.
inline constexpr uint8_t deny_count = 10;

inline constexpr Band deny_list[deny_count] = {
    {406000u, 406100u},    // COSPAS-SARSAT distress
    {108000u, 137000u},    // aeronautical VHF
    {137000u, 138000u},    // satellite downlink (weather/NOAA)
    {144000u, 146000u},    // amateur 2 m (primary)
    {400150u, 403000u},    // meteorological aids (sondes)
    {435000u, 438000u},    // amateur satellite segment
    {1525000u, 1660500u},  // satellite downlinks L/S (GNSS inflow, NOAA L, Iridium, GPS L1 1559-1610)
    {2200000u, 2290000u},  // satellite downlink S-band TT&C
    {1559000u, 1610000u},  // GNSS L1 (also covered by 1525-1660.5, kept explicit)
    {1164000u, 1300000u},  // GNSS L2/L5/E5/E6 (RNSS 1164-1300 MHz)
};

}  // namespace ui::external_app::satellite_tx::guard

#endif  // SATELLITE_TX_REGIONS_HPP
