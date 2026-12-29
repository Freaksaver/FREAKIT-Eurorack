#pragma once
#include <algorithm>
#include <array>
#include <cmath>
namespace kick {
// Shared phase/pitch clock, evaluated at the existing 4x synthesis rate.
// Polynomial edge corrections band-limit the two discontinuous waveforms.
class Oscillator {
 std::array<double,3> weights{1,0,0},from{1,0,0};int selected=0,remaining=0,length=960;
public:
 template<typename Sample>
 static Sample blep(Sample phase, Sample step) noexcept {
     if (phase < step) {
         const Sample x = phase / step;
         return x + x - x*x - 1;
     }
     if (phase > 1 - step) {
         const Sample x = (phase - 1) / step;
         return x*x + x + x + 1;
     }
     return 0;
 }

 template<typename Sample>
 static Sample saw(Sample phase, Sample step) noexcept {
     return 1 - 2*phase + blep(phase, step);
 }

 template<typename Sample>
 static Sample square(Sample phase, Sample step) noexcept {
     Sample shifted = phase + Sample(.5);
     if (shifted >= 1) shifted -= 1;
     const Sample level = phase < Sample(.5) ? 1 : -1;
     return Sample(.7071067811865475) * (level + blep(phase, step) - blep(shifted, step));
 }
 void prepare(double rate)noexcept{length=std::max(1,int(std::ceil(rate*.005)));reset();}
 void reset()noexcept{weights=from={1,0,0};selected=remaining=0;}
 void setType(int type,bool immediate=false)noexcept{type=std::clamp(type,0,2);if(immediate){selected=type;weights.fill(0);weights[type]=1;from=weights;remaining=0;}else if(type!=selected){from=weights;selected=type;remaining=length;}}
 double next(double phase,double increment,double sine)noexcept{
  if(remaining>0){double x=double(length-remaining+1)/length;x=x*x*(3-2*x);for(int i=0;i<3;++i)weights[i]=std::lerp(from[i],i==selected?1.:0.,x);if(--remaining==0){weights.fill(0);weights[selected]=1;}}
  // Literal original sine expression: no scaling/correction/crossfade at SINE.
  if(weights[0]==1)return sine;
  double p=phase/6.28318530717958647692;if(p>=1)p-=1;double dt=std::clamp(increment,1e-12,.49);
  return weights[0]*sine+weights[1]*saw(p,dt)+weights[2]*square(p,dt);
 }
};
}
