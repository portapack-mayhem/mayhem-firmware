#ifndef __EHS_DECODER_HPP__
#define __EHS_DECODER_HPP__

#include <cstdint>

#include "adsb_frame.hpp"

namespace ui::external_app::ehs_rx {

constexpr uint8_t kBdsFlag20 = 0x01u;
constexpr uint8_t kBdsFlag40 = 0x02u;
constexpr uint8_t kBdsFlag44 = 0x04u;
constexpr uint8_t kBdsFlag50 = 0x08u;
constexpr uint8_t kBdsFlag60 = 0x10u;
constexpr uint8_t kBdsFlagTc29 = 0x20u;
constexpr uint8_t kBdsFlagTc19 = 0x40u;
constexpr uint8_t kBdsFlagAcas = 0x80u;

constexpr uint8_t kApModeAp = 0x01u;
constexpr uint8_t kApModeVnav = 0x02u;
constexpr uint8_t kApModeAltHold = 0x04u;
constexpr uint8_t kApModeApp = 0x08u;
constexpr uint8_t kApModeLnav = 0x10u;
constexpr uint8_t kApModeTcas = 0x20u;

constexpr uint8_t kWxSrcNone = 0u;
constexpr uint8_t kWxSrcEhs = 1u;
constexpr uint8_t kWxSrcBds44 = 2u;

struct EhsAircraft {
    using Key = uint32_t;
    static constexpr Key invalid_key = 0xFFFFFFFFu;

    uint32_t icao{0u};
    char callsign[9]{};
    uint16_t squawk{0u};
    uint16_t hits{0u};
    uint16_t ehs_hits{0u};
    uint16_t age_sec{0u};
    uint32_t amp{0u};

    int32_t alt_ft{0};
    bool alt_valid{false};

    int32_t mcp_alt_ft{0};
    int32_t fms_alt_ft{0};
    uint16_t qnh_x10{0u};
    uint16_t sel_hdg_deg{0u};
    uint8_t ap_modes{0u};
    uint8_t target_src{0u};
    bool mcp_valid{false};
    bool fms_valid{false};
    bool qnh_valid{false};
    bool sel_hdg_valid{false};
    bool ap_modes_valid{false};

    int16_t roll_x10{0};
    uint16_t trk_x10{0u};
    uint16_t gs_kt{0u};
    int16_t trk_rate_x10{0};
    uint16_t tas_kt{0u};
    bool roll_valid{false};
    bool trk_valid{false};
    bool gs_valid{false};
    bool trk_rate_valid{false};
    bool tas_valid{false};
    uint16_t bds50_age{999u};

    uint16_t hdg_x10{0u};
    uint16_t ias_kt{0u};
    uint16_t mach_x1000{0u};
    int16_t baro_vr_fpm{0};
    int16_t inert_vr_fpm{0};
    bool hdg_valid{false};
    bool ias_valid{false};
    bool mach_valid{false};
    bool baro_vr_valid{false};
    bool inert_vr_valid{false};
    uint16_t bds60_age{999u};

    uint16_t adsb_gs_kt{0u};
    uint16_t adsb_trk_x10{0u};
    int16_t adsb_vr_fpm{0};
    bool adsb_vel_valid{false};

    int16_t oat_x10{0};
    int16_t isa_dev_x10{0};
    uint16_t wind_dir_deg{0u};
    uint16_t wind_spd_kt{0u};
    uint16_t static_p_hpa{0u};
    uint8_t turb_lvl{0u};
    uint8_t hum_pct{0u};
    bool oat_valid{false};
    bool wind_valid{false};
    bool static_p_valid{false};
    bool turb_valid{false};
    bool hum_valid{false};
    uint8_t oat_src{kWxSrcNone};
    uint8_t wind_src{kWxSrcNone};

    uint8_t acas_sl{0u};
    uint8_t acas_ri{0u};
    bool acas_sl_valid{false};
    uint16_t acas_ara{0u};
    uint8_t acas_rac{0u};
    uint8_t acas_tti{0u};
    uint32_t acas_threat_icao{0u};
    uint8_t acas_threat_rng_x10{0u};
    uint16_t acas_threat_brg{0u};
    bool acas_rat{false};
    bool acas_mte{false};
    bool acas_ra_seen{false};

    uint8_t bds_mask{0u};

    EhsAircraft() = default;
    explicit EhsAircraft(uint32_t addr)
        : icao{addr} {}

    Key key() const {
        return icao;
    }

    bool acas_ra_active() const {
        return acas_ra_seen && !acas_rat && (acas_ara != 0u || acas_rac != 0u || acas_mte);
    }
};

struct WxLayerSummary {
    int32_t oat_sum_x10{0};
    int32_t isa_sum_x10{0};
    int32_t wn_sum{0};
    int32_t we_sum{0};
    uint16_t oat_cnt{0u};
    uint16_t wind_cnt{0u};
    int16_t mean_oat_x10{0};
    int16_t mean_isa_x10{0};
    uint16_t mean_wind_dir{0u};
    uint16_t mean_wind_spd{0u};
};

int32_t sin_deg_q14(int32_t deg_x10);
int32_t cos_deg_q14(int32_t deg_x10);
uint16_t atan2_deg(int32_t y, int32_t x);
uint32_t isqrt32(uint32_t v);

int16_t isa_temp_x10(int32_t alt_ft);

bool decode_adsb_frame(const uint8_t* raw, EhsAircraft& ac, int8_t mag_var_deg);
bool decode_commb_frame(const uint8_t* raw, uint8_t df, EhsAircraft& ac, int8_t mag_var_deg);
bool decode_acas_frame(const uint8_t* raw, uint8_t df, EhsAircraft& ac);
void recompute_derived_weather(EhsAircraft& ac, int8_t mag_var_deg);

}  // namespace ui::external_app::ehs_rx

#endif
