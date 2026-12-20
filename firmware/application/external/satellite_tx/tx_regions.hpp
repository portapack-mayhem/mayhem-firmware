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

struct Band {
    uint64_t lo_hz;
    uint64_t hi_hz;
};

struct Region {
    char name[9];
    Band bands[3];
    uint8_t band_count;
    uint32_t max_bw_hz;      // 0 = no class limit
    uint8_t duty_pct;        // 0 = no duty-cycle limit
    bool cable;              // lab row: cable loopback, no antenna
    uint16_t max_tx_ms;      // one transmission; 0 = app cap (60 s)
    uint8_t gap_factor;      // silence >= gap_factor x airtime; 0 = none
    uint16_t min_gap_ms;     // silence >= min_gap_ms; 0 = none
    uint8_t tx_gain_cap_db;  // TX VGA gain cap
};

inline constexpr uint8_t region_count = 10;

inline constexpr Region regions[region_count] = {
    {"CABLE", {{433050000ull, 434790000ull}, {868000000ull, 868600000ull}, {902000000ull, 928000000ull}}, 3, 0u, 0, true, 0, 0, 0, 37},
    {"CUSTOM", {{1000000ull, 6000000000ull}}, 1, 0u, 0, true, 0, 0, 0, 47},
    {"EU433-LP", {{433050000ull, 434790000ull}}, 1, 0u, 0, false, 0, 0, 0, 37},
    {"EU868", {{868000000ull, 868600000ull}}, 1, 0u, 1, false, 0, 0, 0, 37},
    {"US915", {{902000000ull, 928000000ull}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"US2400", {{2400000000ull, 2483500000ull}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"US433", {{433050000ull, 434790000ull}}, 1, 1082000u, 0, false, 1000, 30, 10000, 12},
    {"CA915", {{902000000ull, 928000000ull}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"CA2400", {{2400000000ull, 2483500000ull}}, 1, 0u, 0, false, 0, 0, 0, 33},
    {"CA433", {{433050000ull, 434790000ull}}, 1, 1082000u, 0, false, 1000, 30, 10000, 12},
};

// Hard deny list: wins over every region.
inline constexpr uint8_t deny_count = 10;

inline constexpr Band deny_list[deny_count] = {
    {406000000ull, 406100000ull},    // COSPAS-SARSAT distress
    {108000000ull, 137000000ull},    // aeronautical VHF
    {137000000ull, 138000000ull},    // satellite downlink (weather/NOAA)
    {144000000ull, 146000000ull},    // amateur 2 m (primary)
    {400150000ull, 403000000ull},    // meteorological aids (sondes)
    {435000000ull, 438000000ull},    // amateur satellite segment
    {1525000000ull, 1660500000ull},  // satellite downlinks L/S (GNSS inflow, NOAA L, Iridium, GPS L1 1559-1610)
    {2200000000ull, 2290000000ull},  // satellite downlink S-band TT&C
    {1559000000ull, 1610000000ull},  // GNSS L1 (also covered by 1525-1660.5, kept explicit)
    {1164000000ull, 1300000000ull},  // GNSS L2/L5/E5/E6 (RNSS 1164-1300 MHz)
};

}  // namespace ui::external_app::satellite_tx::guard

#endif  // SATELLITE_TX_REGIONS_HPP
