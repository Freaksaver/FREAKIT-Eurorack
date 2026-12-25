/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/Ducking.h"
#include "Performance/DuckKit.h"
#include "Soundengine/config.h"
#include "Soundengine/FxBus.h"
#include "Soundengine/DSPAudio/mixer.h"
#include "LxrHostState.h"
#ifdef LXR_MAC_RETURN_MIXER
#include "DawOutput.h"
#endif
#include <math.h>

enum { EDGE_SAMPLES = 32 };

typedef struct {
    unsigned pending, resetRequested, cvHigh;
    unsigned clock, lastHit, hasLastHit, consistent, estimatedPeriod;
    float candidate, period, externalBpm;
    unsigned source, mode, mask;
    float age, duration, attackStart, lastEnvelope, modulation, offset;
    float envelope[OUTPUT_DMA_SIZE], depth[DUCK_TARGET_COUNT];
} DuckState;

#ifdef LXR_HOST_INSTANCES
LXR_HOST_STATE(DuckState, Duck, {0})
#else
static DuckState duck;
static inline DuckState *hostState(void) { return &duck; }
#endif

void duck_reset(void)
{
    DuckState *s = hostState();
    __atomic_store_n(&s->pending, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s->resetRequested, 1, __ATOMIC_RELEASE);
}

void duck_tempo(float bpm)
{
    hostState()->externalBpm = isfinite(bpm) && bpm > 0.f ? bpm : 0.f;
}

float duck_tempo_bpm(const uint8_t *kit)
{
    const float external = hostState()->externalBpm;
    return external > 0.f ? external : duck_kit_bpm(kit);
}

uint32_t duck_chopper_clock(const uint8_t *kit, float *bpm)
{
    const DuckState *s = hostState();
    *bpm = duck_tempo_bpm(kit);
    if (!s->source || !s->hasLastHit) return UINT32_MAX;
    if (!s->mode && !s->externalBpm && s->period > 0.f) {
        const float estimate = REAL_FS * 60.f / s->period;
        if (estimate >= 30.f && estimate <= 300.f) *bpm = estimate;
    }
    return s->clock - OUTPUT_DMA_SIZE - s->lastHit;
}

unsigned duck_estimated_bpm(void)
{
    const unsigned period = __atomic_load_n(&hostState()->estimatedPeriod, __ATOMIC_RELAXED);
    return period ? (unsigned)(REAL_FS * 60.f / period + .5f) : 0;
}

void duck_trigger(unsigned trigger)
{
    if (trigger < 7)
        __atomic_fetch_or(&hostState()->pending, 1u << trigger, __ATOMIC_RELAXED);
}

void duck_cv(unsigned input, float value)
{
    if (input >= 5) return;
    DuckState *s = hostState();
    const unsigned bit = 1u << input;
    if (value >= .30f && !(s->cvHigh & bit)) {
        s->cvHigh |= bit;
        __atomic_fetch_or(&s->pending, bit << 7, __ATOMIC_RELAXED);
    } else if (value <= .15f) {
        s->cvHigh &= ~bit;
    }
}

static int similar(float a, float b)
{
    return fabsf(a - b) <= b * .10f + OUTPUT_DMA_SIZE;
}

static void observe(DuckState *s)
{
    if (s->hasLastHit) {
        const float delta = (float)(s->clock - s->lastHit);
        if (delta < 2 * OUTPUT_DMA_SIZE || delta > REAL_FS * 10.f) {
            s->consistent = 0;
        } else if (s->period > 0.f && similar(delta, s->period)) {
            s->period += (delta - s->period) * .25f;
            s->consistent = 0;
        } else {
            if (s->consistent && similar(delta, s->candidate)) {
                s->candidate += (delta - s->candidate) * .5f;
                if (s->consistent < 3) ++s->consistent;
            } else {
                s->candidate = delta;
                s->consistent = 1;
            }
            if (!s->period && s->consistent >= 2) s->period = s->candidate;
            else if (s->period && s->consistent >= 3)
                s->period += (s->candidate - s->period) * .5f;
        }
    }
    __atomic_store_n(&s->estimatedPeriod, (unsigned)(s->period + .5f), __ATOMIC_RELAXED);
    s->lastHit = s->clock;
    s->hasLastHit = 1;
}

float duck_modulation(void)
{
    return hostState()->modulation;
}

typedef struct {
    float midpoint, earlySlope, lateSlope;
} DuckCurve;

static inline DuckCurve duck_curve(float duration, float slope, float offset)
{
    const float half = .5f * duration;
    if (offset == 0.f) return (DuckCurve){half, slope, slope};
    /* Warp time on each side so both endpoints stay fixed. */
    const float pivot = half + duration * offset;
    const float scale = half * slope;
    return (DuckCurve){pivot, scale / pivot, scale / (duration - pivot)};
}

static inline float duck_curve_value(DuckCurve curve, float age)
{
    const float slope = age < curve.midpoint ? curve.earlySlope : curve.lateSlope;
    return fminf(1.f, fmaxf(0.f, .5f + (curve.midpoint - age) * slope));
}

