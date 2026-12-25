/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef FREAKIT_REVERB_NETWORK_H
#define FREAKIT_REVERB_NETWORK_H
#include <math.h>
#include <stdint.h>

/* Smoothly reach 10.8 seconds at 90% and 12 at maximum. */
static inline float reverb_seconds(float decay)
{
    if (decay <= .67f) return .25f + 9.f * decay * decay;
    if (decay >= .90f) return 10.8f + 12.f * (decay - .90f);
    const float t = (decay - .67f) / .23f;
    const float start = .25f + 9.f * .67f * .67f;
    return start + (10.8f - start) * t * t * (3.f - 2.f * t)
        + t * (1.f - t) * (2.7738f * (1.f - t) - 2.76f * t);
}

/* Spread each return before it re-enters the matrix. Slow movement of the
   allpass coefficients breaks up fixed room modes without moving a read head. */
static inline float reverb_motion(uint32_t phase)
{
    const uint32_t folded = phase < 0x80000000u ? phase : UINT32_MAX - phase;
    return (float)folded * (.14f / 2147483648.f) - .07f;
}

static inline float reverb_scatter(float in, float delayed, float k, float *write)
{
    const float out = delayed - k * in;
    *write = in + k * out;
    return out;
}

static inline float reverb_damping(float damping)
{
    return .18f + .65f * (1.f - damping) * (1.f - damping);
}

static inline float reverb_feedback(float meanSamples, float rate, float decay)
{
    return powf(.001f, meanSamples / (rate * reverb_seconds(decay)));
}

static inline void reverb_matrix(float filtered[4], const float taps[4], float damping,
                                float feedback, float in, float next[4])
{
    for (unsigned j = 0; j < 4; ++j)
        filtered[j] += damping * (taps[j] - filtered[j]);
    const float a = filtered[0] + filtered[1], b = filtered[0] - filtered[1];
    const float c = filtered[2] + filtered[3], d = filtered[2] - filtered[3];
    next[0] = in + feedback * (a + c);
    next[1] = in + feedback * (b + d);
    next[2] = -in + feedback * (a - c);
    next[3] = -in + feedback * (b - d);
}

static inline float reverb_output(float early, const float taps[4], unsigned right)
{
    const float late = right ? taps[0] + taps[3] + taps[1] - taps[2]
                             : taps[0] + taps[2] - taps[1] - taps[3];
    return .10f * early + .35f * late;
}
#endif
