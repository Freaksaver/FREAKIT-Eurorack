#pragma once
#include "Distortion.h"
#include <array>
#include <algorithm>
#include "RealtimeMath.h"
namespace kick {
// Runs inside the existing 4x nonlinear path and FIR decimator. Piecewise
// nonlinearities use first-order antiderivative antialiasing (ADAA).
class DriveTypes {
 double rate=192000,slew=0,dcPole=0,hpPole=0,lpPole=0,hp1=0,hp2=0,lp1=0,lp2=0,hpMix=0,lpMix=0,previous=0,tubeDC=0,postHP1=0,postHP2=0,postBlend=0;
 double dcMemoryKeep=1,paletteMix=0,ironPole=0,ironTopPole=0,ironLow=0,ironTop=0,gritDC=0,crushDC=0;bool modern=false;
 double biasedGainKey=0,biasedZero=0;
 int selected=0;bool hpOn=false,lpOn=false,postRouting=false;
 std::array<double,5> weights{1,0,0,0,0};
 static double hardPrimitive(double x)noexcept{return std::abs(x)<=1?x*x*.5:std::abs(x)-.5;}
 static double foldPrimitive(double x)noexcept{double q=std::fmod(x+1,4);if(q<0)q+=4;return q<=2?q*q*.5-q:3*q-q*q*.5-4;}
 static double fold(double x)noexcept{double q=std::fmod(x+1,4);if(q<0)q+=4;return q<=2?q-1:3-q;}
public:
 void prepare(double sr)noexcept{rate=sr;slew=1-std::exp(-1/(rate*.005));dcPole=std::exp(-6.283185307179586*8/rate);ironPole=std::exp(-6.283185307179586*180/rate);ironTopPole=std::exp(-6.283185307179586*6500/rate);reset();configure(20,20000);}
 void reset()noexcept{hp1=hp2=lp1=lp2=previous=tubeDC=hpMix=lpMix=postHP1=postHP2=postBlend=0;postRouting=false;paletteMix=ironLow=ironTop=gritDC=crushDC=0;modern=false;dcMemoryKeep=1;weights={1,0,0,0,0};selected=0;}
 void setDCMemoryKeep(double keep)noexcept{dcMemoryKeep=std::clamp(keep,0.,1.);}
 void setPalette(bool enabled,bool immediate=false)noexcept{modern=enabled;if(immediate)paletteMix=enabled?1.:0.;}
 void setType(int type,bool immediate=false)noexcept{selected=std::clamp(type,0,4);if(immediate){weights.fill(0);weights[selected]=1;}}
 void setRouting(bool post,bool immediate=false)noexcept{postRouting=post;if(immediate)postBlend=post?1.:0.;}
 void configure(double hp,double lp)noexcept{hpOn=hp>20.001;lpOn=lp<19999;hpPole=std::exp(-6.283185307179586*std::clamp(hp,20.,300.)/rate);lpPole=std::exp(-6.283185307179586*std::clamp(lp,200.,20000.)/rate);}
 double shape(double dry,double gain,bool symmetric)noexcept{
  hp1=hpPole*hp1+(1-hpPole)*dry;double high=dry-hp1;hp2=hpPole*hp2+(1-hpPole)*high;high-=hp2;
  hpMix+=slew*((hpOn?1.:0.)-hpMix);lpMix+=slew*((lpOn?1.:0.)-lpMix);
  postBlend+=slew*((postRouting?1.:0.)-postBlend);double preMix=hpMix*(1-postBlend);
  double input=preMix>1e-12?std::lerp(dry,high,preMix):dry;
  for(int i=0;i<5;++i)weights[i]+=slew*((i==selected?1.:0.)-weights[i]);
  double legacy=0;
  if(weights[0]!=0){
   if(symmetric)legacy=DistortionShape::symmetric(input,gain);
   else{
    if(gain!=biasedGainKey){
     biasedGainKey=gain;
     biasedZero=realtime::hyperbolicTangent(0.08*gain);
    }
    legacy=realtime::hyperbolicTangent((input+0.08)*gain)-biasedZero;
   }
  }
  double u=input*gain,delta=u-previous;
  double hard=weights[2]==0?0:std::abs(delta)>1e-7?(hardPrimitive(u)-hardPrimitive(previous))/delta:std::clamp((u+previous)*.5,-1.,1.);
  double folded=weights[3]==0?0:std::abs(delta)>1e-7?(foldPrimitive(u)-foldPrimitive(previous))/delta:fold((u+previous)*.5);
  if(dcMemoryKeep==0)tubeDC=gritDC=crushDC=0;
  previous=u;double tube=realtime::hyperbolicTangent(u+.35)-realtime::hyperbolicTangent(.35);tubeDC=dcPole*tubeDC+(1-dcPole)*tube;
  double wet=selected==0&&weights[0]==1?legacy:weights[0]*legacy+weights[1]*realtime::hyperbolicTangent(u)+weights[2]*hard+weights[3]*folded+weights[4]*(tube-tubeDC*dcMemoryKeep);
  paletteMix+=slew*((modern?1.:0.)-paletteMix);
  if(paletteMix<=1e-12)return wet;
  // GRIT: yielding, asymmetrical crunch; IRON: cascaded high-gain stages
  // with a tight input and a restrained top; CRUSH: smooth octave fuzz.
  // These voices run at the existing 4x rate, before the existing FIR/output filters.
  const double bend=realtime::hyperbolicTangent(u*.5);
  const double grit=.6366197723675814*realtime::arcTangent(u*.35+.5*bend*bend);
  gritDC=dcPole*gritDC+(1-dcPole)*grit;
  ironLow=ironPole*ironLow+(1-ironPole)*input;
  const double stage=realtime::hyperbolicTangent((input-.65*ironLow)*gain*2.4);
  const double metal=.82*realtime::hyperbolicTangent(2.8*(stage-.18*stage*stage*stage))+.18*realtime::hyperbolicTangent(u*.8);
  ironTop=ironTopPole*ironTop+(1-ironTopPole)*metal;
  const double fuzz=.78*realtime::hyperbolicTangent(1.7*(std::sqrt(u*u+.01)-.1))+.22*realtime::hyperbolicTangent(u*.7);
  crushDC=dcPole*crushDC+(1-dcPole)*fuzz;
  if((selected==0&&weights[0]==1)||(selected==4&&weights[4]==1))return wet;
  const double updated=weights[0]*legacy+weights[1]*(grit-gritDC*dcMemoryKeep)+weights[2]*ironTop+weights[3]*(fuzz-crushDC*dcMemoryKeep)+weights[4]*(tube-tubeDC*dcMemoryKeep);
  return std::lerp(wet,updated,paletteMix);
 }
 double filter(double wet)noexcept{
  postHP1=hpPole*postHP1+(1-hpPole)*wet;double postHigh=wet-postHP1;postHP2=hpPole*postHP2+(1-hpPole)*postHigh;postHigh-=postHP2;
  if(postBlend*hpMix>1e-12)wet=std::lerp(wet,postHigh,postBlend*hpMix);
  lp1=lpPole*lp1+(1-lpPole)*wet;lp2=lpPole*lp2+(1-lpPole)*lp1;
  return lpOn||lpMix>1e-12?std::lerp(wet,lp2,lpMix):wet;
 }
 double next(double dry,double gain,bool symmetric)noexcept{return filter(shape(dry,gain,symmetric));}
};
}