void duck_prepare(const uint8_t *kit)
{
    DuckState *s = hostState();
    const unsigned source = duck_kit_source(kit);
    const unsigned mode = duck_kit_mode(kit);
    if (__atomic_exchange_n(&s->resetRequested, 0, __ATOMIC_ACQUIRE) ||
        source != s->source || mode != s->mode) {
        s->source = source;
        s->mode = mode;
        s->hasLastHit = s->consistent = 0;
        s->period = s->duration = s->age = s->lastEnvelope = 0.f;
        __atomic_store_n(&s->estimatedPeriod, 0, __ATOMIC_RELAXED);
    }
    const float requestedOffset = duck_kit_offset(kit) * (.25f / DUCK_OFFSET_MAX);
    const unsigned events = __atomic_exchange_n(&s->pending, 0, __ATOMIC_RELAXED);
    s->age += OUTPUT_DMA_SIZE;
    if (s->age >= s->duration) s->offset = requestedOffset;
    if (source && (events & (1u << (source - 1)))) {
        if (!mode) observe(s);
        else {
            // In BPM mode the edge supplies phase only. Keep the tempo manual.
            s->lastHit = s->clock;
            s->hasLastHit = 1;
        }
        const float bpm = s->externalBpm > 0.f ? s->externalBpm : duck_kit_bpm(kit);
        const float duration = mode ? REAL_FS * 60.f / bpm : s->period;
        if (duration > 0.f) {
            s->duration = duration;
            s->age = 0.f;
            s->attackStart = s->lastEnvelope;
        }
    }
    s->clock += OUTPUT_DMA_SIZE;
    s->mask = 0;
    if (s->age >= s->duration) {
        s->age = s->duration;
        s->modulation = s->lastEnvelope = 0.f;
        return;
    }
    const float width = fmaxf(EDGE_SAMPLES, s->duration * (100u - duck_kit_shape(kit)) * .01f);
    const float slope = 1.f / width;
    const float prior = s->offset;
    const float delta = requestedOffset - prior;
    s->offset = fabsf(delta) < .000125f ? requestedOffset : prior + .125f * delta;
    const DuckCurve before = duck_curve(s->duration, slope, prior);
    const DuckCurve after = duck_curve(s->duration, slope, s->offset);
    const int moving = prior != s->offset;
    for (unsigned i = 0; i < OUTPUT_DMA_SIZE; ++i) {
        const float age = s->age + i;
        float value = duck_curve_value(before, age);
        if (moving) {
            /* Blend the two curves across this block without resetting phase. */
            const float blend = (i + 1) * (1.f / OUTPUT_DMA_SIZE);
            value += blend * (duck_curve_value(after, age) - value);
        }
        // Smooth both the initial drop and its join with an already rising saw.
        if (age < EDGE_SAMPLES)
            value = s->attackStart + (1.f - s->attackStart) * (age / EDGE_SAMPLES);
        else if (age < 2 * EDGE_SAMPLES)
            value = 1.f + (value - 1.f) * ((age - EDGE_SAMPLES) / EDGE_SAMPLES);
        s->envelope[i] = age < s->duration ? value : 0.f;
    }
    s->lastEnvelope = s->envelope[OUTPUT_DMA_SIZE - 1];
    // The existing matrix updates once per block. Sample its center at the shared phase.
    s->modulation = s->envelope[OUTPUT_DMA_SIZE / 2];
#if defined(FREAKIT_SAFE) && FREAKIT_SAFE < 3
    const unsigned masterDepth = 0;
#else
    const unsigned masterDepth = duck_kit_master_depth(kit);
#endif
    const unsigned excluded = masterDepth ? duck_kit_exclude(kit) : 0;
    for (unsigned i = 0; i < DUCK_TARGET_COUNT; ++i) {
        unsigned depth = duck_kit_depth(kit, i);
        if (i + 1 != excluded && depth < masterDepth) {
            unsigned route = FxKit_sourceRoute(kit, i);
            if (route >= 6 && route <= 8) route = FxKit_sourceRoute(kit, route);
            if (route == MIXER_ROUTING_DAC1_STEREO
#ifdef LXR_MAC_RETURN_MIXER
                && !LxrDaw_directStem(i)
#endif
            ) depth = masterDepth;
        }
        s->depth[i] = depth * .01f;
        if (depth) s->mask |= 1u << i;
    }
}

int duck_active(unsigned target)
{
    return (hostState()->mask >> target) & 1u;
}

void duck_apply(unsigned target, int16_t *samples, unsigned frames, unsigned stride, unsigned channels)
{
    const DuckState *s = hostState();
    const float depth = s->depth[target];
#ifdef FREAKIT_EURO_STANDARD
    /* Both hot paths use contiguous frames. The return shares its gain
       between left and right, and neither path needs an inner loop. */
    if (stride == 1 && channels == 1) {
        for (unsigned i = 0; i < frames; ++i)
            samples[i] = (int16_t)(samples[i] * (1.f - depth * s->envelope[i]));
        return;
    }
    if (stride == 2 && channels == 2) {
        for (unsigned i = 0; i < frames; ++i) {
            const float gain = 1.f - depth * s->envelope[i];
            samples[2*i] = (int16_t)(samples[2*i] * gain);
            samples[2*i+1] = (int16_t)(samples[2*i+1] * gain);
        }
        return;
    }
#endif
    for (unsigned i = 0; i < frames; ++i) {
        const float gain = 1.f - depth * s->envelope[i];
        for (unsigned ch = 0; ch < channels; ++ch)
            samples[i * stride + ch] = (int16_t)(samples[i * stride + ch] * gain);
    }
}
