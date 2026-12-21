#include "p25_monitor_core.hpp"
#include <cassert>
#include <random>
#include <vector>
#include <iostream>
using namespace p25mon;
int main(){
  unsigned corrected=0, blocks=0, frames=0;
  for(int d=0;d<65536;d+=16){
    const uint16_t v=d|7;
    uint64_t c=encode_nid(v);
    uint16_t out;uint8_t e;
    assert(nid(c,out,e)&&out==v&&e==0);
    for(unsigned i=0;i<64;++i){
      assert(nid(c^(1ULL<<i),out,e)&&out==v&&e==1);++corrected;
      unsigned j=(i+17)%64;
      assert(nid(c^(1ULL<<i)^(1ULL<<j),out,e)&&out==v&&e==2);++corrected;
    }
  }
  std::mt19937 rng(42025);
  for(unsigned trial=0;trial<1000;++trial){
    uint8_t data[12]{},out[12]{},d[98]{},metric;
    for(unsigned i=0;i<10;++i)data[i]=rng()&255;
    data[0]|=128;
    auto c=crc(data,12); data[10]=c>>8;data[11]=c;
    assert(crc(data,12)==0);
    unsigned p=0;
    for(unsigned i=0;i<49;++i){
      unsigned q=i<48?(data[i/4]>>(6-2*(i%4)))&3:0;
      auto cw=trellis[p][q];auto j=interleave(i)*2;
      d[j]=cw>>2;d[j+1]=cw&3;p=q;
    }
    assert(tsbk(d,out,metric)&&metric==0);
    for(unsigned i=0;i<12;++i)assert(out[i]==data[i]);
    d[rng()%98]^=1;
    assert(tsbk(d,out,metric)&&metric==1);++blocks;
    Lane lane;
    unsigned pos=0,seen=0;
    uint8_t inv=trial%2?2:0;
    auto accept=[&](uint8_t v){
      if(pos==35){lane.push(1);pos=0;}
      ++pos;
      auto e=lane.push(v^inv);
      if(e.kind==Event::NID){assert((e.value&65535)==0x2647);++seen;}
      if(e.kind==Event::TSBK){assert((e.value&63)==(data[0]&63));++seen;}
    };
    for(int i=46;i>=0;i-=2)accept((sync1>>i)&3);
    for(int i=62;i>=0;i-=2)accept((encode_nid(0x2647)>>i)&3);
    for(auto v:d)accept(v);
    assert(seen==2);++frames;
  }
  Lane noise;
  for(unsigned i=0;i<1000000;++i)assert(noise.push(rng()&3).kind==Event::None);
  std::cout<<"NID corrected cases: "<<corrected<<"\nTSBK single-bit correction: "<<blocks<<"\nComplete synthetic frames: "<<frames<<"\nRandom dibits no events: 1000000\n";
}
