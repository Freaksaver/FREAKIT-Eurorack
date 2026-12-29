#pragma once
#include "RealtimeMath.h"
namespace kick {
struct DistortionShape {
 // Original biased transfer. Subtracting f(0) ensures silence maps to silence;
 // it does not remove the unequal positive/negative headroom or signal DC.
 static double legacy(double x,double gain) noexcept {return realtime::hyperbolicTangent((x+0.08)*gain)-realtime::hyperbolicTangent(0.08*gain);}
 // Odd symmetry: f(-x)=-f(x), f(0)=0, and equal limiting thresholds.
 // Gain compensation remains in the existing parallel DRIVE mixer.
 static double symmetric(double x,double gain) noexcept {return realtime::hyperbolicTangent(x*gain);}
 static double process(double x,double gain,bool balanced) noexcept {return balanced?symmetric(x,gain):legacy(x,gain);}
};
}
