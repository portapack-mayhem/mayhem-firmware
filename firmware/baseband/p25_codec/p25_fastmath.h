#pragma once
// Compact polynomial cosine with range reduction; abs error < 0.0009
// in the reduced domain. Audio-quality tradeoff versus libm cosf.
static inline float p25_cos(float x) {
  float t=x*0.159154943091895f;
  t-=(int)t;
  if(t<0)t=-t;
  if(t>0.5f)t=1-t;
  float sign=1.0f;
  if(t>0.25f){t=0.5f-t; sign=-1.0f;}
  x=t*6.283185307179586f;
  float z=x*x;
  return sign*(1.0f+z*(-0.5f+z*(0.0416666667f+z*(-0.0013888889f+z*0.0000248016f))));
}
#define cosf p25_cos
// exp2 polynomial over [0,1], exact at integer inputs, ~0.01% error.
static inline float p25_exp2(float x) {
    if(x<-100.0f)return 0.0f;
    if(x>30.0f)x=30.0f;
    int n=(int)x;if((float)n>x)--n;
    float t=x-n;
    union {unsigned u;float f;} scale;
    scale.u=(unsigned)(n+127)<<23;
    return scale.f*(1.0f+t*(0.69314718f+t*(0.24022651f+t*(0.05550411f+t*(0.00961813f+t*0.00150455f)))));
}
static inline float p25_root4(float x){return x>0.0f?sqrtf(sqrtf(x)):0.0f;}
