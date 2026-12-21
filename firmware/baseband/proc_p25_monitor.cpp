// SPDX-License-Identifier: GPL-3.0-or-later
#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"
#include "dsp_decimate.hpp"
#include "dsp_fir_taps.hpp"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"
#include "p25_monitor_core.hpp"
#include "p25_trunk.hpp"
#include "p25_lsm.hpp"
#include "dab_audio_out.hpp"
extern "C" {
#include "p25_codec/mbelib.h"
}

namespace {
constexpr unsigned jobs_n=4,pcm_n=4096;
struct Job {p25mon::VoiceFrame f;uint32_t epoch;uint32_t stamp;};
Job jobs[jobs_n];
volatile uint32_t job_head=0,job_tail=0;
int16_t pcm[pcm_n];
volatile uint32_t pcm_head=0,pcm_tail=0;
volatile uint32_t epoch=1,pcm_epoch=0;
volatile bool stopping=false;
volatile uint32_t selected_scope=0;
volatile uint32_t grant_hint=0;
BinarySemaphore sem;
WORKING_AREA(worker_wa, 5632);
inline void barrier(){__asm__ volatile("" ::: "memory");}
inline void send(uint32_t kind,uint32_t value){
    shared_memory.application_queue.push(AFSKDataMessage{true,(kind<<28)|value});
}
void queue(const p25mon::VoiceFrame& f,uint32_t stamp){
    auto h=job_head;if(h-job_tail>=jobs_n)return;
    auto& j=jobs[h&(jobs_n-1)];j.f=f;j.epoch=epoch;j.stamp=stamp;
    barrier();job_head=h+1;chBSemSignal(&sem);
}
void refill(audio::sample_t* dest,size_t count){
    static unsigned phase=0;
    static int32_t a=0,b=0;
    static uint32_t seen_epoch=0;
    if(seen_epoch!=epoch){seen_epoch=epoch;phase=0;a=b=0;pcm_tail=pcm_head;}
    for(size_t i=0;i<count;i++){
        if(phase==0){
            a=b;
            auto t=pcm_tail;
            if(pcm_epoch==epoch&&t!=pcm_head){b=pcm[t&(pcm_n-1)];barrier();pcm_tail=t+1;}
            else b=0;
        }
        int16_t y=(a*(3-int(phase))+b*int(phase))/3;
        dest[i].left=y;dest[i].right=y;
        if(++phase==3)phase=0;
    }
}
msg_t worker(void*){
    // Heavy speech synthesis runs below SGPIO/DMA capture priority.
    static mbe_parms cur,prev,enh;
    p25mon::ClearGate gate;
    uint32_t last_epoch=0,last_stamp=0;
    while(!stopping){
        chBSemWait(&sem);
        while(job_tail!=job_head&&!stopping){
            auto t=job_tail;barrier();
            Job j=jobs[t&(jobs_n-1)];
            barrier();job_tail=t+1;
            if(j.epoch!=epoch)continue;
            if(last_epoch!=j.epoch||j.stamp-last_stamp>6000){
                if(last_epoch!=j.epoch){
                    auto hint=grant_hint;gate.start(hint>>16,hint&65535);
                }else gate.reset();
                mbe_initMbeParms(&cur,&prev,&enh);
            }
            last_epoch=j.epoch;last_stamp=j.stamp;
            bool voice=false;unsigned state=gate.accept(j.f,voice);
            if(j.epoch!=epoch)continue;
            send(4,(state<<16)|gate.tg);
            if(!voice||!p25mon::group_allowed(gate.tg,selected_scope))continue;
            // One LDU has nine 20ms IMBE speech frames. Queue at 8kHz; ISR upsamples 3x.
            unsigned written=0;
            for(unsigned i=0;i<9;i++){
                if(j.epoch!=epoch||stopping)break;
                char cw[8][23]{},bits[88]{},err[64]{};
                int e1=0,e2=0;short samples[160]{};
                p25mon::imbe_word(j.f,i,cw);
                mbe_processImbe7200x4400Frame(samples,&e1,&e2,err,cw,bits,&cur,&prev,&enh,1);
                auto h=pcm_head;
                if(h-pcm_tail+160>pcm_n)break;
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
class P25MonitorProcessor : public BasebandProcessor {
    static constexpr uint32_t fs=3072000;
    std::array<complex16_t,512> dst{};
    const buffer_c16_t dst_buffer{dst.data(),dst.size()};
    dsp::decimate::FIRC8xR16x24FS4Decim8 decim0{};
    dsp::decimate::FIRC16xR16x32Decim8 decim1{};
    dsp::decimate::FIRAndDecimateComplex filter{};
    p25mon::Detector detector{};
    p25mon::LsmEqualizer lsm{};
    volatile bool use_lsm=true;
    volatile bool reset_pending=false,plan_reset=false;
    p25mon::TrunkPlan plan{};
    float iq_energy=0;uint32_t iq_count=0;
    Thread* worker_thread=nullptr;
public:
    P25MonitorProcessor(){
        decim0.configure(taps_11k0_decim_0.taps);
        decim1.configure(taps_11k0_decim_1.taps);
        filter.configure(taps_11k0_channel.taps,2);
        chBSemInit(&sem,TRUE);
        worker_thread=chThdCreateStatic(worker_wa,sizeof(worker_wa),NORMALPRIO-10,worker,nullptr);
        baseband_thread.start();
    }
    ~P25MonitorProcessor(){
        dab::audio_out::set_refill(nullptr);
        stopping=true;chBSemSignal(&sem);
        if(worker_thread)chThdWait(worker_thread);
    }
    void on_message(const Message* const m) override{
        if(m->id==Message::ID::AFSKRxConfigure){auto cfg=static_cast<const AFSKRxConfigureMessage*>(m);
            plan_reset=!cfg->trigger_word;selected_scope=cfg->baudrate;use_lsm=(cfg->trigger_value&1)!=0;grant_hint=cfg->word_length;reset_pending=true;++epoch;}
    }
    void execute(const buffer_c8_t& buffer) override{
        if(reset_pending){detector.reset();lsm.reset();iq_energy=0;iq_count=0;if(plan_reset)plan={};plan.scope=selected_scope;reset_pending=false;}
        auto a=decim0.execute(buffer,dst_buffer);
        auto b=decim1.execute(a,dst_buffer);
        auto c=filter.execute(b,dst_buffer);
        feed_channel_stats(c);
        for(size_t i=0;i<c.count;++i){
            float x=c.p[i].real(),y=c.p[i].imag();
            iq_energy+=x*x+y*y;++iq_count;
            if(use_lsm){auto z=lsm.push(x,y);x=z.r;y=z.i;}
            detector.push(x,y,[this](p25mon::Event e){
                send(e.kind,e.value);
                if(e.kind==p25mon::Event::TSBK){bool tdma=false;auto f=plan.block(detector.last_block,tdma);if(f){shared_memory.application_queue.push(SubGhzDDataMessage{25,plan.last_tg,(uint64_t(detector.last_nac)<<32)|f});}else if(tdma)send(7,0);}
                if(e.kind==p25mon::Event::NID && ((e.value&15)==3||(e.value&15)==15)){
                    p25mon::VoiceFrame f;f.nid=e.value&65535;queue(f,detector.clock);
                }
            },[this](const p25mon::VoiceFrame& f){queue(f,detector.clock);});
        }
        if(iq_count>=12000){
            unsigned m=48,n=0;for(auto& l:detector.lanes){if(l.min_sync<m)m=l.min_sync;n+=l.seen_sync;l.min_sync=48;l.seen_sync=0;}
            unsigned rms=static_cast<unsigned>(sqrtf(iq_energy/iq_count));if(rms>65535)rms=65535;
            send(8,(m<<22)|((n>63?63:n)<<16)|rms);iq_count=0;iq_energy=0;
        }
    }
private:
    BasebandThread baseband_thread{fs,this,baseband::Direction::Receive,false};
    RSSIThread rssi_thread{};
};
int main(){
    dab::audio_out::init();dab::audio_out::set_refill(refill);
    EventDispatcher e{std::make_unique<P25MonitorProcessor>()};e.run();return 0;
}
