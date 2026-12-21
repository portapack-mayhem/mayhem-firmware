// SPDX-License-Identifier: GPL-3.0-or-later
// P25 CAI monitor: systematic NID, rate-1/2 TSBK Viterbi and CRC.
// NID generator rows and trellis mapping from GPL OP25 (boatbod/op25).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "p25_voice.hpp"
namespace p25mon {
constexpr uint64_t sync1=0x5575f5ff77ffULL, mask1=0xffffffffffffULL;
constexpr uint64_t sync2=0x575d57f7ffULL, mask2=0xffffffffffULL;
inline unsigned weight(uint64_t n) { unsigned c=0; while(n){n &= n-1; ++c;} return c; }
constexpr uint64_t encode_nid(uint16_t d) {
    constexpr uint64_t m[16]={
        0x8000cd930bdd3b2aULL,0x4000ab5a8e33a6beULL,0x2000983e4cc4e874ULL,0x10004c1f2662743aULL,
        0x0800eb9c98ec0136ULL,0x0400b85d47ab3bb0ULL,0x02005c2ea3d59dd8ULL,0x01002e1751eaceecULL,
        0x0080170ba8f56776ULL,0x0040c616dfa78890ULL,0x0020630b6fd3c448ULL,0x00103185b7e9e224ULL,
        0x000818c2dbf4f112ULL,0x0004c1f2662743a2ULL,0x0002ad6a38ce9afbULL,0x00019b2617ba7657ULL};
    uint64_t c=0;
    for(unsigned i=0;i<16;++i) if(d&(0x8000u>>i)) c^=m[i];
    return c;
}
inline uint64_t syndrome(uint64_t x) {return x ^ encode_nid(uint16_t(x>>48));}
inline bool nid(uint64_t x,uint16_t& d,uint8_t& errors) {
    // Cheap correlation against the known control NAC from the user's
    // validated recording. Five errors max, full 64-bit codeword, sync
    // still required, and a subsequent TSBK must pass CRC for control lock.
    constexpr uint16_t known=0x2647;
    unsigned near=weight(x^encode_nid(known));
    if(near<=5){d=known;errors=near;return true;}
    auto s=syndrome(x); errors=0;
    if(s){
        uint64_t syn[64];
        for(unsigned i=0;i<64;++i) {
            syn[i]=syndrome(1ULL<<i);
            if(s==syn[i]){x^=1ULL<<i; errors=1; break;}
        }
        if(!errors) {
            for(unsigned i=0;i<64 && !errors;++i) for(unsigned j=i+1;j<64;++j)
                if((syn[i]^syn[j])==s){x^=(1ULL<<i)|(1ULL<<j); errors=2; break;}
            if(!errors) return false;
        }
    }
    d=uint16_t(x>>48);
    switch(d&15){case 0:case 3:case 5:case 7:case 10:case 12:case 15: return true;default:return false;}
}
constexpr uint8_t trellis[4][4]={{2,12,1,15},{14,0,13,3},{9,7,10,4},{5,11,6,8}};
inline unsigned interleave(unsigned i) {
    // 49 four-bit groups: 13 in column 0, 12 in each of the other columns.
    return (i/4)+(i%4==0?0:13+12*(i%4-1));
}
inline uint16_t crc(const uint8_t* b,unsigned n) {
    uint32_t c=0;
    for(unsigned i=0;i<n;++i) for(int j=7;j>=0;--j) {
        c=(c<<1)|((b[i]>>j)&1); if(c&0x10000)c^=0x11021;
    }
    return uint16_t(c^0xffff);
}
inline bool tsbk(const uint8_t* dibits,uint8_t* data,uint8_t& metric) {
    uint8_t prev[49][4], cost[4]={0,100,100,100};
    for(unsigned i=0;i<49;++i){
        auto k=interleave(i);
        auto sym=(dibits[k*2]<<2)|dibits[k*2+1];
        uint8_t next[4]={255,255,255,255};
        for(unsigned q=0;q<4;++q) for(unsigned p=0;p<4;++p) {
            unsigned v=cost[p]+weight(sym^trellis[p][q]);
            if(v<next[q]){next[q]=v;prev[i][q]=p;}
        }
        for(unsigned q=0;q<4;++q)cost[q]=next[q];
    }
    metric=cost[0]; if(metric>24)return false;
    uint8_t state=0;
    for(int i=0;i<12;++i)data[i]=0;
    for(int i=48;i>=0;--i){
        if(i<48)data[i/4]|=state<<(6-2*(i%4));
        state=prev[i][state];
    }
    return crc(data,12)==0;
}
struct Event {enum Kind:uint8_t{None, NID, TSBK, TDMA_SYNC} kind=None; uint32_t value=0;};
struct Lane {
    uint64_t rolling=0, word=0; uint8_t n=0, status=0, invert=0, stage=0, blocks=0;
    uint8_t payload[98]{}, last_data[12]{};
    uint8_t min_sync=48, seen_sync=0;
    uint16_t nid_data=0;
    void reset(){rolling=0;word=0;n=0;status=0;invert=0;stage=0;blocks=0;min_sync=48;seen_sync=0;}
    Event push(uint8_t dibit) {
        rolling=((rolling<<2)|dibit)&mask1;
        if(!stage){
            unsigned err=weight(rolling^sync1), rev=weight(rolling^(sync1^0xaaaaaaaaaaaaULL));
            unsigned near=err<rev?err:rev;if(near<min_sync)min_sync=near;
            if(err<=2||rev<=2) {
                if(seen_sync<63)++seen_sync;
                invert=rev<err?2:0;stage=1;word=0;n=0;status=24;
            }
            return {};
        }
        // Every 36th transmitted dibit (counting sync) is a status symbol.
        if(status==35){status=0;return {};} ++status;
        dibit^=invert;
        if(stage==1) {
            word=(word<<2)|dibit;
            if(++n==32){
                uint16_t d;uint8_t e;
                if(!nid(word,d,e)){stage=0;word=0;n=0;return {};}
                n=0;blocks=0;nid_data=d;
                if((d&15)==7)stage=2;else stage=0;
                return {Event::NID,uint32_t(d)|(uint32_t(e)<<16)};
            }
        } else {
            payload[n++]=dibit;
            if(n==98) {
                n=0;uint8_t data[12],metric;
                bool ok=tsbk(payload,data,metric);
                if(++blocks>=3 || (ok && (data[0]&0x80)))stage=0;
                if(ok)for(unsigned i=0;i<12;i++)last_data[i]=data[i];
                if(ok)return {Event::TSBK,uint32_t(data[0]&63)|(uint32_t(data[1])<<8)|(uint32_t(metric)<<16)};
            }
        }
        return {};
    }
};

// Runs at 24 ksample/s after channel selection. One-symbol differential
// detector with all integer sample phases and three carrier-offset bins.
// Optional upstream LSM equalizer. No Phase II ISCH decoder yet.
struct Detector {
    Lane lanes[15]{};
    uint8_t last_block[12]{};
    uint16_t last_nac=0;
    uint64_t tdma[12]{};
    VoiceFrame frame{};
    unsigned cap_lane=0,cap_pos=0,cap_status=0,cap_end=0;
    uint8_t cap_inv=0,cap_err=0;
    float quality[15]{},cap_quality=0;
    uint32_t cap_clock=0;
    float ih[5]{},qh[5]{};
    unsigned pos=0,phase4=0,warm=0;
    uint32_t clock=0,last_nid=0,last_tsbk=0,last_td=0;
    static uint8_t slice(float re,float im){return uint8_t((im<0?2:0)|(re<0?1:0));}
    static uint8_t hypothesis(float re,float im,unsigned h){
        if(h==1)return slice(0.8660254f*re+0.5f*im,0.8660254f*im-0.5f*re);
        if(h==2)return slice(0.8660254f*re-0.5f*im,0.8660254f*im+0.5f*re);
        return slice(re,im);
    }
    void reset(){
        for(auto& l:lanes)l.reset();
        for(auto& a:tdma)a=0;
        for(auto& a:ih)a=0;
        for(auto& a:qh)a=0;
        for(auto& a:quality)a=0;
        warm=0;pos=0;phase4=0;cap_end=0;
    }
    template<typename Emit> void push(float x,float y,Emit emit){
        push(x,y,emit,[](const VoiceFrame&){});
    }
    template<typename Emit,typename Voice> void push(float x,float y,Emit emit,Voice voice){
        unsigned prev4=(pos+1)%5;
        float re5=x*ih[pos]+y*qh[pos],im5=y*ih[pos]-x*qh[pos];
        float re4=x*ih[prev4]+y*qh[prev4],im4=y*ih[prev4]-x*qh[prev4];
        ih[pos]=x;qh[pos]=y;++clock;
        if(warm>=5){
            for(unsigned h=0;h<3;++h){
                unsigned lane=pos*3+h;
                float rr=re5,ii=im5;
                if(h==1){rr=.8660254f*re5+.5f*im5;ii=.8660254f*im5-.5f*re5;}
                if(h==2){rr=.8660254f*re5-.5f*im5;ii=.8660254f*im5+.5f*re5;}
                uint8_t d=slice(rr,ii);
                float ar=rr<0?-rr:rr,ai=ii<0?-ii:ii;
                float conf=(ar+ai)>1e-12f?(ar<ai?ar:ai)/(ar+ai):0;
                quality[lane]+=.05f*(conf-quality[lane]);
                if(cap_end&&lane==cap_lane&&clock-cap_clock>=5){
                    if(cap_status==35)cap_status=0;
                    else{
                        ++cap_status;frame.dibit(cap_pos++,d^cap_inv);
                        if(cap_pos==cap_end){cap_end=0;voice(frame);}
                    }
                }
                auto e=lanes[lane].push(d);
                if(e.kind==Event::NID){
                    unsigned duid=e.value&15,err=(e.value>>16)&15;
                    bool fresh=!cap_end || clock-cap_clock<5;
                    if(fresh&&(duid==0||duid==5||duid==10)&&(!cap_end||err<cap_err||(err==cap_err&&quality[lane]>cap_quality))){
                        frame.nid=e.value&65535; cap_lane=lane;cap_inv=lanes[lane].invert;
                        cap_pos=56;cap_status=lanes[lane].status;cap_clock=clock;cap_err=err;cap_quality=quality[lane];
                        cap_end=duid==0?380:840;
                    }
                }
                if(e.kind==Event::NID && clock-last_nid>120){last_nid=clock;emit(e);}
                if(e.kind==Event::TSBK && clock-last_tsbk>120){last_tsbk=clock;last_nac=lanes[lane].nid_data>>4;for(unsigned i=0;i<12;i++)last_block[i]=lanes[lane].last_data[i];emit(e);}
                auto& r=tdma[phase4*3+h];
                r=((r<<2)|hypothesis(re4,im4,h))&mask2;
                if((r==sync2||r==(sync2^0xaaaaaaaaaaULL))&&clock-last_td>480){
                    last_td=clock;emit(Event{Event::TDMA_SYNC,0});
                }
            }
        }else ++warm;
        pos=(pos+1)%5;phase4=(phase4+1)%4;
    }
};
}
