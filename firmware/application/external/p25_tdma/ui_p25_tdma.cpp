// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_p25_tdma.hpp"
#include "baseband_api.hpp"
#include "string_format.hpp"
#include "portapack.hpp"
#include "audio.hpp"
#include "ui_textentry.hpp"
using namespace portapack;
namespace ui::external_app::p25_tdma {
P25TdmaView::P25TdmaView(NavigationView& nav):nav_(nav){
    baseband::run_image({'P','P','2','T'});
    add_children({&freq,&lna,&vga,&rssi,&volume,&label,&follow,&demod,&tg_label,&tg1,&tg2,&mode,&nid,&blocks,&diag,&last,&scan_diag,&counts,&scan_state,&limit,&next,&clear});
    freq.set_step(12500);
    freq.set_value(851000000);
    freq.updated=[this](rf::Frequency f){if(!internal_tune){in_call=false;call_hint=0;locked=false;scanning=false;preferred_freq=f;preferred_offset=offset=0;receiver_model.set_hidden_offset(0);reset();next.set_text("Find ctrl");scan_state.set("Manual tuning");}};
    follow.on_select=[this](Button&){following=!following;follow.set_text(following?"Follow: ON":"Follow: OFF");if(!following&&in_call)return_control();};
    demod.on_select=[this](Button&){lsm=!lsm;demod.set_text(lsm?"LSM / CQPSK":"C4FM");if(in_call)return_control();else reset(true);};
    for(auto* field:{&tg1,&tg2}){
        field->on_select=[this](NumberField& f){edit_tg(f);};
        field->on_change=[this](int32_t){update_filter();};
    }
    next.on_select=[this](Button&){scan_toggle();};
    clear.on_select=[this](Button&){scan_p1=scan_crc=calls=tdma_grants=total_audio=0;if(in_call)return_control();else reset();};
    receiver_model.enable();receiver_model.set_hidden_offset(offset);
    scan_state.set("Set control frequency");
    audio::set_rate(audio::Rate::Hz_24000);audio::output::start();
    reset();
    tick_token=rtc_time::signal_tick_second += [this](){tick();};
}
void P25TdmaView::reset(bool preserve,bool keep_scan){
    p1=p2=valid=voice_frames=idle=0;seconds=0;
    iq_msgs=0;diag.set("Waiting for IQ");
    if(!keep_scan){best_rms=best_index=0;best_dist=48;scan_diag.set("");}
    limit.set("Waiting for MAC/ESS");
    mode.set("Searching P25");nid.set("NAC --- / DUID --");
    blocks.set("CRC total: "+to_string_dec_uint(scan_crc));last.set("");update_counts();
    baseband::set_afsk(scope,in_call?call_hint:0,lsm?1:0,preserve); // reused IPC command resets this DSP.
}
void P25TdmaView::receive(uint32_t v){
    unsigned type=v>>28;
    if(type==1){
        ++p1;++scan_p1;
        unsigned duid=v&15;if(in_call)idle=0;
        mode.set("P1 NID valid");
        nid.set("NAC "+to_string_hex((v>>4)&0xfff,3)+" DUID "+to_string_hex(v&15,1)+" e"+to_string_dec_uint((v>>16)&15));
    }else if(type==2){
        ++valid;++scan_crc;idle=0;if(!in_call&&valid==2){locked=true;preferred_freq=receiver_model.target_frequency();preferred_offset=offset;}mode.set("Control CRC valid");
        if(scanning&&valid>=2){scanning=false;next.set_text("Find ctrl");scan_state.set("Control OK "+(offset<0?std::string("-"):std::string("+"))+to_string_dec_uint(offset<0?-offset:offset)+" Hz");}
        blocks.set("CRC total: "+to_string_dec_uint(scan_crc));
        last.set("OP "+to_string_hex(v&63,2)+" MFID "+to_string_hex((v>>8)&255,2));
    }else if(type==4){
        auto state=(v>>16)&3;
        limit.set(state==1?((v&65535)?"Clear voice / TG "+to_string_dec_uint(v&65535):"Clear - TG unknown"):state==2?"Protected - muted":"Voice: unverified / muted");
    }else if(type==5){
        voice_frames+=v&65535;total_audio+=v&65535;blocks.set("Audio frames: "+to_string_dec_uint(voice_frames));
    }else if(type==7){
        if(!in_call){++tdma_grants;scan_state.set("TDMA grant - unsupported");}
    }else if(type==8){
        unsigned rms=v&65535,d=(v>>22)&63,n=(v>>16)&63;++iq_msgs;
        diag.set("IQ "+to_string_dec_uint(rms)+" Sync "+to_string_dec_uint(d)+"/48");
        if(scanning){if(d<best_dist||(d==best_dist&&rms>best_rms)){best_dist=d;best_index=index;best_rms=rms;}
            scan_diag.set("Best sync "+to_string_dec_uint(best_dist)+" / IQ "+to_string_dec_uint(best_rms));}
        if(n&&p1==0)last.set("Sync seen, NID rejected");
    }else if(type==10){
        last.set("MAC CRC valid / OP "+to_string_dec_uint(v&7));
    }else if(type==3){
        ++p2;idle=0;mode.set("TDMA burst valid");
    }
    if(type!=8){update_counts();if(!scanning)scan_diag.set("C:"+to_string_dec_uint(calls)+" A:"+to_string_dec_uint(total_audio)+" T:"+to_string_dec_uint(tdma_grants));}
}
// Reuse an inactive app-specific IPC message, keeping frequency, NAC
// and TGID atomic so a dropped queue entry cannot associate the wrong group.
void P25TdmaView::grant(const SubGhzDDataMessage& g){
    if(g.sensorType!=25||!g.bits)return;
    ++tdma_grants;if(!following||in_call||scanning||valid<2)return;
    auto f=rf::Frequency(uint32_t(g.data))*5;
    if(f==receiver_model.target_frequency())return;
    control_frequency=receiver_model.target_frequency();scanning=false;in_call=true;
    call_hint=(uint32_t(g.data>>32)<<16)|g.bits;++calls;tune(f,true);
    scan_state.set("Slot "+to_string_dec_uint((g.data>>44)&1)+" TG "+to_string_dec_uint(g.bits));
}
void P25TdmaView::update_counts(){counts.set("P1: "+to_string_dec_uint(scan_p1)+" / P2: "+to_string_dec_uint(p2));}
void P25TdmaView::tune(rf::Frequency f,bool preserve){internal_tune=true;freq.set_value(f);receiver_model.set_hidden_offset(offset);internal_tune=false;reset(preserve,scanning);}
void P25TdmaView::return_control(){in_call=false;call_hint=0;tune(control_frequency,true);scan_state.set("Control channel - held");}
// Probe only the user-selected control channel; no regional channel list.
static constexpr int offsets[]={0,-1500,1500,-3000,3000,-6000,6000,-15000,15000,-30000,30000};
static constexpr unsigned noff=sizeof(offsets)/sizeof(offsets[0]),scan_total=2+2*noff;
void P25TdmaView::scan_step(){
    unsigned i=index<2?0:index-2;
    lsm=(index%2)!=0;
    offset=index<2?preferred_offset:offsets[i/2];
    demod.set_text(lsm?"LSM / CQPSK":"C4FM");
    tune(preferred_freq,false);
    std::string off=(offset<0?std::string("-"):std::string("+"))+to_string_dec_uint(offset<0?-offset:offset);
    scan_state.set("Probe "+to_string_dec_uint(index+1)+"/"+to_string_dec_uint(scan_total)+" "+off);
}
void P25TdmaView::update_filter(){
    scope=uint32_t(tg1.value())|(uint32_t(tg2.value())<<16);
    if(in_call)return_control();else reset(true);
}
void P25TdmaView::edit_tg(NumberField& field){
    tg_input=to_string_dec_uint(field.value());
    auto* dest=&field;
    text_prompt(nav_,tg_input,5,ENTER_KEYBOARD_MODE_DIGITS,[this,dest](std::string& str){
        unsigned v=0;
        if(str.empty())return;
        for(char c:str){if(c<'0'||c>'9')return;v=v*10+unsigned(c-'0');}
        if(v<=65535)dest->set_value(v);
    });
}
void P25TdmaView::scan_toggle(){
    if(in_call)return_control();
    scanning=!scanning;
    if(scanning){
        locked=false;
        index=best_rms=best_index=0;best_dist=48;
        scan_diag.set("");
        next.set_text("Stop scan");scan_step();
    }else{next.set_text("Find ctrl");scan_state.set("Manual tuning");}
}
void P25TdmaView::tick(){
    if(in_call){if(++idle>=4)return_control();return;}
    if(!scanning){if(locked&&++idle>=7){scan_toggle();}return;}
    if(++seconds<3)return;
    if(index==scan_total-1){
        index=best_index;
        // Retain the most promising hypothesis and complete scan totals.
        auto total=scan_p1, br=best_rms,bd=best_dist;
        scan_step();scanning=false;next.set_text("Find ctrl");
        scan_state.set("No CRC - best held");
        scan_diag.set("Best sync "+to_string_dec_uint(bd)+" / IQ "+to_string_dec_uint(br));
        counts.set("Scan P1: "+to_string_dec_uint(total)+" / CRC: 0");
        return;
    }
    ++index;scan_step();
}
P25TdmaView::~P25TdmaView(){rtc_time::signal_tick_second-=tick_token;audio::output::stop();receiver_model.disable();baseband::shutdown();}
}
