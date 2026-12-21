#include "p25_tdma_core.hpp"
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
extern "C" {
#include "mbelib.h"
}
using namespace p25mon;
unsigned golay(unsigned x){
 constexpr unsigned g[]={0x63a,0x31d,0x7b4,0x3da,0x1ed,0x6cc,0x366,0x1b3,0x6e3,0x54b,0x49f,0x475};
 unsigned c=x<<11;for(unsigned i=0;i<12;i++)if(x&(2048>>i))c^=g[i];return c;
}
int main(int argc,char**argv){
 std::mt19937 r(194);mbe_parms a,b,c;mbe_initMbeParms(&a,&b,&c);
 std::ofstream f(argv[1],std::ios::binary);double power=0;
 for(unsigned trial=0;trial<100;trial++){
  char bits[49]{};for(auto& bit:bits)bit=r()&1;
  // Keep pitch in valid voice range; mild gain and stable spectral parameters.
  bits[0]=0;bits[1]=1;bits[2]=0;bits[3]=0;
  bits[8]=0;bits[9]=0;bits[10]=1;bits[11]=0;bits[36]=0;
  unsigned u[4]{},n=0;for(unsigned i=0;i<4;i++)for(unsigned j=0;j<(i<2?12u:i==2?11u:14u);j++)u[i]=(u[i]<<1)|bits[n++];
  unsigned code[4]={golay(u[0]),golay(u[1]),u[2],u[3]};code[0]=(code[0]<<1)|(weight(code[0])&1);
  unsigned pr=16*u[0],pn=0;for(unsigned i=0;i<23;i++){pr=(173*pr+13849)&65535;pn=(pn<<1)|(pr>>15);}code[1]^=pn;
  uint8_t d[36]{};for(unsigned i=0;i<72;i++){unsigned k=ambe_map[i];d[i/2]=(d[i/2]<<1)|((code[k/24]>>(k%24))&1);}
  char cw[4][24]{},out[49]{},err[40]{};short audio[160]{};int e=0,e2=0;
  p2_ambe(d,cw);mbe_processAmbe3600x2450Frame(audio,&e,&e2,err,cw,out,&a,&b,&c,1);
  for(unsigned i=0;i<49;i++)assert(out[i]==bits[i]);
  for(auto v:audio)power+=double(v)*v;
  f.write((char*)audio,sizeof(audio));
 }
 assert(power>100000);std::cout<<"100 AMBE words bit-exact, output RMS "<<sqrt(power/16000)<<" PASS\n";
}
