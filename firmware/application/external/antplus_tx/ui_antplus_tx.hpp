#ifndef __UI_ANTPLUS_TX_HPP__
#define __UI_ANTPLUS_TX_HPP__

#include <cstddef>
#include <cstdint>
#include <string>

#include "antplus_defs.hpp"
#include "app_settings.hpp"
#include "baseband_api.hpp"
#include "message.hpp"
#include "radio_state.hpp"
#include "ui_navigation.hpp"
#include "ui_widget.hpp"

namespace ui::external_app::antplus_tx {

class AntPlusTxView : public View {
   public:
    explicit AntPlusTxView(NavigationView& nav);
    ~AntPlusTxView();

    AntPlusTxView(const AntPlusTxView&) = delete;
    AntPlusTxView& operator=(const AntPlusTxView&) = delete;

    void focus() override;
    std::string title() const override { return "ANT+ TX"; }

   private:
    void populate_options();
    void apply_type_ranges(bool set_defaults);
    void send_tx_config(bool enable);
    void start_tx();
    void stop_tx();
    void on_tx_progress(const TXProgressMessage* msg);
    void refresh_status();
    void refresh_ui();

    NavigationView& nav_;

    TxRadioState radio_state_{
        antplus::kDefaultFreqHz,
        antplus::kBw,
        antplus::kFs};

    uint8_t type_idx_{0u};
    uint8_t mfr_idx_{0u};
    uint8_t freq_idx_{0u};
    int32_t dev_id_{12345};
    int32_t val1_{72};
    int32_t val2_{85};

    app_settings::SettingsManager settings_{
        "tx_antplus",
        app_settings::Mode::TX,
        {
            {"type"sv, &type_idx_},
            {"mfr"sv, &mfr_idx_},
            {"freq"sv, &freq_idx_},
            {"dev_id"sv, &dev_id_},
            {"val1"sv, &val1_},
            {"val2"sv, &val2_},
        }};

    uint32_t pkts_sent_{0u};
    bool transmitting_{false};
    bool syncing_{false};

    Text lbl_ch{{UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)}, "RF:"};
    OptionsField field_freq{
        {UI_POS_X(3), UI_POS_Y(0)},
        5,
        {}};
    Text lbl_gain{{UI_POS_X(9), UI_POS_Y(0), UI_POS_WIDTH(3), UI_POS_HEIGHT(1)}, "TX:"};
    NumberField field_tx_gain{
        {UI_POS_X(12), UI_POS_Y(0)},
        2,
        {0, 47},
        1,
        ' '};
    Text lbl_amp{{UI_POS_X(16), UI_POS_Y(0), UI_POS_WIDTH(4), UI_POS_HEIGHT(1)}, "AMP:"};
    OptionsField field_rf_amp{
        {UI_POS_X(20), UI_POS_Y(0)},
        3,
        {}};

    Text lbl_type{{UI_POS_X(0), UI_POS_Y(2), UI_POS_WIDTH(6), UI_POS_HEIGHT(1)}, "Type:"};
    OptionsField field_type{
        {UI_POS_X(6), UI_POS_Y(2)},
        16,
        {}};

    Text lbl_mfr{{UI_POS_X(0), UI_POS_Y(3) + 4, UI_POS_WIDTH(6), UI_POS_HEIGHT(1)}, "Mfr:"};
    OptionsField field_mfr{
        {UI_POS_X(6), UI_POS_Y(3) + 4},
        14,
        {}};

    Text lbl_id{{UI_POS_X(0), UI_POS_Y(5), UI_POS_WIDTH(8), UI_POS_HEIGHT(1)}, "Dev ID:"};
    NumberField field_dev_id{
        {UI_POS_X(9), UI_POS_Y(5)},
        5,
        {1, 65535},
        1,
        '0'};

    Text lbl_val1{{UI_POS_X(0), UI_POS_Y(7), UI_POS_WIDTH(11), UI_POS_HEIGHT(1)}, "HR (BPM):"};
    NumberField field_val1{
        {UI_POS_X(12), UI_POS_Y(7)},
        5,
        {30, 240},
        1,
        ' '};

    Text lbl_val2{{UI_POS_X(0), UI_POS_Y(8) + 4, UI_POS_WIDTH(11), UI_POS_HEIGHT(1)}, "Batt (%):"};
    NumberField field_val2{
        {UI_POS_X(12), UI_POS_Y(8) + 4},
        4,
        {10, 100},
        5,
        ' '};

    Text text_summary{{UI_POS_X(0), UI_POS_Y(10) + 8, UI_POS_MAXWIDTH, 16}, ""};
    Text text_status{{UI_POS_X(0), UI_POS_Y(12), UI_POS_MAXWIDTH, 16}, ""};

    Button button_tx{
        {UI_POS_X(4), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH_REMAINING(8), 32},
        "START"};

    MessageHandlerRegistration message_handler_tx_progress{
        Message::ID::TXProgress,
        [this](const Message* const p) {
            on_tx_progress(static_cast<const TXProgressMessage*>(p));
        }};
};

}  // namespace ui::external_app::antplus_tx

#endif
