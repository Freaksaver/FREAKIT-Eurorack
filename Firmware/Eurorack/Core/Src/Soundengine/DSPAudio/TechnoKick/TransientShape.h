#pragma once
#include <algorithm>
#include <cmath>
namespace kick {
// Gain shaping of the existing 15 ms transient window; no new sound source.
struct TransientShape {
 static double boost(double percent, bool extended) noexcept {
  const double x=std::clamp(percent*.01,-1.,1.);
  return extended&&x>0?std::expm1(std::log(9.)*x*x):x;
 }
 static float fromLegacy(float percent) noexcept {
  return percent>0?float(100*std::sqrt(std::log1p(std::clamp(double(percent)*.01,0.,1.))/std::log(9.))):percent;
 }
};
}
