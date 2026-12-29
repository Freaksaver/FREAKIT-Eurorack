#pragma once
#include <algorithm>
#include "RealtimeMath.h"
namespace kick {
// Shared synthesis/visualization model. Existing saved curves remain literal
// until the new tail response is explicitly enabled by editing AMP CURVE.
struct AmpEnvelope {
 static double smooth(double x)noexcept{x=std::clamp(x,0.,1.);return x*x*x*(10+x*(-15+6*x));}
 // Fixed total duration. The two halves meet at the existing default curve1,
 // without changing the saved .5--2 range or its host normalization.
 static double durationValue(double seconds,double decayMs,double curve)noexcept{
  const double end=decayMs*.001;if(seconds<=0||seconds>=end)return 0;
  const double x=seconds/end,natural=realtime::exponential(-6.907755278982137*x);
  const double shape=curve==1 ? natural : curve<1
   ?std::lerp(natural,.92*realtime::exponential(-18*x)+.08*realtime::exponential(-2.8*x),smooth((1-curve)*2))
   :std::lerp(natural,smooth((1-x)/.22),smooth(curve-1));
  // Keep the original body entrance. A C2 fade reaches exact zero at DECAY,
  // including the held-body extreme; no hard gate or abrupt end slope.
  const double fade=std::clamp(end*.025,.003,.012);
  return shape*(-realtime::exponentialMinusOne(-seconds/.00065))*smooth((end-seconds)/fade);
 }
 // Zero retains the literal legacy envelope. Stretch only its trailing
 // segment, preserving its curve and a continuous transition out of zero.
 static double releaseSeconds(double ms)noexcept{return ms<=0?0:ms*.001;}
 static double extendedValue(double t,double decay,double curve,bool reference,double refined,double morph,double releaseMs)noexcept{
  if(releaseMs<=0)return value(t,decay,curve,reference,refined,morph);
  const double end=refined>=.99999&&morph<=0?endSeconds(decay,curve):decay*.001;
  const double tail=std::min(end*.22,.080),start=end-tail,r=releaseSeconds(releaseMs);
  if(t<=start)return value(t,decay,curve,reference,refined,morph);
  if(t>=end+r)return refined>=.99999||morph>=.99999?0:value(t-r,decay,curve,reference,refined,morph);
  // Ease the source clock from normal speed into the slower tail. It stays
  // monotonic, and reaches the original endpoint exactly r seconds later.
  const double ease=std::min(.005,tail*.1);
  const double speed=(tail-ease*.5)/(tail+r-ease*.5),elapsed=t-start;
  const double source=elapsed<ease?elapsed-(1-speed)*elapsed*elapsed/(2*ease)
                                  :speed*elapsed+(1-speed)*ease*.5;
  return value(start+source,decay,curve,reference,refined,morph);
 }
 static double amount(double curve) noexcept{return std::clamp((curve-.5)/1.5,0.,1.);}
 static double endSeconds(double decayMs,double curve,bool durationMorph=false) noexcept{
  if(durationMorph)return decayMs*.001;
  double upper=std::clamp((amount(curve)-.5)*2,0.,1.);upper=upper*upper*(3-2*upper);
  return decayMs*.001*(1-.70*upper);
 }
 static double value(double seconds,double decayMs,double curve,bool reference,double refined,double durationMorph=0) noexcept{
  if(durationMorph>=.99999)return durationValue(seconds,decayMs,curve);
  if(durationMorph>0)return std::lerp(value(seconds,decayMs,curve,reference,refined),durationValue(seconds,decayMs,curve),std::clamp(durationMorph,0.,1.));
  if(!refined)return realtime::exponential(-6.907755*realtime::power(seconds/(decayMs*.001),curve*(reference?2.:1.)))*(-realtime::exponentialMinusOne(-seconds/.00065));
  if(refined<.99999){double old=value(seconds,decayMs,curve,reference,0);return std::lerp(old,value(seconds,decayMs,curve,reference,1),std::clamp(refined,0.,1.));}
  const double end=endSeconds(decayMs,curve);if(seconds<=0||seconds>=end)return 0;
  const double fade=std::min(end*.25,std::clamp(decayMs*.000025,.003,.012));
  double release=std::clamp((end-seconds)/fade,0.,1.);release=release*release*(3-2*release);
  return realtime::exponential(-(4+2*amount(curve))*seconds/end)*(-realtime::exponentialMinusOne(-seconds/.00065))*release;
 }
};
}
