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

struct BandSpec {
    uint8_t number;
    bool is_tdd;
    uint32_t dl_low_100k;
    uint32_t ul_low_100k;
    uint32_t earfcn_min;
    uint32_t earfcn_max;
};

static constexpr size_t kBandCount = 14u;

static constexpr BandSpec kBands[kBandCount] = {
    {1u, false, 21100u, 19200u, 0u, 599u},
    {3u, false, 18050u, 17100u, 1200u, 1949u},
    {7u, false, 26200u, 25000u, 2750u, 3449u},
    {8u, false, 9250u, 8800u, 3450u, 3799u},
    {20u, false, 7910u, 8320u, 6150u, 6449u},
    {28u, false, 7580u, 7030u, 9210u, 9659u},
    {2u, false, 19300u, 18500u, 600u, 1199u},
    {4u, false, 21100u, 17100u, 1950u, 2399u},
    {5u, false, 8690u, 8240u, 2400u, 2649u},
    {12u, false, 7290u, 6990u, 5010u, 5179u},
    {13u, false, 7460u, 7770u, 5180u, 5279u},
    {38u, true, 25700u, 25700u, 37750u, 38249u},
    {40u, true, 23000u, 23000u, 38650u, 39649u},
    {41u, true, 24960u, 24960u, 39650u, 41589u},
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

static inline constexpr const BandSpec* find_band_by_enum(Band b) {
    const size_t idx = static_cast<size_t>(b);
    return (idx < kBandCount) ? &kBands[idx] : nullptr;
}

static inline constexpr const BandSpec* find_band_by_earfcn(uint32_t earfcn, Band& out_band) {
    for (size_t i = 0u; i < kBandCount; ++i) {
        if (earfcn >= kBands[i].earfcn_min && earfcn <= kBands[i].earfcn_max) {
            out_band = static_cast<Band>(i);
            return &kBands[i];
        }
    }
    return nullptr;
}

static inline constexpr bool is_valid_earfcn(Band b, uint32_t earfcn) {
    if (b == Band::ALL) {
        Band dummy = Band::B1;
        return find_band_by_earfcn(earfcn, dummy) != nullptr;
    }
    const auto* spec = find_band_by_enum(b);
    return spec != nullptr && earfcn >= spec->earfcn_min && earfcn <= spec->earfcn_max;
}

static inline constexpr uint64_t earfcn_to_dl_hz(uint32_t earfcn) {
    Band b = Band::B1;
    const auto* spec = find_band_by_earfcn(earfcn, b);
    if (!spec) {
        return 0ULL;
    }
    return static_cast<uint64_t>(spec->dl_low_100k + (earfcn - spec->earfcn_min)) * 100000ULL;
}

static inline constexpr uint64_t earfcn_to_ul_hz(uint32_t earfcn) {
    Band b = Band::B1;
    const auto* spec = find_band_by_earfcn(earfcn, b);
    if (!spec) {
        return 0ULL;
    }
    return static_cast<uint64_t>(spec->ul_low_100k + (earfcn - spec->earfcn_min)) * 100000ULL;
}

static inline constexpr bool dl_hz_to_earfcn(uint64_t freq_hz, Band& out_band, uint32_t& out_earfcn) {
    const uint32_t f100k = static_cast<uint32_t>((freq_hz + 50000ULL) / 100000ULL);
    for (size_t i = 0u; i < kBandCount; ++i) {
        const uint32_t span = kBands[i].earfcn_max - kBands[i].earfcn_min;
        if (f100k >= kBands[i].dl_low_100k && f100k <= kBands[i].dl_low_100k + span) {
            out_band = static_cast<Band>(i);
            out_earfcn = kBands[i].earfcn_min + (f100k - kBands[i].dl_low_100k);
            return true;
        }
    }
    return false;
}

static inline constexpr const char* band_name(Band b) {
    if (b == Band::B1) return "B1";
    if (b == Band::B3) return "B3";
    if (b == Band::B7) return "B7";
    if (b == Band::B8) return "B8";
    if (b == Band::B20) return "B20";
    if (b == Band::B28) return "B28";
    if (b == Band::B2) return "B2";
    if (b == Band::B4) return "B4";
    if (b == Band::B5) return "B5";
    if (b == Band::B12) return "B12";
    if (b == Band::B13) return "B13";
    if (b == Band::B38) return "B38";
    if (b == Band::B40) return "B40";
    if (b == Band::B41) return "B41";
    if (b == Band::ALL) return "ALL";
    return "?";
}

static inline constexpr const char* bw_short_str(uint8_t bw_idx) {
    if (bw_idx == 0u) return "1.4";
    if (bw_idx == 1u) return " 3M";
    if (bw_idx == 2u) return " 5M";
    if (bw_idx == 3u) return "10M";
    if (bw_idx == 4u) return "15M";
    if (bw_idx == 5u) return "20M";
    return "---";
}

static inline constexpr const char* bw_long_str(uint8_t bw_idx) {
    if (bw_idx == 0u) return "1.4MHz (6RB)";
    if (bw_idx == 1u) return "3MHz (15RB)";
    if (bw_idx == 2u) return "5MHz (25RB)";
    if (bw_idx == 3u) return "10MHz (50RB)";
    if (bw_idx == 4u) return "15MHz (75RB)";
    if (bw_idx == 5u) return "20MHz (100RB)";
    return "Unknown";
}

static inline constexpr uint8_t bw_mhz_x10(uint8_t bw_idx) {
    if (bw_idx == 0u) return 14u;
    if (bw_idx == 1u) return 30u;
    if (bw_idx == 2u) return 50u;
    if (bw_idx == 3u) return 100u;
    if (bw_idx == 4u) return 150u;
    if (bw_idx == 5u) return 200u;
    return 0u;
}

static inline constexpr const char* phich_ng_str(uint8_t ng) {
    if (ng == 0u) return "1/6";
    if (ng == 1u) return "1/2";
    if (ng == 2u) return "1";
    if (ng == 3u) return "2";
    return "?";
}

}  // namespace lte

#endif
