/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/OutputFx.h"
#include "Performance/Ducking.h"
#include "Soundengine/config.h"
#include "Soundengine/FxBus.h"
#include <math.h>
#include <string.h>
#include <stddef.h>

static const LxrMasterFxDefinition masterEffects[LXR_MASTER_TYPE_COUNT] = {
    [LXR_MASTER_OFF] = {"Off", "OFF", 0},
    [LXR_MASTER_DJ_FILTER] = {"DJ Filter", "DJF", 100},
#ifndef FREAKIT_FIXED_DJF
    [LXR_MASTER_RESONANCE] = {"Resonance (DJ)", "RES", 0},
#endif
    [LXR_MASTER_DRIVE] = {"Drive", "DRV", 0},
    [LXR_MASTER_CRUSH] = {"Crush", "CRS", 0},
#ifndef FREAKIT_DUO_TEST
    [LXR_MASTER_CHOPPER] = {"Chopper", "CHP", 0},
    [LXR_MASTER_COMB] = {"Comb", "CMB", 0},
#endif
};

const LxrMasterFxDefinition *lxr_master_fx_definition(unsigned type)
{
    return type < LXR_MASTER_TYPE_COUNT && masterEffects[type].name ? &masterEffects[type] : NULL;
}

int MasterFxKit_has(const uint8_t *kit)
{
    return !memcmp(kit + PAR_MASTER_FX_TAG, "MFX1", 4);
}

unsigned MasterFxKit_type(const uint8_t *kit, unsigned slot)
{
    if (slot >= LXR_MASTER_SLOTS) return LXR_MASTER_OFF;
    if (MasterFxKit_has(kit)) return kit[PAR_MASTER_FX_TYPE + slot];
#ifdef FREAKIT_FIXED_DJF
    /* Retain saved legacy assignments. Raw factory kits have no RES slot. */
    if (slot == 1 && !PerformanceFxKit_has(kit)) return LXR_MASTER_OFF;
#endif
    return LXR_MASTER_DJ_FILTER + slot;
}

unsigned MasterFxKit_panel_slot(const uint8_t *kit, unsigned column)
{
#ifdef FREAKIT_EURO_STANDARD
    if (column != 0 && column != 2) return LXR_MASTER_SLOTS;
    /* Fixed panel order, independent of stored MFX1 order and scene IDs.
       Empty DJF/CRS controls use opposite ends of the free slot list. */
    const unsigned wanted = column ? LXR_MASTER_CRUSH : LXR_MASTER_DJ_FILTER;
    unsigned empty = LXR_MASTER_SLOTS;
    for (unsigned i = 0; i < LXR_MASTER_SLOTS; ++i) {
        const unsigned type = MasterFxKit_type(kit, i);
        if (type == wanted) return i;
        if (type == LXR_MASTER_OFF && (column || empty == LXR_MASTER_SLOTS)) empty = i;
    }
    return empty;
#else
    (void)kit;
    return column < LXR_MASTER_SLOTS ? column : LXR_MASTER_SLOTS;
#endif
}

unsigned MasterFxKit_value(const uint8_t *kit, unsigned slot)
{
    if (slot >= LXR_MASTER_SLOTS) return 0;
    if (MasterFxKit_has(kit)) return kit[PAR_MASTER_FX_VALUE + slot];
    return PerformanceFxKit_get(kit, PAR_PERF_FX_DJF + slot) * (slot ? 2 : 1);
}

/* Brand-new kits leave the third slot free. Keep recorded legacy Drive. */
static unsigned materializedType(const uint8_t *kit, unsigned slot)
{
    return slot == 2 && !MasterFxKit_has(kit) && !PerformanceFxKit_has(kit)
        ? LXR_MASTER_OFF : MasterFxKit_type(kit, slot);
}

int MasterFxKit_can_assign(const uint8_t *kit, unsigned slot, unsigned type)
{
#ifdef FREAKIT_SAFE
    if (type && type != LXR_MASTER_DJ_FILTER && type != LXR_MASTER_CRUSH) return 0;
#endif
    if (slot >= LXR_MASTER_SLOTS || !lxr_master_fx_definition(type)) return 0;
    if (type == LXR_MASTER_OFF) return 1;
    for (unsigned i = 0; i < LXR_MASTER_SLOTS; ++i)
        if (i != slot && materializedType(kit, i) == type) return 0;
    return 1;
}

