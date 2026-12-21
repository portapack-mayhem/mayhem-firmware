#include "p25_tdma_plan.hpp"
#include <cassert>
#include <iostream>
using namespace p25mon;
int main(){
 P2Plan p; p.scope=0;
 // NSB: WACN bee00, SYS 123, NAC 264.
 uint8_t n[10]={0x3b,0,0,0xbe,0xe0,0x01,0x23,0,0,0};
 assert(!p.block(n,0x264)); assert(p.network==((0xbee00ULL<<24)|(0x123<<12)|0x264));
 const unsigned b=851000000/5;
 uint8_t id[10]={0x33,0,0x13,0,0,100,uint8_t(b>>24),uint8_t(b>>16),uint8_t(b>>8),uint8_t(b)};
 p.block(id,0x264);assert(p.bands[1].slots==2&&p.bands[1].step==2500);
 // 2 slot IDs on same RF channel, different time slots.
 uint8_t g[10]={0,0,0,0x10,0x40,0x43,0x21,0,0,0};
 p.scope=0x4321;
 assert(p.block(g,0x264)==(851000000+32*12500)/5 && p.slot==0&&p.tg==0x4321);
 g[4]++;assert(p.block(g,0x264)==(851000000+32*12500)/5&&p.slot==1);
 g[2]=0x40;assert(!p.block(g,0x264));g[2]=0;
 assert(!p.block(g,0x265));
 std::cout<<"Phase II network/identifier/grant, slot, protected rejection and NAC mismatch PASS\n";
}
