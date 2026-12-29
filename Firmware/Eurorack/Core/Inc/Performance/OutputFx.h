/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_PERFORMANCE_OUTPUT_FX_H
#define LXR_PERFORMANCE_OUTPUT_FX_H

#include <stdint.h>

enum {
    PFX_A1, PFX_A2, PFX_A3, PFX_DAMPING, PFX_FILTER_MIX,
    PFX_DRIVE, PFX_CRUSH_MIX, PFX_CONTROL_COUNT
};

typedef struct { float peak, mean; } LxrCrushEnvelope;

typedef struct {
    union {
        struct { float z1, z2; LxrCrushEnvelope crush; };
        struct { unsigned write, valid; float dry, out; } comb;
    };
} LxrOutputFxLane;

enum { LXR_COMB_SAMPLES = 224, LXR_HISTORY_SAMPLES = LXR_COMB_SAMPLES };

typedef struct {
    float current[PFX_CONTROL_COUNT], target[PFX_CONTROL_COUNT], delta[PFX_CONTROL_COUNT];
    float position, resonance, crush, quantizer, step;
    uint32_t phase, phaseStep;
    float gate;
#if defined(FREAKIT_DESKTOP_COMPACT) || defined(FREAKIT_EURO_RAM)
    uint8_t ramp, active, filter, highPass, drive, quantize;
#else
    unsigned ramp;
    unsigned active;
    unsigned filter, highPass, drive, quantize;
#endif
} LxrOutputFx;

/* Wire IDs. Add new algorithms using new IDs and keep retired IDs reserved. */
enum {
    LXR_MASTER_OFF = 0, LXR_MASTER_DJ_FILTER = 1, LXR_MASTER_RESONANCE = 2,
    LXR_MASTER_DRIVE = 3, LXR_MASTER_CRUSH = 4,
    /* ID 5 belongs to the desktop Sample Rate Reducer. */
    /* Retired wire IDs: preserve their stored values and bypass them. */
    LXR_MASTER_TRANSIENT = 6, LXR_MASTER_RESONANCE_PLUS = 7,
    LXR_MASTER_CHOPPER = 8, LXR_MASTER_COMB = 9, LXR_MASTER_HALL = 10,
    LXR_MASTER_GRIT = 11, /* Retired. Preserve MFX1 bytes, bypass in playback. */
    LXR_MASTER_TYPE_COUNT = 12,
    LXR_MASTER_SLOTS = 4, LXR_MASTER_AMOUNT_MAX = 200
};
typedef struct {
    const char *name, *shortName;
    uint8_t neutral;
} LxrMasterFxDefinition;

typedef struct {
    LxrOutputFx effects[LXR_MASTER_SLOTS];
    LxrOutputFx fixedDrive;
    uint8_t type[LXR_MASTER_SLOTS];
    uint8_t active, custom, filter;
    int16_t *combHistory;
} LxrMasterFxChain;

#ifdef __cplusplus
extern "C" {
#endif

const LxrMasterFxDefinition *lxr_master_fx_definition(unsigned type);
int MasterFxKit_has(const uint8_t *kit);
unsigned MasterFxKit_type(const uint8_t *kit, unsigned slot);
/* UI column to stored slot. LXR_MASTER_SLOTS marks a fixed control. */
unsigned MasterFxKit_panel_slot(const uint8_t *kit, unsigned column);
int MasterFxKit_panel_can_assign(const uint8_t *kit, unsigned slot, unsigned type);
unsigned MasterFxKit_value(const uint8_t *kit, unsigned slot);
int MasterFxKit_can_assign(const uint8_t *kit, unsigned slot, unsigned type);
int MasterFxKit_duplicate(const uint8_t *kit, unsigned slot);
void MasterFxKit_materialize(uint8_t *kit);
void MasterFxKit_set_type(uint8_t *kit, unsigned slot, unsigned type);
void MasterFxKit_set_value(uint8_t *kit, unsigned slot, unsigned value);
/* Fixed performance controls, in legacy storage order. */
int MasterFxKit_fixed_id(unsigned column);
int MasterFxKit_is_fixed(unsigned id);
unsigned MasterFxKit_fixed_get(const uint8_t *kit, unsigned id);
void MasterFxKit_fixed_set(uint8_t *kit, unsigned id, unsigned value);
unsigned MasterFxKit_drive(const uint8_t *kit);
void MasterFxKit_set_drive(uint8_t *kit, unsigned amount);
unsigned MasterFxKit_crush(const uint8_t *kit);
void MasterFxKit_set_crush(uint8_t *kit, unsigned amount);
int lxr_master_fx_prepare(LxrMasterFxChain *chain, const uint8_t *kit, LxrOutputFxLane *lanes, unsigned laneCount);

int lxr_output_fx_prepare(LxrOutputFx *state, unsigned djf, unsigned res, unsigned drive, unsigned crush);
int lxr_output_fx_prepare_kit(LxrOutputFx *state, const uint8_t *kit);
void lxr_master_fx_clear_pair(LxrOutputFxLane *lanes, unsigned laneCount, unsigned pair);
void lxr_master_fx_render_st1(LxrMasterFxChain *chain, LxrOutputFxLane *lanes,
                              const int16_t *input, float *stereo);
void lxr_output_fx_render_jacks(const uint8_t *kit, int16_t *first, int16_t *second, unsigned stereoPairs);

#ifdef __cplusplus
}
#endif

