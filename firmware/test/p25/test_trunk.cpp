#include "p25_trunk.hpp"
#include <cassert>
#include <iostream>
using namespace p25mon;
int main(){
 TrunkPlan p;bool td=false;
 // ID 1, 851.00625MHz base, 12.5kHz spacing.
 uint32_t base=851006250/5;uint8_t d[12]={0x3d,0,0x10,0,0,100,uint8_t(base>>24),uint8_t(base>>16),uint8_t(base>>8),uint8_t(base)};
 assert(!p.block(d,td));
 uint8_t g[12]={0,0,0,0x10,20,0x43,0x21};
 assert(p.block(g,td)*5==851256250&&!td);
 g[2]=0x40;assert(!p.block(g,td));g[2]=0;
 uint8_t up[12]={2,0,0x10,20,0x43,0x21};
 assert(p.block(up,td)*5==851256250);
 uint8_t exp[12]={3,0,0,0,0x10,20,0,0,0x43,0x21};
 assert(p.block(exp,td)*5==851256250);
 d[0]=0x33;d[2]=0x13;p.block(d,td);assert(!p.block(g,td)&&td);
 std::cout<<"Bandplan, 3 grant formats, protected grant rejection, TDMA rejection: PASS\n";
}
