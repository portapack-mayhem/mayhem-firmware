#include "p25_tdma_core.hpp"
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
using namespace p25mon;
void rs_encode(uint8_t* v,unsigned n){
 uint8_t g[29]{1};unsigned count=0;
 for(unsigned j=1;j<=28;j++){
  uint8_t z=alpha(j);
  for(int k=count+1;k>=1;k--)g[k]^=gf(g[k-1],z);
  ++count;
 }
 uint8_t tmp[63]{};for(unsigned i=0;i<n-28;i++)tmp[i]=v[i];
 for(unsigned i=0;i<n-28;i++){uint8_t q=tmp[i];for(unsigned j=1;j<=28;j++)tmp[i+j]^=gf(q,g[j]);}
 for(unsigned i=n-28;i<n;i++)v[i]=tmp[i];
 uint8_t s[28];assert(rs_syndrome(v,n,28,s));
}
void acch_encode(const uint8_t* bytes,bool fast,uint8_t* b){
 unsigned n=fast?144:168,off=fast?9:5;
 uint8_t v[63]{};uint16_t crc=0;
 for(unsigned i=0;i<n+12;i++){unsigned bit=i<n?(bytes[i/8]>>(7-i%8))&1:0;crc=(crc<<1)|bit;if(crc&0x1000)crc^=0x1897;}
 crc^=0xfff;
 for(unsigned i=0;i<n+12;i++){unsigned bit=i<n?(bytes[i/8]>>(7-i%8))&1:(crc>>(11-(i-n)))&1;v[off+i/6]=(v[off+i/6]<<1)|bit;}
 rs_encode(v,63);
 unsigned pos=0;auto write=[&](unsigned a,unsigned z){for(unsigned i=a;i<z;i++){b[i]=(v[off+pos/3]>>(4-2*(pos%3)))&3;++pos;}};
 write(11,47);if(fast){write(48,79);write(100,132);}else write(48,132);write(133,169);
}
int main(){
 std::mt19937 r(618);unsigned ncases=0;
 for(unsigned i=0;i<128;i++){assert(isch_decode(isch_code(i))==(int)i);assert(isch_decode(isch_code(i)^1)==(int)i);}
 for(unsigned i=0;i<1000;i++){
  unsigned n=i%2?44:63,e=n==44?0:((i%3)?6:9);
  uint8_t v[63]{},w[63]{};
  for(unsigned j=0;j<n-28;j++)v[j]=r()&63;
  rs_encode(v,n);for(unsigned j=0;j<n;j++)w[j]=v[j];
  for(unsigned j=n-e;j<n;j++)w[j]=0;
  unsigned bad=i%((27-e)/2+1);bool hit[63]{};
  for(unsigned j=0;j<bad;j++){unsigned k=r()%(n-e);while(hit[k])k=(k+1)%(n-e);hit[k]=true;w[k]^=1+r()%63;}
  assert(p2_rs(w,n,e));for(unsigned j=0;j<n;j++)assert(w[j]==v[j]);++ncases;
 }
 uint8_t b[170]{},output[21]{},ptt[21]{};ptt[0]=0x20;ptt[10]=0x80;ptt[16]=0x43;ptt[17]=0x21;
 P2Gate g;
 for(bool fast:{false,true}){
  acch_encode(ptt,fast,b);b[13]^=2;b[53]^=1;
  assert(p2_acch(b,fast,output));assert(g.mac(output,0x4321)==1&&g.clear);
  ptt[10]=0x84;acch_encode(ptt,fast,b);
  assert(p2_acch(b,fast,output));assert(g.mac(output,0x4321)==2&&!g.clear);ptt[10]=0x80;
 }
 P2Detector det;unsigned seen=0;double phi=0;
 auto feed=[&](uint8_t d){const int m[4]={1,3,-1,-3};for(unsigned j=0;j<4;j++){phi+=2*3.141592653589793*750*m[d]/24000;det.push(cos(phi),sin(phi),[&](const P2Burst& burst){assert(burst.index<12);++seen;});}};
 for(unsigned i=0;i<100;i++)feed(r()&3);
 for(unsigned i=0;i<36;i++){
  unsigned k=i%12;uint64_t word=(k&2)?sync2:isch_code(((k/4)<<3)|((k&1)<<5));
  for(int j=38;j>=0;j-=2)feed((word>>j)&3);
  for(unsigned j=20;j<180;j++)feed(r()&3);
 }
 assert(seen>=30);
 uint8_t mask[2160];p2_mask_make((0xbee00ULL<<24)|(0x123<<12)|0x264,mask);
 std::ofstream f("tests/p2_mask.bin",std::ios::binary);f.write((char*)mask,sizeof(mask));
 std::cout<<"ISCH 128 codewords; RS "<<ncases<<" corrected cases; both ACCH layouts + clear/protected MAC gate; synthetic IQ bursts "<<seen<<" PASS\n";
}