int MasterFxKit_panel_can_assign(const uint8_t *kit, unsigned slot, unsigned type)
{
#ifdef FREAKIT_EURO_STANDARD
    if (type && slot != MasterFxKit_panel_slot(kit, type == LXR_MASTER_DJ_FILTER ? 0 : 2)) return 0;
#endif
    return MasterFxKit_can_assign(kit, slot, type);
}

int MasterFxKit_duplicate(const uint8_t *kit, unsigned slot)
{
    const unsigned type = MasterFxKit_type(kit, slot);
    if (!type || !lxr_master_fx_definition(type)) return 0;
    for (unsigned i = 0; i < slot; ++i)
        if (MasterFxKit_type(kit, i) == type) return 1;
    return 0;
}

void MasterFxKit_materialize(uint8_t *kit)
{
    if (!MasterFxKit_has(kit)) {
        for (unsigned i = 0; i < LXR_MASTER_SLOTS; ++i) {
            kit[PAR_MASTER_FX_VALUE + i] = MasterFxKit_value(kit, i);
            /* Factory kits have no legacy Drive automation or saved effect order. */
            kit[PAR_MASTER_FX_TYPE + i] = materializedType(kit, i);
        }
        memcpy(kit + PAR_MASTER_FX_TAG, "MFX1", 4);
    }
}

void MasterFxKit_set_type(uint8_t *kit, unsigned slot, unsigned type)
{
    const LxrMasterFxDefinition *definition = lxr_master_fx_definition(type);
    if (!MasterFxKit_can_assign(kit, slot, type) || MasterFxKit_type(kit, slot) == type) return;
    MasterFxKit_materialize(kit);
    kit[PAR_MASTER_FX_VALUE + slot] = definition->neutral;
    kit[PAR_MASTER_FX_TYPE + slot] = type;
}

void MasterFxKit_set_value(uint8_t *kit, unsigned slot, unsigned value)
{
    if (slot >= LXR_MASTER_SLOTS || !lxr_master_fx_definition(MasterFxKit_type(kit, slot))) return;
    if (value > LXR_MASTER_AMOUNT_MAX) value = LXR_MASTER_AMOUNT_MAX;
    if (MasterFxKit_has(kit)) kit[PAR_MASTER_FX_VALUE + slot] = value;
    else PerformanceFxKit_set(kit, PAR_PERF_FX_DJF + slot, slot ? value / 2 : value);
}

static float approach(float current, float target)
{
    const float difference = target - current;
    /* Controls are updated at the fixed native mixer block rate. */
    return fabsf(difference) < .001f ? target : current + .18f * difference;
}

static float percent(unsigned raw)
{
    return (raw < 100u ? raw : 100u) * .01f;
}

static void rampTargets(LxrOutputFx *state)
{
    state->ramp = 0;
    for (unsigned i = 0; i < PFX_CONTROL_COUNT; ++i) {
        const float difference = state->target[i] - state->current[i];
        state->delta[i] = difference * (1.f / OUTPUT_DMA_SIZE);
        if (difference != 0.f) state->ramp = OUTPUT_DMA_SIZE;
    }
}

