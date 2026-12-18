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

}  // namespace gsm

#endif
