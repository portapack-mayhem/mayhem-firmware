// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include "p25_group_filter.hpp"
namespace p25mon {
struct TrunkPlan {
    struct Band {uint32_t base=0;uint16_t step=0;uint8_t slots=0;};
    Band bands[16]{};
    uint32_t scope=0;
    uint16_t last_tg=0;
    static unsigned u16(const uint8_t* b){return unsigned(b[0])*256+b[1];}
    // Returns downlink frequency in 5 Hz units. TDMA grants are reported but not followed.
    uint32_t grant(unsigned c,unsigned tg,bool& tdma) {
        auto b=bands[c>>12];if(!b.slots||!group_allowed(tg,scope))return 0;
        if(b.slots!=1){tdma=true;return 0;}
        uint64_t f=uint64_t(b.base)+uint64_t(b.step)*(c&4095);
        if(f<20000000||f>240000000)return 0;
        last_tg=tg;return uint32_t(f);
    }
    uint32_t block(const uint8_t* d,bool& tdma){
        tdma=false;last_tg=0;
        if(d[1]!=0||(d[0]&0x40))return 0; // standard, unprotected control blocks only
        auto op=d[0]&63;
        if(op==0x33||op==0x34||op==0x3d){
            auto& b=bands[d[2]>>4];
            unsigned type=d[2]&15;
            b.slots=op!=0x33?1:type<3?1:type==3||type==5?2:type==4?4:0;
            b.step=((d[4]&3)*256+d[5])*25;
            b.base=(uint32_t(d[6])<<24)|(uint32_t(d[7])<<16)|(uint32_t(d[8])<<8)|d[9];
            if(!b.step||!b.base)b.slots=0;
        }else if(op==0x00||op==0x03){
            if(d[2]&0x40)return 0;
            return op==0?grant(u16(d+3),u16(d+5),tdma):grant(u16(d+4),u16(d+8),tdma);
        }else if(op==0x02){
            auto f=grant(u16(d+2),u16(d+4),tdma);
            return f?f:grant(u16(d+6),u16(d+8),tdma);
        }
        return 0;
    }
};
}