static int prepareOutputFx(LxrOutputFx *state, unsigned djf, float res, float drive, float crush)
{
    const float requested = ((int)(djf < 200u ? djf : 200u) - 100) * .01f;
    if (!state->active && requested == 0.f && !drive && !crush) return 0;
    float *next = state->target;
    const float position = state->position;
    /* Cross through a dry frame before changing from LP to HP or back. */
    state->position = approach(position, position * requested < 0.f ? 0.f : requested);
#ifdef FREAKIT_FIXED_DJF
    (void)res;
    const int changed = state->position != position;
#else
    const float resonance = state->resonance;
    state->resonance = approach(resonance, res);
    const int changed = state->position != position || state->resonance != resonance;
#endif
    state->filter = position != 0.f || state->position != 0.f;
    if (state->position != 0.f && changed) {
        const float amount = fabsf(state->position);
        const int highPass = state->position > 0.f;
        const float hz = highPass ? 22.f * expf(6.16814f * amount) : 18000.f * expf(-5.41610f * amount);
        const float g = tanf(3.14159265f * hz / REAL_FS);
#if defined(FREAKIT_SAFE4) && defined(FREAKIT_FIXED_DJF)
        const float k = 0.75f; /* Q = 4/3, about +3.16 dB on either side. */
#elif FREAKIT_SAFE == 3 && defined(FREAKIT_FIXED_DJF)
        const float k = 1.f; /* Q = 1, gentle 1.25 dB peak, unchanged SVF path. */
#elif defined(FREAKIT_FIXED_DJF)
        const float k = 1.414214f; /* Butterworth, same as RES = 0. */
#else
        const float k = 1.414214f - 1.144214f * state->resonance;
#endif
        const float a1 = 1.f / (1.f + g * (g + k));
        next[PFX_A1] = a1;
        next[PFX_A2] = g * a1;
        next[PFX_A3] = g * next[PFX_A2];
        next[PFX_DAMPING] = k;
        if (position == 0.f) {
            state->highPass = highPass;
            for (unsigned i = PFX_A1; i <= PFX_DAMPING; ++i) state->current[i] = next[i];
        }
    }
    next[PFX_FILTER_MIX] = fminf(1.f, fabsf(state->position) * 12.5f);
    next[PFX_DRIVE] = approach(next[PFX_DRIVE], drive);
    state->drive = state->current[PFX_DRIVE] != 0.f || next[PFX_DRIVE] != 0.f;
    const float crushAmount = approach(state->crush, crush);
    if (crushAmount != state->crush) {
        state->crush = crushAmount;
        /* Base quantizer. The upper quarter also blends toward adaptive
           three-level crushing. Stock sample-rate reduction is separate. */
        const float extreme = fmaxf(0.f, 4.f * crushAmount - 3.f);
        state->step = exp2f(12.f * crushAmount + 2.f * extreme * extreme) / 32768.f;
        state->quantizer = 1.f / state->step;
    }
    next[PFX_CRUSH_MIX] = fminf(1.f, crushAmount * 10.f);
    state->quantize = state->current[PFX_CRUSH_MIX] != 0.f || next[PFX_CRUSH_MIX] != 0.f;
    state->active = state->filter || state->drive || state->quantize;
    rampTargets(state);
    return state->active;
}

/* Scale before normalization so representable old settings match exactly. */
static float crushTarget(unsigned raw, float unit)
{
#ifdef FREAKIT_CRS85
    return (raw * .85f) * unit;
#else
    return raw * unit;
#endif
}

int lxr_output_fx_prepare(LxrOutputFx *state, unsigned djf, unsigned res, unsigned drive, unsigned crush)
{
    return prepareOutputFx(state, djf, percent(res), percent(drive), crushTarget(crush > 100u ? 100u : crush, .01f));
}

int lxr_output_fx_prepare_kit(LxrOutputFx *state, const uint8_t *kit)
{
    if (!PerformanceFxKit_has(kit)) return lxr_output_fx_prepare(state, 100, 0, 0, 0);
    return lxr_output_fx_prepare(state, kit[PAR_PERF_FX_DJF], kit[PAR_PERF_FX_RES],
                                 kit[PAR_PERF_FX_DRV], kit[PAR_PERF_FX_CRS]);
}

static int prepareSlot(LxrOutputFx *effect, unsigned type, unsigned amount, float resonance, const uint8_t *kit)
{
    if (amount > LXR_MASTER_AMOUNT_MAX) amount = LXR_MASTER_AMOUNT_MAX;
    switch (type) {
        case LXR_MASTER_DJ_FILTER: return prepareOutputFx(effect, amount, resonance, 0.f, 0.f);
        case LXR_MASTER_DRIVE: return prepareOutputFx(effect, 100, 0, amount * .005f, 0.f);
        case LXR_MASTER_CRUSH: return prepareOutputFx(effect, 100, 0, 0.f, crushTarget(amount, .005f));
#ifndef FREAKIT_DUO_TEST
        case LXR_MASTER_CHOPPER:
        case LXR_MASTER_COMB: {
            if (!amount && !effect->active) return 0;
            const float mix = amount * .005f;
            effect->target[PFX_FILTER_MIX] = mix;
            if (type == LXR_MASTER_CHOPPER) {
                float bpm;
                const uint32_t elapsed = duck_chopper_clock(kit, &bpm);
                bpm = fminf(300.f, fmaxf(30.f, bpm));
                effect->phaseStep = (uint32_t)(bpm * (4294967296.f / (15.f * REAL_FS)) + .5f);
                if (!effect->active) {
                    effect->phase = elapsed == UINT32_MAX ? 0 : elapsed * effect->phaseStep;
                    effect->gate = effect->phase < UINT32_C(0x80000000) ? 1.f : 0.f;
                } else if (elapsed == 0) {
                    effect->phase = 0;
                }
            } else if (type == LXR_MASTER_COMB) {
                /* Triangle sweep over 32 quarter notes. The fractional delay
                   is interpolated across the block and reverses without a jump. */
                const float bpm = fminf(300.f, fmaxf(30.f, duck_tempo_bpm(kit)));
                const float longestDelay = 220.f;
                if (!effect->active) {
                    effect->phase = 0;
                    effect->current[PFX_A1] = longestDelay;
                }
                effect->phase += (uint32_t)(bpm * (4294967296.f * OUTPUT_DMA_SIZE / (60.f * 32.f * REAL_FS)) + .5f);
                const uint32_t triangle = effect->phase < UINT32_C(0x80000000) ?
                    effect->phase : UINT32_MAX - effect->phase;
                const float sweep = (float)triangle * (1.f / 2147483648.f);
                effect->target[PFX_A1] = longestDelay / (1.f + 9.f * sweep);
            }
            rampTargets(effect);
            effect->active = effect->current[PFX_FILTER_MIX] != 0.f || mix != 0.f;
            return effect->active;
        }
#endif
        default: return 0; /* Off and unavailable modules pass their input through. */
    }
}

