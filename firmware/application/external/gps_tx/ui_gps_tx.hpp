#ifndef __UI_GPS_TX_HPP__
#define __UI_GPS_TX_HPP__

#include <cstddef>
#include <cstdint>
#include <string>

#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "ui_geomap.hpp"
#include "ui_navigation.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::gps_tx {

class GpsTxView : public View {
   public:
    explicit GpsTxView(NavigationView& nav);
    ~GpsTxView();

    GpsTxView(const GpsTxView&) = delete;
    GpsTxView& operator=(const GpsTxView&) = delete;

    void focus() override;
    std::string title() const override { return "GPS L1 TX"; }

   private:
    static constexpr uint32_t kGpsFreqHz = 1575420000u;
    static constexpr uint32_t kGpsFs = 2046000u;
    static constexpr uint32_t kGpsBw = 2500000u;
    static constexpr size_t kMaxSvs = 5u;

    struct SvUiInfo {
        uint8_t prn{1u};
        uint8_t el_deg{45u};
        uint16_t az_deg{0u};
        int16_t doppler_hz{0};
    };

    void populate_options();
    void send_baseband_msg(const Message& msg);
    void build_and_upload_constellation(int64_t& ux_mm, int64_t& uy_mm, int64_t& uz_mm);
    void start_tx();
    void stop_tx();
    void on_gps_status(const GpsTxStatusMessage* msg);
    void refresh_sv_rows();
    void refresh_status();

    NavigationView& nav_;

    TxRadioState radio_state_{
        kGpsFreqHz,
        kGpsBw,
        kGpsFs};

    int32_t lat_e4_{474979};
    int32_t lon_e4_{190402};
    int32_t alt_m_{100};
    uint8_t sv_idx_{1u};

    app_settings::SettingsManager settings_{
        "tx_gpstx",
        app_settings::Mode::TX,
        {
            {"lat_e4"sv, &lat_e4_},
            {"lon_e4"sv, &lon_e4_},
            {"alt_m"sv, &alt_m_},
            {"sv_idx"sv, &sv_idx_},
        }};

    SvUiInfo sv_info_[kMaxSvs]{};
    uint32_t tow_s_{0u};
    uint8_t sf_num_{1u};
    bool transmitting_{false};
    bool syncing_{false};

    Text lbl_gain{{UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)}, "TX:"};
    NumberField field_tx_gain{
        {UI_POS_X(3), UI_POS_Y(0)},
        2,
        {0, 47},
        1,
        ' '};
    Text lbl_amp{{UI_POS_X(6), UI_POS_Y(0), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)}, "AMP:"};
    OptionsField field_rf_amp{
        {UI_POS_X(10), UI_POS_Y(0)},
        3,
        {}};
    Text lbl_sv{{UI_POS_X(14), UI_POS_Y(0), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)}, "SV:"};
    OptionsField field_sv_cnt{
        {UI_POS_X(17), UI_POS_Y(0)},
        1,
        {}};
    Button button_map{
        {UI_POS_X(20), UI_POS_Y(0), UI_POS_WIDTH_REMAINING(20), 18},
        "Map"};

    GeoPos geopos{
        {UI_POS_X(0), UI_POS_Y(1) + 4},
        GeoPos::alt_unit::METERS,
        GeoPos::spd_unit::HIDDEN};

    Text text_hdr{{UI_POS_X(0), UI_POS_Y(5), UI_POS_MAXWIDTH, 16}, "PRN   EL   AZ   DOPPLER"};
    Text text_sv0{{UI_POS_X(0), UI_POS_Y(6), UI_POS_MAXWIDTH, 16}, ""};
    Text text_sv1{{UI_POS_X(0), UI_POS_Y(7), UI_POS_MAXWIDTH, 16}, ""};
    Text text_sv2{{UI_POS_X(0), UI_POS_Y(8), UI_POS_MAXWIDTH, 16}, ""};
    Text text_sv3{{UI_POS_X(0), UI_POS_Y(9), UI_POS_MAXWIDTH, 16}, ""};
    Text text_sv4{{UI_POS_X(0), UI_POS_Y(10), UI_POS_MAXWIDTH, 16}, ""};

    Text text_status{{UI_POS_X(0), UI_POS_Y_BOTTOM(6) + 4, UI_POS_MAXWIDTH, 16}, ""};

    Button button_tx{
        {UI_POS_X(4), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH_REMAINING(8), 32},
        "START"};

    MessageHandlerRegistration message_handler_status{
        Message::ID::GpsTxStatus,
        [this](const Message* const p) {
            on_gps_status(static_cast<const GpsTxStatusMessage*>(p));
        }};
};

}  // namespace ui::external_app::gps_tx

#endif
