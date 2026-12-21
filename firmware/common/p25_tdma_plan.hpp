// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "p25_group_filter.hpp"
#include <stdint.h>
namespace p25mon {
struct P2Plan {
    struct Band {uint32_t base=0;uint16_t step=0;uint8_t slots=0;};
    Band bands[16]{};
    uint32_t scope=0;uint16_t tg=0;uint8_t slot=0;
    uint64_t network=0;
    static unsigned u16(const uint8_t* d){return unsigned(d[0])*256+d[1];}
    uint32_t grant(unsigned c,unsigned t){
        auto b=bands[c>>12];if(b.slots!=2||!network||!group_allowed(t,scope))return 0;
        uint64_t f=uint64_t(b.base)+uint64_t(b.step)*((c&4095)/2);
        if(f<20000000||f>240000000)return 0;
        tg=t;slot=c&1;return uint32_t(f);
    }
    uint32_t block(const uint8_t* d,uint16_t nac){
        tg=0;if(d[1]||(d[0]&0x40))return 0;
        if(network&&(d[0]&63)!=0x3b&&(network&4095)!=nac)return 0;
        switch(d[0]&63){
        case 0x3b:{
            uint32_t w=(uint32_t(d[3])<<12)|(uint32_t(d[4])<<4)|(d[5]>>4);
            unsigned s=((d[5]&15)<<8)|d[6];network=(uint64_t(w)<<24)|(s<<12)|nac;break;}
        case 0x33:case 0x34:case 0x3d:{
            auto& b=bands[d[2]>>4];unsigned type=d[2]&15;
            b.slots=(d[0]&63)!=0x33?1:type<3?1:(type==3||type==5)?2:type==4?4:0;
            b.step=((d[4]&3)*256+d[5])*25;
            b.base=(uint32_t(d[6])<<24)|(uint32_t(d[7])<<16)|(uint32_t(d[8])<<8)|d[9];
            if(!b.base||!b.step)b.slots=0;break;}
        case 0:case 3:
            if(d[2]&0x40)return 0;
            return (d[0]&63)==0?grant(u16(d+3),u16(d+5)):grant(u16(d+4),u16(d+8));
        case 2:{
            auto f=grant(u16(d+2),u16(d+4));return f?f:grant(u16(d+6),u16(d+8));}
        }
        return 0;
    }
};
}
