#ifndef __GSM_DEFS_HPP__
#define __GSM_DEFS_HPP__

#include <cstddef>
#include <cstdint>

namespace gsm {

static constexpr uint32_t kSymbolRateNum = 1625000u;
static constexpr uint32_t kSymbolRateDen = 6u;
static constexpr uint32_t kSamplesPerSymbol = 2u;
static constexpr uint32_t kChannelFs = 541667u;
static constexpr uint32_t kBasebandFs = 2166667u;
static constexpr uint32_t kBasebandBw = 1750000u;
static constexpr uint32_t kFrameSamples = 2500u;
static constexpr size_t kMaxNeighbors = 16u;

enum class Band : uint8_t {
    EGSM900 = 0,
    DCS1800 = 1,
    GSM850 = 2,
    PCS1900 = 3,
    ALL = 4,
};

enum class SyncState : uint8_t {
    Searching = 0,
    FcchLock = 1,
    SchLock = 2,
    BcchLock = 3,
};

struct CellInfo {
    uint16_t mcc{0};
    uint16_t mnc{0};
    uint16_t lac{0};
    uint16_t cid{0};
    uint32_t frame_number{0};
    int16_t cfo_hz{0};
    int8_t rssi_dbm{-120};
    int8_t snr_db{0};
    uint8_t bsic{0};
    uint8_t rxlev_access_min{0};
    uint8_t ms_txpwr_max_cch{0};
    uint8_t ccch_conf{0};
    uint8_t bs_ag_blks_res{0};
    uint8_t bs_pa_mfrms{0};
    uint8_t t3212{0};
    uint8_t si_mask{0};
    uint8_t flags{0};

