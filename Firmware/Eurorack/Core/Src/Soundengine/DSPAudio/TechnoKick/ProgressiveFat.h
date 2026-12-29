#pragma once
#include <algorithm>
#include "RealtimeMath.h"
namespace kick {
// Per-kick dynamics at the existing 4x rate. No lookahead or extra latency.
// Separate from FatProcessor so old saved states retain their original sound.
class ProgressiveFat {
 struct Shape {
  double thresholdScale, compression, ceilingScale, roundingMix;
 };
 double rate=192000,envelope=0,reference=0,gain=1,makeup=1,dryEnergy=0,wetEnergy=0;
 double attackPole=0,releasePole=0,gainPole=0,makeupPole=0,energyPole=0;
 Shape latchedShape{};
 static double ramp(double x){x=std::clamp(x,0.,1.);return x*x*(3-2*x);}
 static Shape shape(double amount) noexcept {
  const double p=std::clamp(amount*.01,0.,1.),a=realtime::power(p,.75);
  const double limiting=ramp((p-.35)/.45),clipping=ramp((p-.55)/.45);
  const double ratio=1+19*a*a;
  return {.80-.58*a,1-1/ratio,.8-.45*limiting-.20*clipping,.45*limiting+.55*clipping};
 }
 template<bool latched>
 static double desiredGain(double level,double compression) noexcept {
  if constexpr (latched) {
   // The knee is ±3 dB. Below it gain is unity. Above it the logarithm
   // and conversion back to linear gain combine into a single power.
   if(level<=0.7079457843841379)return 1;
   if(level>=1.4125375446227544)return realtime::power(level,-compression);
  }
  const double over=20*realtime::log10(std::max(1e-9,level));
  const double knee=over<=-3?0:over>=3?over:realtime::power(over+3,2)/12;
  if constexpr (latched)
   return realtime::exponential(-knee*compression*(2.302585092994046/20));
  return realtime::power(10.,-knee*compression/20);
 }
public:
 void prepare(double sr){rate=sr;attackPole=std::exp(-1/(sr*.004));releasePole=std::exp(-1/(sr*.065));gainPole=std::exp(-1/(sr*.002));makeupPole=std::exp(-1/(sr*.035));energyPole=std::exp(-1/(sr*.040));reset();}
 void reset(){envelope=reference=dryEnergy=wetEnergy=0;gain=makeup=1;}
 void latchAmount(double amount) noexcept {latchedShape=shape(amount);}
 template<bool latched>
 double next(double x,double amount,double time)noexcept{
  if(amount<=0)return x;
  const Shape coefficients=latched?latchedShape:shape(amount);
  // Capture a stable per-note reference; no moving peak target in the tail.
  if(time<.020)reference=std::max(reference,std::abs(x));
  const double pole=std::abs(x)>envelope?attackPole:releasePole;
  envelope=pole*envelope+(1-pole)*std::abs(x);
  const double threshold=std::max(1e-7,reference*coefficients.thresholdScale);
  const double desired=desiredGain<latched>(envelope/threshold,coefficients.compression);
  gain=gainPole*gain+(1-gainPole)*desired;
  double wet=x*gain;
  // Shared smooth limiter/rounded clipping transfer: flat bounded peaks at high FAT.
  if (!latched || coefficients.roundingMix>0) {
   const double ceiling=std::max(1e-7,reference*coefficients.ceilingScale);
   const double u=wet/ceiling;
   const double rounded=ceiling*(std::abs(u)<1?u-u*u*u/3:std::copysign(2./3,u));
   wet=std::lerp(wet,rounded,coefficients.roundingMix);
  }
  // 40 ms short-term kick energy; 35 ms makeup slew avoids cycle-rate pumping.
  // Track through the decay so early reduction cannot boost a long quiet tail.
  dryEnergy=energyPole*dryEnergy+(1-energyPole)*x*x;
  wetEnergy=energyPole*wetEnergy+(1-energyPole)*wet*wet;
  const double target=std::clamp(std::sqrt((dryEnergy+1e-12)/(wetEnergy+1e-12)),.7,6.);
  makeup=makeupPole*makeup+(1-makeupPole)*target;
  wet*=makeup;
  // Preserve the first 6 ms exactly; smoothly enter dynamics over 12 ms.
  return std::lerp(x,wet,ramp((time-.006)/.012));
 }
};
}