static void resetSlot(LxrOutputFxLane *lanes, unsigned count)
{
    memset(lanes, 0, count * sizeof(*lanes));
}

int lxr_master_fx_prepare(LxrMasterFxChain *chain, const uint8_t *kit, LxrOutputFxLane *lanes, unsigned laneCount)
{
    const int custom = MasterFxKit_has(kit);
    if (chain->custom != custom) {
        memset(chain->effects, 0, sizeof(chain->effects));
        memset(chain->type, 0, sizeof(chain->type));
        chain->active = chain->filter = 0;
        memset(lanes, 0, LXR_MASTER_SLOTS * laneCount * sizeof(*lanes));
        chain->custom = custom;
    }
    const unsigned drive = MasterFxKit_drive(kit);
    if (drive || chain->fixedDrive.active)
        prepareOutputFx(&chain->fixedDrive, 100, 0, percent(drive), 0.f);
    if (!custom) {
        LxrOutputFx *effect = &chain->effects[0];
        const int starting = effect->position == 0.f;
        chain->active = lxr_output_fx_prepare_kit(effect, kit);
        chain->filter = effect->filter || effect->crush > .75f;
        if (starting && effect->position != 0.f) resetSlot(lanes, laneCount);
        return lxr_master_fx_active(chain) != 0;
    }

#ifdef FREAKIT_FIXED_DJF
    const float filterResonance = 0.f;
#else
    /* RES controls the cutoff peak of each DJ Filter, regardless of slot order. */
    unsigned resonance = 0;
    for (unsigned slot = 0; slot < LXR_MASTER_SLOTS; ++slot) {
        if (kit[PAR_MASTER_FX_TYPE + slot] == LXR_MASTER_RESONANCE) {
            resonance = kit[PAR_MASTER_FX_VALUE + slot];
            break;
        }
    }
    const float filterResonance = (resonance > LXR_MASTER_AMOUNT_MAX ? LXR_MASTER_AMOUNT_MAX : resonance) * .005f;
#endif

    chain->active = 0;
    chain->filter = 0;
    unsigned seen = 0;
    for (unsigned slot = 0; slot < LXR_MASTER_SLOTS; ++slot) {
        LxrOutputFx *effect = &chain->effects[slot];
        const unsigned requested = kit[PAR_MASTER_FX_TYPE + slot];
        /* Preserve duplicate bytes and scenes from older kits, but run only
           the first slot of each type, even if its amount is neutral. */
        if (requested && requested < LXR_MASTER_TYPE_COUNT) {
            const unsigned bit = 1u << requested;
            if (seen & bit) {
                if (effect->active) memset(effect, 0, sizeof(*effect));
                chain->type[slot] = LXR_MASTER_OFF;
                continue;
            }
            seen |= bit;
        }
        unsigned amount = kit[PAR_MASTER_FX_VALUE + slot];
        if (chain->type[slot] != requested) {
            if (effect->active) {
                /* Ramp the outgoing algorithm to neutral first. */
                amount = masterEffects[chain->type[slot]].neutral;
            } else {
                memset(effect, 0, sizeof(*effect));
                chain->type[slot] = requested;
            }
        }
        const int starting = !effect->active ||
                             (chain->type[slot] == LXR_MASTER_DJ_FILTER && effect->position == 0.f);
        if (chain->type[slot] == LXR_MASTER_COMB && !chain->combHistory) continue;
        if (prepareSlot(effect, chain->type[slot], amount, filterResonance, kit)) {
            /* Silent DAW outputs must also advance their envelope memories. */
            const int stateful = effect->filter || effect->crush > .75f ||  chain->type[slot] == LXR_MASTER_COMB;
            if (starting && stateful)
                resetSlot(lanes + slot * laneCount, laneCount);
            chain->active |= 1u << slot;
            chain->filter |= stateful;
        }
    }
    return lxr_master_fx_active(chain) != 0;
}