    static constexpr uint8_t kFlagValidSch = 1u << 0;
    static constexpr uint8_t kFlagValidSi3 = 1u << 1;
    static constexpr uint8_t kFlagValidSi4 = 1u << 2;
    static constexpr uint8_t kFlagMnc3Digit = 1u << 3;
    static constexpr uint8_t kFlagGprs = 1u << 4;
    static constexpr uint8_t kFlagCbch = 1u << 5;
    static constexpr uint8_t kFlagAtt = 1u << 6;
    static constexpr uint8_t kFlagPwrc = 1u << 7;
};

struct NeighborList {
    uint8_t si_type{0};
    uint8_t count{0};
    uint16_t arfcns[kMaxNeighbors]{};
};

static inline constexpr bool is_valid_arfcn(Band band, uint16_t arfcn) {
    switch (band) {
        case Band::EGSM900:
            return (arfcn <= 124u) || (arfcn >= 975u && arfcn <= 1023u);
        case Band::GSM850:
            return (arfcn >= 128u && arfcn <= 251u);
        case Band::DCS1800:
            return (arfcn >= 512u && arfcn <= 885u);
        case Band::PCS1900:
            return (arfcn >= 512u && arfcn <= 810u);
        case Band::ALL:
            return is_valid_arfcn(Band::EGSM900, arfcn) ||
                   is_valid_arfcn(Band::GSM850, arfcn) ||
                   is_valid_arfcn(Band::DCS1800, arfcn);
        default:
            return false;
    }
}

static inline constexpr uint64_t arfcn_to_dl_hz(Band band, uint16_t arfcn) {
    switch (band) {
        case Band::EGSM900:
            if (arfcn <= 124u) {
                return 935000000ULL + static_cast<uint64_t>(arfcn) * 200000ULL;
            }
            if (arfcn >= 975u && arfcn <= 1023u) {
                return 935000000ULL - static_cast<uint64_t>(1024u - arfcn) * 200000ULL;
            }
            return 0ULL;
        case Band::GSM850:
            if (arfcn >= 128u && arfcn <= 251u) {
                return 869200000ULL + static_cast<uint64_t>(arfcn - 128u) * 200000ULL;
            }
            return 0ULL;
        case Band::DCS1800:
            if (arfcn >= 512u && arfcn <= 885u) {
                return 1805200000ULL + static_cast<uint64_t>(arfcn - 512u) * 200000ULL;
            }
            return 0ULL;
        case Band::PCS1900:
            if (arfcn >= 512u && arfcn <= 810u) {
                return 1930200000ULL + static_cast<uint64_t>(arfcn - 512u) * 200000ULL;
            }
            return 0ULL;
        default:
            return 0ULL;
    }
}

static inline constexpr uint64_t arfcn_to_ul_hz(Band band, uint16_t arfcn) {
    const uint64_t dl = arfcn_to_dl_hz(band, arfcn);
    if (dl == 0ULL) {
        return 0ULL;
    }
    switch (band) {
        case Band::EGSM900:
        case Band::GSM850:
            return dl - 45000000ULL;
        case Band::DCS1800:
            return dl - 95000000ULL;
        case Band::PCS1900:
            return dl - 80000000ULL;
        default:
            return 0ULL;
    }
}

static inline constexpr bool dl_hz_to_arfcn(uint64_t freq_hz, Band& out_band, uint16_t& out_arfcn) {
    const uint64_t rounded = ((freq_hz + 100000ULL) / 200000ULL) * 200000ULL;
    if (rounded >= 869200000ULL && rounded <= 893800000ULL) {
        out_band = Band::GSM850;
        out_arfcn = static_cast<uint16_t>(128ULL + (rounded - 869200000ULL) / 200000ULL);
        return true;
    }
    if (rounded >= 925200000ULL && rounded <= 934800000ULL) {
        out_band = Band::EGSM900;
        out_arfcn = static_cast<uint16_t>(1024ULL - (935000000ULL - rounded) / 200000ULL);
        return true;
    }
    if (rounded >= 935000000ULL && rounded <= 959800000ULL) {
        out_band = Band::EGSM900;
        out_arfcn = static_cast<uint16_t>((rounded - 935000000ULL) / 200000ULL);
        return true;
    }
    if (rounded >= 1805200000ULL && rounded <= 1879800000ULL) {
        out_band = Band::DCS1800;
        out_arfcn = static_cast<uint16_t>(512ULL + (rounded - 1805200000ULL) / 200000ULL);
        return true;
    }
    if (rounded >= 1930200000ULL && rounded <= 1989800000ULL) {
        out_band = Band::PCS1900;
        out_arfcn = static_cast<uint16_t>(512ULL + (rounded - 1930200000ULL) / 200000ULL);
        return true;
    }
    return false;
}

static inline constexpr const char* band_name(Band band) {
    if (band == Band::EGSM900) return "EGSM900";
    if (band == Band::DCS1800) return "DCS1800";
    if (band == Band::GSM850) return "GSM850";
    if (band == Band::PCS1900) return "PCS1900";
    if (band == Band::ALL) return "ALL";
    return "UNK";
}

static inline constexpr const char* band_short_name(Band band) {
    if (band == Band::EGSM900) return "900";
    if (band == Band::DCS1800) return "1800";
    if (band == Band::GSM850) return "850";
    if (band == Band::PCS1900) return "1900";
    if (band == Band::ALL) return "ALL";
    return "?";
}

static inline constexpr int8_t rxlev_to_dbm(uint8_t rxlev) {
    return static_cast<int8_t>(-110 + static_cast<int8_t>(rxlev & 0x3Fu));
}

static inline constexpr int8_t txpwr_to_dbm(Band band, uint8_t pwr_ctrl) {
    const uint8_t lvl = pwr_ctrl & 0x1Fu;
    if (band == Band::DCS1800 || band == Band::PCS1900) {
        if (lvl <= 15u) {
            return static_cast<int8_t>(30 - static_cast<int8_t>(lvl * 2u));
        }
        if (lvl >= 29u) {
            return static_cast<int8_t>(36 - static_cast<int8_t>((lvl - 29u) * 2u));
        }
        return 0;
    }
    if (lvl <= 19u) {
        const int8_t v = static_cast<int8_t>(43 - static_cast<int8_t>(lvl * 2u));
        return (v > 39) ? 39 : v;
    }
    return 5;
}

}  // namespace gsm

#endif
