// SPDX-License-Identifier: GPL-3.0-or-later
#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"
#include "dsp_decimate.hpp"
#include "dsp_fir_taps.hpp"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"
#include "p25_tdma_core.hpp"
#include "p25_tdma_plan.hpp"
#include "p25_lsm.hpp"
#include "dab_audio_out.hpp"
extern "C" {
#include "p25_codec/mbelib.h"
}
namespace {
constexpr unsigned jobs_n=4,pcm_n=4096;
struct Job {p25mon::P2Burst b;uint32_t epoch;uint32_t hint;uint64_t seed;};
Job jobs[jobs_n];
volatile uint32_t head=0,tail=0,epoch=1,pcm_epoch=0,pcm_head=0,pcm_tail=0;
volatile uint32_t hint=0;
int16_t pcm[pcm_n];
volatile bool stopping=false;
BinarySemaphore sem;
WORKING_AREA(worker_wa,6144);
inline void barrier(){__asm__ volatile("" ::: "memory");}
inline void send(unsigned kind,unsigned v){shared_memory.application_queue.push(AFSKDataMessage{true,(kind<<28)|v});}
void queue(const p25mon::P2Burst& b,uint64_t seed){
    unsigned h=head;if(h-tail>=jobs_n)return;
    auto& j=jobs[h&(jobs_n-1)];j.b=b;j.epoch=epoch;j.hint=hint;j.seed=seed;
    barrier();head=h+1;chBSemSignal(&sem);
}
void refill(audio::sample_t* dest,size_t count){
    static unsigned phase=0;
    static int32_t a=0,b=0;
    static uint32_t seen=0;
    if(seen!=epoch){seen=epoch;phase=0;a=b=0;pcm_tail=pcm_head;}
    for(size_t i=0;i<count;i++){
        if(!phase){a=b;auto t=pcm_tail;if(pcm_epoch==epoch&&t!=pcm_head){b=pcm[t&(pcm_n-1)];barrier();pcm_tail=t+1;}else b=0;}
        int16_t y=(a*(3-int(phase))+b*int(phase))/3;dest[i].left=y;dest[i].right=y;if(++phase==3)phase=0;
    }
}
msg_t worker(void*){
    static mbe_parms cur,prev,enh;
    static uint8_t mask[2160];
    p25mon::P2Gate gate;uint32_t old=0;int last=-1;bool wrong_group=false;
    while(!stopping){
        chBSemWait(&sem);
        while(tail!=head&&!stopping){
            auto t=tail;barrier();Job j=jobs[t&(jobs_n-1)];barrier();tail=t+1;
            if(j.epoch!=epoch||!j.hint||!j.seed)continue;
            if(old!=j.epoch){
                gate.reset();last=-1;wrong_group=false;mbe_initMbeParms(&cur,&prev,&enh);
                p25mon::p2_mask_make(j.seed,mask);old=j.epoch;
            }
            unsigned idx=j.b.index;
            if(last>=0&&idx!=unsigned((last+1)%12)){gate.reset();mbe_initMbeParms(&cur,&prev,&enh);}
            last=idx;
            if(p25mon::p2_slot(idx)!=((j.hint>>28)&1))continue;
            auto grant=uint16_t(j.hint);
            const uint8_t* raw=j.b.d+10;
            int type=p25mon::p2_duid(raw);
            uint8_t d[170];
            for(unsigned i=0;i<170;i++)d[i]=raw[i]^mask[idx*180+i];
            if(type==3||type==9||type==12||type==15){
                uint8_t mac[21]{};
                if(p25mon::p2_acch(type>=12?raw:d,type==9||type==15,mac)){
                    if((mac[0]>>5)==1)wrong_group=((unsigned(mac[16])<<8)|mac[17])!=grant;
                    auto state=gate.mac(mac,grant);send(4,(state<<16)|gate.tg);send(10,mac[0]>>5);
                }else{gate.reset();send(4,0);}
                continue;
            }
            if(type!=0&&type!=6){gate.reset();continue;}
            if(wrong_group){gate.reset();continue;}
            bool play=gate.voice(d,type,grant);
            send(4,(unsigned(gate.clear)<<16)|gate.tg);
            if(!play||j.epoch!=epoch)continue;
            constexpr unsigned starts[]={11,48,96,133};
            unsigned written=0;for(unsigned i=0;i<(type==0?4u:2u);i++){
                if(j.epoch!=epoch||stopping)break;
                char cw[4][24]{},bits[49]{},err[32]{};int e=0,e2=0;short samples[160]{};
                p25mon::p2_ambe(d+starts[i],cw);
                mbe_processAmbe3600x2450Frame(samples,&e,&e2,err,cw,bits,&cur,&prev,&enh,1);
                auto h=pcm_head;if(h-pcm_tail+160>pcm_n)break;
                if(j.epoch!=epoch)break;
                for(unsigned k=0;k<160;k++)pcm[(h+k)&(pcm_n-1)]=samples[k];
                pcm_epoch=j.epoch;barrier();pcm_head=h+160;++written;
            }
            if(j.epoch==epoch)send(5,written);
        }
    }
    return 0;
}
}
class P25TdmaProcessor:public BasebandProcessor{
    static constexpr uint32_t fs=3072000;
    std::array<complex16_t,512> dst{};
    const buffer_c16_t dst_buffer{dst.data(),dst.size()};
    dsp::decimate::FIRC8xR16x24FS4Decim8 decim0{};
    dsp::decimate::FIRC16xR16x32Decim8 decim1{};
    dsp::decimate::FIRAndDecimateComplex filter{};
    p25mon::P2Control control{};
    p25mon::P2Detector tdma{};
    p25mon::LsmEqualizer lsm{};
    p25mon::P2Plan plan{};
    volatile bool use_lsm=false,reset_pending=false,plan_reset=false;
    volatile uint32_t scope=0;
    float iq_energy=0;uint32_t iq_count=0;
    Thread* worker_thread=nullptr;
public:
    P25TdmaProcessor(){
        decim0.configure(taps_11k0_decim_0.taps);decim1.configure(taps_11k0_decim_1.taps);
        filter.configure(taps_11k0_channel.taps,2);
        chBSemInit(&sem,TRUE);
        worker_thread=chThdCreateStatic(worker_wa,sizeof(worker_wa),NORMALPRIO-10,worker,nullptr);
        baseband_thread.start();
    }
    ~P25TdmaProcessor(){dab::audio_out::set_refill(nullptr);stopping=true;chBSemSignal(&sem);if(worker_thread)chThdWait(worker_thread);}
    void on_message(const Message* const m)override{
        if(m->id==Message::ID::AFSKRxConfigure){
            auto cfg=static_cast<const AFSKRxConfigureMessage*>(m);
            plan_reset=!cfg->trigger_word;scope=cfg->baudrate;use_lsm=(cfg->trigger_value&1)!=0;
            hint=cfg->word_length;reset_pending=true;++epoch;
        }
    }
    void execute(const buffer_c8_t& buffer)override{
        if(reset_pending){control.reset();tdma.reset();lsm.reset();iq_count=0;iq_energy=0;if(plan_reset)plan={};plan.scope=scope;reset_pending=false;}
        auto a=decim0.execute(buffer,dst_buffer);auto b=decim1.execute(a,dst_buffer);auto c=filter.execute(b,dst_buffer);
        feed_channel_stats(c);
        for(size_t i=0;i<c.count;i++){
            float x=c.p[i].real(),y=c.p[i].imag();iq_energy+=x*x+y*y;++iq_count;
            if(hint){tdma.push(x,y,[this](const p25mon::P2Burst& b2){send(3,b2.index);queue(b2,plan.network);});}
            else{
                if(use_lsm){auto z=lsm.push(x,y);x=z.r;y=z.i;}
                control.push(x,y,[this](p25mon::Event e){
                    if(e.kind==p25mon::Event::TDMA_SYNC)return;
                    send(e.kind,e.value);
                    if(e.kind==p25mon::Event::TSBK){
                        auto f=plan.block(control.last_block,control.last_nac);
                        if(f)shared_memory.application_queue.push(SubGhzDDataMessage{25,plan.tg,(uint64_t(control.last_nac|(plan.slot<<12))<<32)|f});
                    }
                });
            }
        }
        if(iq_count>=12000){
            unsigned m=48,n=0;for(auto& l:control.lanes){if(l.min_sync<m)m=l.min_sync;n+=l.seen_sync;l.min_sync=48;l.seen_sync=0;}
            auto rms=static_cast<unsigned>(sqrtf(iq_energy/iq_count));send(8,(m<<22)|((n>63?63:n)<<16)|(rms>65535?65535:rms));iq_count=0;iq_energy=0;
        }
    }
private:
    BasebandThread baseband_thread{fs,this,baseband::Direction::Receive,false};
    RSSIThread rssi_thread{};
};
int main(){dab::audio_out::init();dab::audio_out::set_refill(refill);EventDispatcher e{std::make_unique<P25TdmaProcessor>()};e.run();return 0;}
