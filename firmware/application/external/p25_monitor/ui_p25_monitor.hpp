// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ui.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_freq_field.hpp"
#include "radio_state.hpp"
#include "rtc_time.hpp"
namespace ui::external_app::p25_monitor {
class P25MonitorView : public View {
public:
    P25MonitorView(NavigationView& nav);
    ~P25MonitorView();
    void focus() override {freq.focus();}
    std::string title() const override {return "P25 Phase I RX";}
private:
    NavigationView& nav_;
    RxRadioState radio_{851000000,1750000,3072000};
    RxFrequencyField freq{{UI_POS_X(0),UI_POS_Y(0)},nav_};
    LNAGainField lna{{UI_POS_X(15),UI_POS_Y(0)}};
    VGAGainField vga{{UI_POS_X(19),UI_POS_Y(0)}};
    RSSI rssi{{UI_POS_X(23),0,UI_POS_WIDTH_REMAINING(23),4}};
    AudioVolumeField volume{{screen_width-16,UI_POS_Y(2)}};
    Text label{{UI_POS_X(0),UI_POS_Y(2),screen_width-24,16},"P25 clear voice"};
    Button follow{{UI_POS_X(0),UI_POS_Y(3),112,24},"Follow: OFF"};
    Button demod{{UI_POS_X(15),UI_POS_Y(3),112,24},"C4FM"};
    Text tg_label{{UI_POS_X(0),UI_POS_Y(7),UI_POS_X(9),16},"TG (0=all)"};
    NumberField tg1{{UI_POS_X(12),UI_POS_Y(7)},5,{0,65535},1,'0',false};
    NumberField tg2{{UI_POS_X(20),UI_POS_Y(7)},5,{0,65535},1,'0',false};
    Text mode{{UI_POS_X(0),UI_POS_Y(5),screen_width,16},"Searching P25"};
    Text nid{{UI_POS_X(0),UI_POS_Y(6),screen_width,16},"NAC --- / DUID --"};
    Text blocks{{UI_POS_X(0),UI_POS_Y(8),screen_width,16},"CRC total: 0"};
    Text diag{{UI_POS_X(0),UI_POS_Y(9),screen_width,16},"Waiting for IQ"};
    Text scan_diag{{UI_POS_X(0),UI_POS_Y(11),screen_width,16},""};
    Text last{{UI_POS_X(0),UI_POS_Y(10),screen_width,16},""};
    Text counts{{UI_POS_X(0),UI_POS_Y(12),screen_width,16},"P1: 0 / P2 sync: 0"};
    Text limit{{UI_POS_X(0),UI_POS_Y(14),screen_width,16},"Waiting for HDU/ESS"};
    Text scan_state{{UI_POS_X(0),UI_POS_Y(13),screen_width,16},"Manual tuning"};
    Button next{{UI_POS_X(0),UI_POS_Y(15),128,24},"Find ctrl"};
    Button clear{{screen_width-96,UI_POS_Y(15),96,24},"Clear"};
    unsigned index=0,p1=0,p2=0,valid=0,seconds=0,voice_frames=0,idle=0;
    bool locked=false,scanning=false,following=false,in_call=false,internal_tune=false,lsm=false;
    uint32_t scope=0;
    std::string tg_input;
    void edit_tg(NumberField& field);
    void update_filter();
    unsigned scan_p1=0, scan_crc=0, best_rms=0, best_dist=48, best_index=0, iq_msgs=0;
    int offset=0,preferred_offset=0;
    rf::Frequency preferred_freq=851000000;
    uint32_t call_hint=0;
    unsigned calls=0,tdma_grants=0,total_audio=0;
    void scan_step();
    void update_counts();
    rf::Frequency control_frequency=0;
    void tune(rf::Frequency f,bool preserve);
    void return_control();
    SignalToken tick_token{};
    void tick();
    void scan_toggle();
    void reset(bool preserve=false,bool keep_scan=false);
    void receive(uint32_t v);
    void grant(const SubGhzDDataMessage& g);
    MessageHandlerRegistration grant_msg{Message::ID::SubGhzDData,[this](Message* m){grant(*static_cast<SubGhzDDataMessage*>(m));}};
    MessageHandlerRegistration msg{Message::ID::AFSKData,[this](Message* m){receive(static_cast<AFSKDataMessage*>(m)->value);}};
};
}
