// SPDX-License-Identifier: GPL-3.0-or-later
// P25 Phase II downlink burst, signaling and clear-only speech gate.
// Layout derived from OP25 p25p2_tdma.cc (KA1RBI, Graham J. Norbury).
#pragma once
#include "p25_monitor_core.hpp"
#include "p25_tdma_tables.hpp"
namespace p25mon {
constexpr unsigned p2_symbols=180;
constexpr uint64_t p2_mask=0xffffffffffULL;
inline uint64_t isch_code(unsigned i){
    uint64_t w=isch_base;for(unsigned j=0;j<7;j++)if(i&(1u<<j))w^=isch_basis[j];return w;
}
inline int isch_decode(uint64_t w){
    if(weight(w^sync2)<=3)return -2;
    unsigned best=4;int result=-1;
    for(unsigned i=0;i<128;i++){unsigned e=weight(w^isch_code(i));if(e<best){best=e;result=i;}}
    return result;
}
inline int p2_duid(const uint8_t* d){
    unsigned v=(d[10]<<6)|(d[47]<<4)|(d[132]<<2)|d[169];
    for(unsigned i=0;i<16;i++)if(weight(v^duid_code[i])<=1)return i;
    return -1;
}
struct P2Burst {uint8_t index=0,d[180]{};};
struct P2Lane {
    uint64_t roll=0;unsigned pos=0,allow=0;
    int index=-1;uint8_t inv=0;P2Burst b{};
    void reset(){roll=0;pos=allow=0;index=-1;inv=0;}
    bool push(uint8_t d){
        roll=((roll<<2)|d)&p2_mask;
        unsigned e=weight(roll^sync2),rev=weight(roll^(sync2^0xaaaaaaaaaaULL));
        if((e<=2||rev<=2)&&(!allow||pos==19)){
            inv=rev<e?2:0;
            for(unsigned i=0;i<20;i++)b.d[i]=(sync2>>(38-2*i))&3;
            pos=20;allow=10;return false;
        }
        if(!allow)return false;
        b.d[pos++]=d^inv;
        if(pos<180)return false;
        pos=0;--allow;
        uint64_t w=0;for(unsigned i=0;i<20;i++)w=(w<<2)|b.d[i];
        int info=isch_decode(w);
        if(info>=0){
            int k=((info>>3)&3)*4+((info>>5)&3);
            if(k>=12||(k&2)){index=-1;return false;}
            index=k;
        }else if(info==-2&&index>=0){
            index=(index+1)%12;if(!(index&2)){index=-1;return false;}
        }else {index=-1;return false;}
        b.index=index;return true;
    }
};
struct P2Control {
    Lane lanes[15]{};uint8_t last_block[12]{};uint16_t last_nac=0;
    float ih[5]{},qh[5]{};unsigned pos=0,warm=0;
    uint32_t clock=0,last_nid=0,last_crc=0;
    void reset(){for(auto& l:lanes)l.reset();for(auto& x:ih)x=0;for(auto& x:qh)x=0;pos=warm=0;}
    template<class F>void push(float x,float y,F out){
        float re=x*ih[pos]+y*qh[pos],im=y*ih[pos]-x*qh[pos];ih[pos]=x;qh[pos]=y;++clock;
        if(warm>=5)for(unsigned h=0;h<3;h++){
            auto& l=lanes[pos*3+h];auto e=l.push(Detector::hypothesis(re,im,h));
            if(e.kind==Event::NID&&clock-last_nid>120){last_nid=clock;out(e);}
            if(e.kind==Event::TSBK&&clock-last_crc>120){
                last_crc=clock;last_nac=l.nid_data>>4;for(unsigned i=0;i<12;i++)last_block[i]=l.last_data[i];out(e);
            }
        }else ++warm;
        pos=(pos+1)%5;
    }
};
struct P2Detector {
    P2Lane lanes[12]{};float ih[4]{},qh[4]{};unsigned pos=0,warm=0;
    uint32_t clock=0,last=0;
    void reset(){for(auto& l:lanes)l.reset();for(auto& x:ih)x=0;for(auto& x:qh)x=0;pos=warm=0;clock=last=0;}
    template<class F>void push(float x,float y,F out){
        float re=x*ih[pos]+y*qh[pos],im=y*ih[pos]-x*qh[pos];ih[pos]=x;qh[pos]=y;++clock;
        if(warm>=4)for(unsigned h=0;h<3;h++){
            auto& l=lanes[pos*3+h];
            if(l.push(Detector::hypothesis(re,im,h))&&clock-last>600){last=clock;out(l.b);}
        }else ++warm;
        pos=(pos+1)&3;
    }
};
inline unsigned p2_slot(unsigned i){return (i&1)^(i>=10);}
inline uint64_t p2_step(uint64_t r){
    unsigned top=(r>>43)&1;
    return ((r<<1)&0xfffffffffffULL)^((uint64_t(top)<<40)|(uint64_t(top)<<35)|(uint64_t(top)<<29)|(uint64_t(top)<<24)|(uint64_t(top)<<10)|top);
}
inline void p2_mask_make(uint64_t seed,uint8_t* out){
    // Linear initializer from the public OP25 TDMA LFSR definition.
    uint64_t r=seed^(seed>>4)^(seed>>9)^(seed>>15)^(seed>>20)^(seed>>34);
    for(unsigned i=0;i<2160;i++){
        unsigned a=r>>43;r=p2_step(r);unsigned b=r>>43;r=p2_step(r);out[i]=(a<<1)|b;
    }
}
// RS(63,35) or shortened RS with known trailing erasures. Remove erasure
// contributions from the syndromes, solve unknown locator via BM, then
// solve a small Vandermonde system for magnitudes. Require a parity margin.
inline bool p2_rs(uint8_t* v,unsigned n,unsigned erasures){
    constexpr unsigned p=28;
    uint8_t s[p]{};
    if(rs_syndrome(v,n,p,s))return true;
    uint8_t E[29]{1};unsigned el=0;
    for(unsigned j=0;j<erasures;j++){
        uint8_t x=alpha(j);
        for(int k=int(el);k>=0;k--)E[k+1]^=gf(E[k],x);
        ++el;
    }
    uint8_t f[p]{};
    for(unsigned i=el;i<p;i++)for(unsigned j=0;j<=el;j++)f[i-el]^=gf(E[j],s[i-j]);
    uint8_t C[29]{1},B[29]{1},T[29]{};
    unsigned L=0,m=1;uint8_t b=1;unsigned count=p-el;
    for(unsigned i=0;i<count;i++){
        uint8_t d=f[i];for(unsigned j=1;j<=L&&j<=i;j++)d^=gf(C[j],f[i-j]);
        if(!d){++m;continue;}
        for(unsigned j=0;j<=count;j++)T[j]=C[j];
        uint8_t q=gf(d,invgf(b));
        for(unsigned j=0;j+m<=count;j++)C[j+m]^=gf(q,B[j]);
        if(2*L<=i){L=i+1-L;for(unsigned j=0;j<=count;j++)B[j]=T[j];b=d;m=1;}else ++m;
    }
    if(2*L+el>=p)return false;
    uint8_t pos[28]{},x[28]{};unsigned ec=0;
    for(unsigned i=0;i<n-erasures;i++){
        uint8_t z=alpha((63-(n-1-i))%63),a=C[L];
        for(int j=int(L)-1;j>=0;j--)a=gf(a,z)^C[j];
        if(!a){if(ec>=L)return false;pos[ec]=i;x[ec++]=alpha(n-1-i);}
    }
    if(ec!=L)return false;
    for(unsigned i=n-erasures;i<n;i++){pos[ec]=i;x[ec++]=alpha(n-1-i);}
    if(!ec)return false;
    uint8_t A[28][29]{};
    for(unsigned j=0;j<ec;j++){uint8_t z=x[j];for(unsigned i=0;i<ec;i++){A[i][j]=z;z=gf(z,x[j]);}}
    for(unsigned i=0;i<ec;i++)A[i][ec]=s[i];
    for(unsigned i=0;i<ec;i++){
        unsigned j=i;while(j<ec&&!A[j][i])++j;if(j==ec)return false;
        if(j!=i)for(unsigned k=0;k<=ec;k++){auto z=A[i][k];A[i][k]=A[j][k];A[j][k]=z;}
        uint8_t q=invgf(A[i][i]);for(unsigned k=i;k<=ec;k++)A[i][k]=gf(A[i][k],q);
        for(unsigned j2=0;j2<ec;j2++)if(j2!=i){q=A[j2][i];for(unsigned k=i;k<=ec;k++)A[j2][k]^=gf(q,A[i][k]);}
    }
    for(unsigned i=0;i<ec;i++)v[pos[i]]^=A[i][ec];
    return rs_syndrome(v,n,p,s);
}
inline bool p2_acch(const uint8_t* d,bool fast,uint8_t* out){
    uint8_t v[63]{};unsigned pos=0,start=fast?9:5;
    auto put=[&](unsigned a,unsigned z){for(unsigned i=a;i<z;i++){unsigned j=start+pos/3;v[j]=(v[j]<<2)|d[i];++pos;}};
    put(11,47);if(fast){put(48,79);put(100,132);}else put(48,132);put(133,169);
    if(!p2_rs(v,63,fast?9:6))return false;
    unsigned bits=fast?144:168;uint16_t c=0,check=0;
    for(unsigned i=0;i<bits+12;i++){
        unsigned bit=(v[start+i/6]>>(5-i%6))&1;
        if(i<bits){out[i/8]=(out[i/8]<<1)|bit;c=(c<<1)|bit;}else{check=(check<<1)|bit;c<<=1;}
        if(c&0x1000)c^=0x1897;
    }
    return check==(c^0xfff);
}
inline void p2_ambe(const uint8_t* d,char out[4][24]){
    for(unsigned i=0;i<72;i++){auto k=ambe_map[i];out[k/24][k%24]=(d[i/2]>>(1-i%2))&1;}
}
// Fail-closed group clear gate: MAC_PTT must be CRC-validated (caller);
 // ESS may establish next superframe protection only after all five bursts.
struct P2Gate {
    uint16_t tg=0;uint8_t ess[44]{};unsigned parts=0;bool clear=false;
    void reset(){tg=0;parts=0;clear=false;}
    unsigned mac(const uint8_t* d,uint16_t grant){
        auto op=d[0]>>5;
        if(op==1){parts=0;tg=(d[16]<<8)|d[17];clear=tg==grant&&tg&&d[10]==0x80;return d[10]!=0x80?2:clear?1:0;}
        if(op==2||op==3||op==6)reset();
        return clear?1:0;
    }
    bool voice(const uint8_t* d,unsigned type,uint16_t grant){
        if(type==0){
            if(parts>=4){clear=false;parts=0;}
            for(unsigned i=0;i<4;i++)ess[parts*4+i]=(d[84+3*i]<<4)|(d[85+3*i]<<2)|d[86+3*i];
            ++parts;return clear&&tg==grant;
        }
        if(type==6){
            bool old=clear;clear=false;
            if(parts==4){
                unsigned j=84;for(unsigned i=0;i<28;i++){ess[16+i]=(d[j]<<4)|(d[j+1]<<2)|d[j+2];j+=i==15?4:3;}
                if(p2_rs(ess,44,0)&&((ess[0]<<2)|(ess[1]>>4))==0x80){clear=bool(grant);tg=grant;}
            }
            parts=0;return old&&clear&&tg==grant;
        }
        return false;
    }
};
}
