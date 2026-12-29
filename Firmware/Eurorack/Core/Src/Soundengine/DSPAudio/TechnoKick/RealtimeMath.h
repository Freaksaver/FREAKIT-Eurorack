#pragma once
#include <cmath>

namespace kick::realtime {
// Keep the same transfer functions and double-precision DSP state. The STM32
// uses the single-precision libm entry points for audio-rate transcendentals.
#if defined(__ARM_ARCH_7EM__) || defined(LXR_TK_TEST_MCU_MATH)
using MathInput = float;
#else
using MathInput = double;
#endif

inline double sine(double x) noexcept { return std::sin(MathInput(x)); }
inline double cosine(double x) noexcept { return std::cos(MathInput(x)); }
inline double exponential(double x) noexcept { return std::exp(MathInput(x)); }
inline double exponentialMinusOne(double x) noexcept { return std::expm1(MathInput(x)); }
inline double hyperbolicTangent(double x) noexcept { return std::tanh(MathInput(x)); }
inline double arcTangent(double x) noexcept { return std::atan(MathInput(x)); }
inline double log10(double x) noexcept { return std::log10(MathInput(x)); }
inline double power(double x, double n) noexcept {
    if (n == 1) return x;
    if (n == 2) return x*x;
    return std::pow(MathInput(x), MathInput(n));
}
}