void lxr_master_fx_clear_pair(LxrOutputFxLane *lanes, unsigned laneCount, unsigned pair)
{
    for (unsigned slot = 0; slot < LXR_MASTER_SLOTS; ++slot)
        memset(lanes + slot * laneCount + pair * 2, 0, 2 * sizeof(*lanes));
}

/* DJ Filter uses only the first five controls. Advance its coefficients
   once per stereo frame and snap the final frame to the exact targets. */
static void renderDJFilter(LxrOutputFx *restrict effect, LxrOutputFxLane *restrict lane,
                           float *restrict stereo, unsigned frames)
{
    LxrOutputFxLane left = {0}, right = {0};
    left.z1 = lane[0].z1; left.z2 = lane[0].z2;
    right.z1 = lane[1].z1; right.z2 = lane[1].z2;
    for (unsigned i = 0; i < frames * 2; i += 2) {
        if (effect->ramp > 1) {
            --effect->ramp;
            for (unsigned p = PFX_A1; p <= PFX_FILTER_MIX; ++p)
                effect->current[p] += effect->delta[p];
        } else lxr_output_fx_advance(effect);
        stereo[i] = lxr_output_fx_controls(effect, &left, stereo[i], NULL, 1, 0, 0);
        stereo[i+1] = lxr_output_fx_controls(effect, &right, stereo[i+1], NULL, 1, 0, 0);
    }
    lane[0].z1 = left.z1; lane[0].z2 = left.z2;
    lane[1].z1 = right.z1; lane[1].z2 = right.z2;
}

/* Each slot has independent state. Process it once across St1 before
   feeding the next slot. Controls, lane memories and audio never overlap. */
static void renderControls(LxrOutputFx *restrict effect, LxrOutputFxLane *restrict lane, float *restrict stereo, unsigned frames)
{
    LxrCrushEnvelope *left = &lane[0].crush;
    LxrCrushEnvelope *right = &lane[1].crush;
    /* Stable controls are common for almost the entire life of a kit.
       Dispatch once, preserving the per-sample ramp on parameter changes. */
    if (effect->filter && !effect->drive && !effect->quantize) {
        renderDJFilter(effect, lane, stereo, frames);
        return;
    }
    if (!effect->ramp) {
        if (effect->drive && !effect->filter && !effect->quantize) {
            /* Drive has no lane memory. Both channels use the same gain. */
            for (unsigned i = 0; i < frames * 2; ++i)
                stereo[i] = lxr_output_fx_controls(effect, lane, stereo[i], left, 0, 1, 0);
            return;
        }
        if (!effect->filter && effect->quantize) {
            for (unsigned i = 0; i < frames * 2; i += 2) {
                stereo[i] = lxr_output_fx_controls(effect, lane, stereo[i], left, 0, effect->drive, 1);
                stereo[i+1] = lxr_output_fx_controls(effect, lane+1, stereo[i+1], right, 0, effect->drive, 1);
            }
            return;
        }
    }
    for (unsigned i = 0; i < frames * 2; i += 2) {
        lxr_output_fx_advance(effect);
        stereo[i] = lxr_output_fx_process(effect, lane, stereo[i], left);
        stereo[i+1] = lxr_output_fx_process(effect, lane+1, stereo[i+1], right);
    }
}