static inline int lxr_master_fx_shortcut(int shift) { return !shift; }

static inline int lxr_master_fx_bipolar(unsigned type)
{
    return type == LXR_MASTER_DJ_FILTER;
}

static inline void lxr_output_fx_advance(LxrOutputFx *state)
{
    if (!state->ramp) return;
    if (--state->ramp) {
        for (unsigned i = 0; i < PFX_CONTROL_COUNT; ++i) state->current[i] += state->delta[i];
    } else {
        for (unsigned i = 0; i < PFX_CONTROL_COUNT; ++i) state->current[i] = state->target[i];
    }
}

static inline float lxr_output_fx_clamp(float sample)
{
    return sample > 1.f ? 1.f : sample < -1.f ? -1.f : sample;
}

static inline float lxr_output_fx_controls(const LxrOutputFx *state, LxrOutputFxLane *lane,
                                           float sample, LxrCrushEnvelope *env,
                                           int filter, int drive, int quantize)
{
    const float *c = state->current;
    if (filter) {
        /* Topology-preserving state-variable filter, 12 dB/oct on both sides. */
        const float input = sample - lane->z2;
        const float band = c[PFX_A1] * lane->z1 + c[PFX_A2] * input;
        const float low = lane->z2 + c[PFX_A2] * lane->z1 + c[PFX_A3] * input;
        lane->z1 = 2.f * band - lane->z1;
        lane->z2 = 2.f * low - lane->z2;
        const float wet = state->highPass ? sample - c[PFX_DAMPING] * band - low : low;
        sample += c[PFX_FILTER_MIX] * (lxr_output_fx_clamp(wet) - sample);
    }
    if (drive) {
        const float strength = c[PFX_DRIVE];
        const float boosted = lxr_output_fx_clamp(sample * (1.f + 3.f * strength));
        const float saturated = boosted * (1.5f - .5f * boosted * boosted);
        sample += strength * (saturated - sample);
    }
    if (quantize) {
        const float x = lxr_output_fx_clamp(sample);
        const float scaled = x * state->quantizer;
        const float reduced = (int32_t)(scaled + (scaled < 0.f ? -.5f : .5f)) * state->step;
        sample += c[PFX_CRUSH_MIX] * (reduced - sample);
        /* Blend into a three-level waveform at the top. Track the local
           input peak so a quiet drum does not fall below a fixed gate. */
        if (state->crush > .75f) {
            const float magnitude = __builtin_fabsf(x);
            const float release = env->peak * .999f;
            env->peak = magnitude > release ? magnitude : release;
            env->mean += .002f * (magnitude - env->mean);
            const float level = .40f * env->peak + .50f * env->mean;
            const float pulse = magnitude > .22f * env->peak ? __builtin_copysignf(level, x) : 0.f;
            const float edge = 4.f * state->crush - 3.f;
            sample += edge * edge * (pulse - sample);
        } else {
            env->peak = env->mean = 0.f;
        }
    }
    return lxr_output_fx_clamp(sample);
}

static inline float lxr_output_fx_process(const LxrOutputFx *state, LxrOutputFxLane *lane,
                                          float sample, LxrCrushEnvelope *env)
{
    return lxr_output_fx_controls(state, lane, sample, env, state->filter, state->drive, state->quantize);
}

static inline float lxr_output_fx_sample(const LxrOutputFx *state, LxrOutputFxLane *lane, float sample)
{
    return lxr_output_fx_process(state, lane, sample, &lane->crush);
}

static inline unsigned lxr_master_fx_active(const LxrMasterFxChain *chain)
{
    return chain->active | (chain->fixedDrive.active ? 1u << LXR_MASTER_SLOTS : 0);
}

