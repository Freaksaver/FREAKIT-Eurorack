#pragma once
#include <algorithm>
#include <cmath>
namespace kick {
class DriveMix {
 double dryPower=0,wetPower=0,gain=1,pole=0,slow=0;
public:
 void prepare(double rate) noexcept {pole=std::exp(-1/(rate*.001));slow=std::exp(-1/(rate*.0005));reset(1);}
 void reset(double distortionGain) noexcept {dryPower=wetPower=0;gain=1/distortionGain;}
 double compensate(double dry,double wet) noexcept {
  dryPower=pole*dryPower+(1-pole)*dry*dry;wetPower=pole*wetPower+(1-pole)*wet*wet;
  const double match=std::min(1.,std::sqrt((dryPower+1e-16)/(wetPower+1e-16)));
  gain=slow*gain+(1-slow)*match;
  return wet*std::min(gain,match);
 }
 double next(double dry,double wet,double mix) noexcept {double compensated=compensate(dry,wet);return mix<=0?dry:std::lerp(dry,compensated,mix);}
};
}