static void renderFrames(LxrMasterFxChain *chain, LxrOutputFxLane *lanes,
                              const int16_t *input, float *stereo, unsigned frames)
{
    for (unsigned i = 0; i < frames * 2; ++i) stereo[i] = input[i] / 32768.f;
    for (unsigned bits = chain->active; bits; bits &= bits - 1) {
        const unsigned slot = __builtin_ctz(bits);
        const unsigned type = chain->custom ? chain->type[slot] : LXR_MASTER_OFF;
        LxrOutputFx *effect = &chain->effects[slot];
        LxrOutputFxLane *lane = &lanes[slot * 2];
        if (type == LXR_MASTER_COMB) {
            int16_t *left = lxr_history(chain, slot * 2);
            int16_t *right = lxr_history(chain, slot * 2 + 1);
            const unsigned param = PFX_A1;
            for (unsigned i = 0; i < frames * 2; i += 2) {
                if (effect->ramp > 1) {
                    --effect->ramp;
                    effect->current[param] += effect->delta[param];
                    effect->current[PFX_FILTER_MIX] += effect->delta[PFX_FILTER_MIX];
                } else lxr_output_fx_advance(effect);
                const float mix = effect->current[PFX_FILTER_MIX];
                const float value = effect->current[param];
                stereo[i] = lxr_comb_sample(lane, left, stereo[i], value, mix);
                stereo[i+1] = lxr_comb_sample(lane+1, right, stereo[i+1], value, mix);
            }
        } else if (type == LXR_MASTER_CHOPPER) {
            for (unsigned i = 0; i < frames * 2; i += 2) {
                lxr_output_fx_advance(effect);
                lxr_chopper_advance(effect);
                const float gain = 1.f - effect->current[PFX_FILTER_MIX] * (1.f - effect->gate);
                stereo[i] *= gain;
                stereo[i+1] *= gain;
            }
        } else renderControls(effect, lane, stereo, frames);
    }
    if (chain->fixedDrive.active) renderControls(&chain->fixedDrive, lanes, stereo, frames);
}

void lxr_master_fx_render_st1(LxrMasterFxChain *chain, LxrOutputFxLane *lanes,
                              const int16_t *input, float *stereo)
{
    renderFrames(chain, lanes, input, stereo, OUTPUT_DMA_SIZE);
}

#ifndef LXR_HOST_INSTANCES

#ifdef FREAKIT_EURO_RAM
_Static_assert(OUTPUT_DMA_SIZE <= UINT8_MAX, "Master FX ramp counter capacity");
#endif

void lxr_output_fx_render_jacks(const uint8_t *kit, int16_t *first, int16_t *second, unsigned stereoPairs)
{
    /* St1 is the second DMA buffer. St2 and mono pass through untouched. */
    (void)first;
    enum { LANES = 2 };
#if (defined(FREAKIT_DESKTOP_COMPACT) || defined(FREAKIT_EURO_RAM)) && defined(FREAKIT_DUO_TEST)
    // Standard already bypasses Comb in prepareSlot. Keep legacy MFX1 bytes.
    int16_t *const history = NULL;
#else
    static int16_t history[LXR_MASTER_SLOTS * LANES * LXR_HISTORY_SAMPLES] __attribute__((section(".dtcmz")));
#endif
    static LxrMasterFxChain effects;
    static LxrOutputFxLane lanes[LXR_MASTER_SLOTS * LANES];
    static unsigned previous;
    if (!(stereoPairs & 1u)) {
        if (previous) lxr_master_fx_clear_pair(lanes, LANES, 0);
        previous = 0;
        return;
    }
    previous = 1;
    effects.combHistory = history;
    if (!lxr_master_fx_prepare(&effects, kit, lanes, LANES)) return;
#ifdef FREAKIT_DESKTOP_COMPACT
    // Share one tile across all slots. Prepare automation once per block,
    // keep the lanes independent and quantize only after the final effect.
    enum { TILE = 16 };
    _Static_assert(OUTPUT_DMA_SIZE <= UINT8_MAX && OUTPUT_DMA_SIZE % TILE == 0, "Review master ramp");
    float stereo[TILE * 2];
    for (unsigned base = 0; base < OUTPUT_DMA_SIZE * 2; base += TILE * 2) {
        renderFrames(&effects, lanes, second + base, stereo, TILE);
        for (unsigned i = 0; i < TILE * 2; ++i)
            second[base+i] = (int16_t)(32767.f * stereo[i]);
    }
#else
    float stereo[OUTPUT_DMA_SIZE * 2];
    lxr_master_fx_render_st1(&effects, lanes, second, stereo);
    for (unsigned i = 0; i < OUTPUT_DMA_SIZE * 2; ++i)
        second[i] = (int16_t)(32767.f * stereo[i]);
#endif
}
#endif
