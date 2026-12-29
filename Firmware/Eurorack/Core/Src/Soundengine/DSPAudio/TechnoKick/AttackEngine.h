#pragma once
#include <algorithm>
#include "RealtimeMath.h"
namespace kick {
// Original procedural sources, evaluated at the engine's 4x rate before its FIR.
// Character is latched per note: changing the selector cannot jump oscillator phase.
class AttackEngine {
 double rate=192000,phase=0,phase2=0,n1=0,n2=0,n3=0,low=0,pole=0,hp=0,balance=1,pitch=0,tuning=1;int type=1;
public:
 void prepare(double r) noexcept {rate=r;reset(1);}
 void reset(int character,double semitones=0) noexcept {
  type=std::clamp(character,0,4);phase=phase2=n1=n2=n3=low=0;
  // Equal-energy calibration of isolated 50 ms transients; compensate rate
  // dependence of the existing noise filters without altering NOISE itself.
  constexpr double gains[]{1.2536,1.9090,4.4308,14.0948,1.0};
  constexpr double db44[]{.54920,.55975,1.30383,-.03080,0};
  constexpr double db96[]{-3.57749,-3.17972,-4.17504,-3.08554,0};
  const double delta=rate<192000?db44[type]*std::clamp((192000-rate)/15600.,0.,1.):db96[type]*std::clamp((rate-192000)/192000.,0.,1.);
  balance=gains[type]*std::pow(10.,delta/20.);
  pitch=1000;setPitch(semitones);
 }
 void setPitch(double semitones) noexcept {
  semitones=std::clamp(semitones,-24.,24.);if(semitones==pitch)return;pitch=semitones;
  tuning=semitones==0?1:std::exp2(semitones/12);
  constexpr double cuts[]{1800,3400,5800,8000,6500},lows[]{80,180,650,2000,450};
  // Exact original coefficient path at zero; noise types transpose their bands.
  if(semitones==0){pole=std::exp(-6.283185307179586*cuts[type]/rate);hp=std::exp(-6.283185307179586*lows[type]/rate);}
  else{pole=std::exp(-6.283185307179586*std::min(cuts[type]*tuning,rate*.45)/rate);hp=std::exp(-6.283185307179586*std::min(lows[type]*tuning,rate*.45)/rate);}
 }
 double next(double t,double noise,double amount) noexcept {
  if(t>.055)return 0;
  n1=pole*n1+(1-pole)*noise;n2=pole*n2+(1-pole)*n1;n3=pole*n3+(1-pole)*n2;low=hp*low+(1-hp)*n3;
  constexpr double rises[]{.001,.00035,.0002,.00012,.0005};
  const double rise=-realtime::exponentialMinusOne(-t/rises[type]);
  double source=0;
  if(type==0){phase+=6.283185307179586*((90+130*realtime::exponential(-t/.004))*tuning)/rate;source=.8*realtime::sine(phase)*rise*rise*realtime::exponential(-t/.007);}
  if(type==1){phase+=6.283185307179586*((230+850*realtime::exponential(-t/.0018))*tuning)/rate;source=(.65*realtime::sine(phase)+2*(n3-low))*rise*rise*realtime::exponential(-t/.0035);}
  if(type==2){phase+=6.283185307179586*((1100+2100*realtime::exponential(-t/.0008))*tuning)/rate;source=(.45*realtime::sine(phase)+3*(n3-low))*rise*realtime::exponential(-t/.0015);}
  if(type==3){phase+=6.283185307179586*(5200*tuning)/rate;phase2+=6.283185307179586*(7100*tuning)/rate;source=(.32*realtime::sine(phase)+.2*realtime::sine(phase2)+2*(n3-low))*rise*rise*realtime::exponential(-t/.00065);}
  if(type==4){const double texture=realtime::exponential(-t/.005)+.6*realtime::exponential(-realtime::power((t-.004)/.0015,2));source=4*(n3-low)*rise*rise*texture;}
  return amount*.009*(type==4?source:source*balance);
 }
};
}
