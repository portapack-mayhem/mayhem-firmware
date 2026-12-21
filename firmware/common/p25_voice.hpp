// SPDX-License-Identifier: GPL-3.0-or-later
// P25 Phase I HDU, LC/ESS, and IMBE frame extraction. On-air map verified
// against OP25 (GPL) and p25craft (Michael Ossmann).
#pragma once
#include <stdint.h>
#include <stddef.h>
namespace p25mon {
struct VoiceFrame {
    uint16_t nid=0;
    uint8_t bytes[210]{};
    unsigned bit(unsigned i) const {return (bytes[i>>3]>>(7-(i&7)))&1;}
    unsigned word(unsigned off,unsigned n) const {
        unsigned u=0;while(n--)u=(u<<1)|bit(off++);return u;
    }
    void dibit(unsigned i,uint8_t d) {
        unsigned pos=i>>2,shift=6-2*(i&3);
        bytes[pos]=(bytes[pos]&~(3u<<shift))|((d&3)<<shift);
    }
};
inline uint8_t gf(uint8_t a,uint8_t b){
    unsigned p=0;while(b){if(b&1)p^=a;b>>=1;a<<=1;if(a&64)a^=0x43;}return p;
}
inline uint8_t alpha(unsigned i){uint8_t v=1;while(i--)v=gf(v,2);return v;}
inline uint8_t invgf(uint8_t a){uint8_t r=1;for(unsigned i=0;i<62;i++)r=gf(r,a);return r;}
inline bool rs_syndrome(const uint8_t* v,unsigned n,unsigned p,uint8_t* s){
    bool ok=true;uint8_t x=1;
    for(unsigned i=0;i<p;i++){x=gf(x,2);uint8_t a=0;for(unsigned j=0;j<n;j++)a=gf(a,x)^v[j];s[i]=a;if(a)ok=false;}
    return ok;
}
// RS shortening is leading zero symbols: evaluate the transmitted polynomial
// directly. Refuse correction beyond p/2-1 to retain error-detection margin.
inline bool rs_decode(uint8_t* v,unsigned n,unsigned p) {
    uint8_t s[16]{};
    if(rs_syndrome(v,n,p,s))return true;
    uint8_t C[17]{1},B[17]{1},T[17]{};unsigned L=0,m=1;uint8_t b=1;
    for(unsigned i=0;i<p;i++){
        uint8_t d=s[i];for(unsigned j=1;j<=L&&j<=i;j++)d^=gf(C[j],s[i-j]);
        if(!d){++m;continue;}
        for(unsigned j=0;j<=p;j++)T[j]=C[j];
        uint8_t q=gf(d,invgf(b));
        for(unsigned j=0;j+m<=p;j++)C[j+m]^=gf(q,B[j]);
        if(2*L<=i){L=i+1-L;for(unsigned j=0;j<=p;j++)B[j]=T[j];b=d;m=1;}else ++m;
    }
    if(!L||L>=p/2||L>7)return false;
    uint8_t pos[8]{},x[8]{};unsigned e=0;
    for(unsigned i=0;i<n;i++){
        uint8_t z=alpha((63-(n-1-i))%63),a=C[L];
        for(int j=int(L)-1;j>=0;--j)a=gf(a,z)^C[j];
        if(!a){if(e>=L)return false;pos[e]=i;x[e++]=alpha(n-1-i);}
    }
    if(e!=L)return false;
    uint8_t A[8][9]{};
    for(unsigned j=0;j<e;j++){uint8_t z=x[j];for(unsigned i=0;i<e;i++){A[i][j]=z;z=gf(z,x[j]);}}
    for(unsigned i=0;i<e;i++)A[i][e]=s[i];
    for(unsigned i=0;i<e;i++){
        unsigned j=i;while(j<e&&!A[j][i])++j;if(j==e)return false;
        if(j!=i)for(unsigned k=0;k<=e;k++){auto t=A[i][k];A[i][k]=A[j][k];A[j][k]=t;}
        uint8_t q=invgf(A[i][i]);for(unsigned k=i;k<=e;k++)A[i][k]=gf(A[i][k],q);
        for(unsigned j2=0;j2<e;j2++)if(j2!=i){q=A[j2][i];for(unsigned k=i;k<=e;k++)A[j2][k]^=gf(q,A[i][k]);}
    }
    for(unsigned i=0;i<e;i++)v[pos[i]]^=A[i][e];
    return rs_syndrome(v,n,p,s);
}
inline unsigned pop32(unsigned v){unsigned n=0;while(v){v&=v-1;++n;}return n;}
inline uint32_t golay18(unsigned d){
    constexpr uint32_t g[6]={0403315,0201547,0106706,045227,024476,014353};
    uint32_t u=0;for(unsigned i=0;i<6;i++)if(d&(32>>i))u^=g[i];return u;
}
inline uint32_t ham10(unsigned d){
    constexpr uint16_t g[6]={0x20e,0x10d,0x08b,0x047,0x023,0x01c};
    uint32_t u=0;for(unsigned i=0;i<6;i++)if(d&(32>>i))u^=g[i];return u;
}
inline uint8_t decode_inner(unsigned v,bool header) {
    unsigned best=99,which=0;
    for(unsigned d=0;d<64;d++){unsigned e=pop32(v^(header?golay18(d):ham10(d)));if(e<best){best=e;which=d;}}
    // RS will detect/correct corrupted symbols, even if inner decoder was unable to correct.
    return which;
}
inline bool hdu_info(const VoiceFrame& f,uint8_t& alg,uint16_t& tg){
    uint8_t v[36];for(unsigned i=0;i<36;i++)v[i]=decode_inner(f.word(112+i*18,18),true);
    if(!rs_decode(v,36,16))return false;
    alg=((v[13]&15)<<4)|(v[14]>>2);
    tg=((v[17]&15)<<12)|(v[18]<<6)|v[19];
    return true;
}
inline bool ldu_info(const VoiceFrame& f,uint8_t* data,unsigned parity){
    // Six groups of 40 logical bits, each containing four protected hexbits.
    uint8_t v[24];for(unsigned i=0;i<24;i++)v[i]=decode_inner(f.word(400+184*(i/4)+10*(i%4),10),false);
    if(!rs_decode(v,24,parity))return false;
    for(unsigned i=0;i<24-parity;i+=4){
        *data++=(v[i]<<2)|(v[i+1]>>4);
        *data++=(v[i+1]<<4)|(v[i+2]>>2);
        *data++=(v[i+2]<<6)|v[i+3];
    }
    return true;
}
inline void imbe_word(const VoiceFrame& f,unsigned index,char out[8][23]){
    constexpr uint16_t start[9]={112,256,440,624,808,992,1176,1360,1536};
    // 6 x 24 permutation, alternately reversing the column pairing.
    unsigned j=0;
    for(unsigned row=0;row<6;row++)for(unsigned col=0;col<24;col++){
        unsigned i=6*col+(row^(col&1));
        unsigned r,k;
        if(j<92){r=j/23;k=22-j%23;}
        else if(j<137){r=4+(j-92)/15;k=14-(j-92)%15;}
        else {r=7;k=6-(j-137);}
        out[r][k]=f.bit(start[index]+i);++j;
    }
}
struct ClearGate {
    bool clear=false;
    uint16_t nac=0,tg=0;
    void reset(){clear=false;nac=0;tg=0;}
    // A CRC-validated grant supplies identity only, NEVER encryption status.
    // NAC mismatch, lost continuity or termination invalidate the hint.
    void start(uint16_t expected_nac,uint16_t grant_tg){
        reset();nac=expected_nac;tg=grant_tg;
    }
    // 0 unknown/invalid, 1 verified clear, 2 protected.
    unsigned accept(const VoiceFrame& f,bool& voice){
        voice=false;
        unsigned duid=f.nid&15, next_nac=f.nid>>4;
        if(next_nac!=nac){reset();nac=next_nac;}
        if(duid==0){
            uint8_t a;uint16_t t;
            clear=false;if(!hdu_info(f,a,t))return 0;
            tg=t;clear=a==0x80;return clear?1:2;
        }
        if(duid==5){
            uint8_t lc[9];
            if(!ldu_info(f,lc,12)){clear=false;return 0;}
            unsigned op=lc[0]&0x3f;
            if((lc[0]&0x80)||(op==0&&(lc[2]&0x40))){clear=false;return 2;}
            if(op==3){reset();return 0;} // individual calls are outside group policy
            if(op==0)tg=(lc[4]<<8)|lc[5];
            voice=clear;return clear?1:0;
        }
        if(duid==10){
            uint8_t ess[12];if(!ldu_info(f,ess,8)){clear=false;return 0;}
            voice=clear&&ess[9]==0x80;clear=ess[9]==0x80;
            return clear?1:2;
        }
        reset();return 0;
    }
};
}
