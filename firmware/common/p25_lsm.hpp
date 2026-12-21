// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <math.h>
namespace p25mon {
// 24 ksps, 4800 baud. Symmetric 31-tap root-raised-cosine matched filter,
// beta=.2. Separate fractionally-spaced complex blind CMA equalizers for
// the five candidate integer sampling phases; differential detection removes
// their arbitrary constant output phase. No external library or training signal.
struct LsmEqualizer {
    static constexpr unsigned nt=9;
    struct C {float r=0,i=0;};
    C hist[32]{},a[32]{},w[5][nt]{};
    unsigned h=0,k=0,phase=0,warm=0;
    float power=0;
    LsmEqualizer(){reset();}
    void reset(){
        for(auto& v:hist)v={};
        for(auto& v:a)v={};
        for(auto& p:w){for(auto& z:p)z={};p[4].r=1;}
        h=k=phase=warm=0;power=0;
    }
    C push(float r,float i){
        constexpr float t[16]={0.205098909f,0.190073714f,0.149035044f,0.092775956f,0.035369598f,-0.010218734f,-0.035894338f,-0.040322881f,-0.028439298f,-0.008956109f,0.009059729f,0.019234688f,0.019527438f,0.012062054f,0.001481337f,-0.007337651f};
        h=(h+1)&31;hist[h]={r,i};C u{};
        auto b=hist[(h-15)&31];u={b.r*t[0],b.i*t[0]};
        for(unsigned j=1;j<=15;j++){auto l=hist[(h-15-j)&31],m=hist[(h-15+j)&31];u.r+=(l.r+m.r)*t[j];u.i+=(l.i+m.i)*t[j];}
        // Slow receive gain estimate; initialization is faster than steady state.
        float p=u.r*u.r+u.i*u.i;
        power+=(p-power)*(warm<200?0.04f:0.004f);
        if(warm<1000)++warm;
        float g=power>1e-12f?1.0f/sqrtf(power):0.0f;
        k=(k+1)&31;a[k]={u.r*g,u.i*g};
        C y{};float norm=0.5f;
        auto& q=w[phase];phase=(phase+1)%5;
        for(unsigned j=0;j<nt;j++){auto v=a[(k-2*j)&31];y.r+=q[j].r*v.r-q[j].i*v.i;y.i+=q[j].r*v.i+q[j].i*v.r;norm+=v.r*v.r+v.i*v.i;}
        // Bounded, normalized CMA gradient. Freeze near signal absence.
        if(warm>32&&power>1e-10f){
            float e=1.0f-(y.r*y.r+y.i*y.i);
            if(e>1)e=1;if(e<-2)e=-2;
            float mu=.095f*e/norm;
            float er=mu*y.r,ei=mu*y.i;
            for(unsigned j=0;j<nt;j++){auto v=a[(k-2*j)&31];q[j].r+=er*v.r+ei*v.i;q[j].i+=ei*v.r-er*v.i;}
        }
        return y;
    }
};
}
