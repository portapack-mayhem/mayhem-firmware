#include "p25_group_filter.hpp"
#include "p25_trunk.hpp"
#include "p25_tdma_plan.hpp"
#include <cassert>
#include <iostream>
int main() {
    using namespace p25mon;
    for(unsigned i=1;i<=65535;i++) assert(group_allowed(i,0));
    assert(!group_allowed(0,0));
    uint32_t filter=1234u|(65535u<<16);
    assert(group_allowed(1234,filter)&&group_allowed(65535,filter));
    assert(!group_allowed(4321,filter)&&!group_allowed(0,filter));
    assert(group_allowed(1234,1234u)&&!group_allowed(4321,1234u));
    assert(group_allowed(1234,1234u<<16)&&!group_allowed(4321,1234u<<16));
    bool tdma=false;TrunkPlan plan; plan.scope=filter;
    plan.bands[1]={170200000,2500,1};
    assert(plan.grant(0x1001,1234,tdma)==170202500);
    assert(plan.grant(0x1001,65535,tdma)==170202500);
    assert(!plan.grant(0x1001,4321,tdma));
    P2Plan p; p.scope=filter; p.network=1; p.bands[1]={170200000,2500,2};
    assert(p.grant(0x1002,1234)==170202500&&p.slot==0);
    assert(p.grant(0x1003,65535)==170202500&&p.slot==1);
    assert(!p.grant(0x1002,4321));
    std::cout<<"All 65535 TGIDs, dual filter, FDMA and TDMA grant selection PASS\n";
}