static inline void lxr_chopper_advance(LxrOutputFx *effect)
{
    /* Open for the first half of each sixteenth, with ~2 ms edges. */
    effect->phase += effect->phaseStep;
    const float edge = 1.f / 88.f;
    /* Allow one 64-frame block of trigger jitter before the grid line. */
    const int open = effect->phase < UINT32_C(0x80000000) ||
                     effect->phase >= 0u - (88u + 64u) * effect->phaseStep;
    const float gate = effect->gate + (open ? edge : -edge);
    effect->gate = gate > 1.f ? 1.f : gate < 0.f ? 0.f : gate;
}

static inline void lxr_master_fx_advance(LxrMasterFxChain *chain)
{
    if (chain->fixedDrive.active) lxr_output_fx_advance(&chain->fixedDrive);
    if (!chain->custom) {
        lxr_output_fx_advance(&chain->effects[0]);
        return;
    }
    for (unsigned active = chain->active; active; active &= active - 1) {
        const unsigned slot = __builtin_ctz(active);
        LxrOutputFx *effect = &chain->effects[slot];
        lxr_output_fx_advance(effect);
        if (chain->type[slot] == LXR_MASTER_CHOPPER) {
            lxr_chopper_advance(effect);
        }
    }
}

/* A fractional delay keeps the tuning continuous across integer taps.
   valid limits reads to samples written since this slot was activated. */
static inline float lxr_comb_sample(LxrOutputFxLane *lane, int16_t *history,
                                    float sample, float delay, float mix)
{
    const unsigned whole = (unsigned)delay;
    const unsigned write = lane->comb.write;
    const unsigned tap = write >= whole ? write - whole : write + LXR_COMB_SAMPLES - whole;
    const unsigned older = tap ? tap - 1 : LXR_COMB_SAMPLES - 1;
    const float a = lane->comb.valid >= whole ? history[tap] / 32768.f : 0.f;
    const float b = lane->comb.valid > whole ? history[older] / 32768.f : 0.f;
    const float wet = a + (b - a) * (delay - whole);
    const float feedback = .68f + .25f * mix * mix;
    history[write] = (int16_t)(32767.f * lxr_output_fx_clamp(sample * .29f + wet * feedback));
    lane->comb.write = write + 1 == LXR_COMB_SAMPLES ? 0 : write + 1;
    if (lane->comb.valid < LXR_COMB_SAMPLES) ++lane->comb.valid;
    /* Keep the attack and bass dry. Rein in resonant buildups over ~34 ms,
       with a bounded correction so the comb still rings between hits. */
    const float out = sample + .80f * mix * wet;
    const float k = 1.f / 1500.f;
    lane->comb.dry += k * (sample * sample - lane->comb.dry);
    lane->comb.out += k * (out * out - lane->comb.out);
    float ratio = (lane->comb.dry + 1.e-10f) / (lane->comb.out + 1.e-10f);
    ratio = ratio < .36f ? .36f : ratio > 1.5f ? 1.5f : ratio;
    return lxr_output_fx_clamp(out * __builtin_sqrtf(ratio));
}

static inline int16_t *lxr_history(const LxrMasterFxChain *chain, unsigned index)
{
    return chain->combHistory + index * LXR_HISTORY_SAMPLES;
}

static inline float lxr_master_fx_sample(const LxrMasterFxChain *chain, LxrOutputFxLane *lanes,
                                        unsigned laneCount, unsigned lane, float sample)
{
    if (!chain->custom) {
        if (chain->active) sample = lxr_output_fx_sample(&chain->effects[0], &lanes[lane], sample);
    } else for (unsigned active = chain->active; active; active &= active - 1) {
        const unsigned slot = __builtin_ctz(active);
        LxrOutputFxLane *memory = &lanes[slot * laneCount + lane];
        const LxrOutputFx *effect = &chain->effects[slot];
        switch (chain->type[slot]) {
            case LXR_MASTER_CHOPPER:
                sample *= 1.f - effect->current[PFX_FILTER_MIX] * (1.f - effect->gate);
                break;
            case LXR_MASTER_COMB:
                sample = lxr_comb_sample(memory, lxr_history(chain, slot * laneCount + lane),
                                         sample, effect->current[PFX_A1], effect->current[PFX_FILTER_MIX]);
                break;
            default:
                sample = lxr_output_fx_sample(effect, memory, sample);
                break;
        }
    }
    if (chain->fixedDrive.active)
        sample = lxr_output_fx_process(&chain->fixedDrive, &lanes[lane], sample,
                                       &lanes[lane].crush);
    return sample;
}

#endif
