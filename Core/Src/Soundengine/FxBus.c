#ifdef FREAKIT_DUCKING
#include "Performance/Ducking.h"
#endif
#include "Performance/OutputFx.h"
/*
 * FxBus.c
 *
 *  Created on: 26.08.2020
 *      Author: julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */


#include "Soundengine/FxBus.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
#include "Soundengine/DiagnosticLog.h"
#endif
#ifdef FREAKIT_SAFE
#include "Soundengine/DSPAudio/ChannelRack.h"
#ifdef FREAKIT_EURO_STANDARD
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#endif
#include "Soundengine/DSPAudio/ResonantFilter.h"
#endif
#ifdef FREAKIT_RETURN_SENDS
#include "Soundengine/ReturnSends.h"
#endif
#ifdef LXR_MAC_RETURN_MIXER
#include "ReturnMixer.h"
#endif
#include "Soundengine/DSPAudio/FX/FxMix.h"
#include <string.h>
#include "Soundengine/DSPAudio/BufferTools.h"
#include "Soundengine/DSPAudio/mixer.h"
enum { FX_CONFIG_SIZE = PAR_FX_C_TAG - PAR_FX_B_TYPE };
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    FxBus v_fxBus;
    FxBus v_fxBusB;
    FxBus v_fxBusC;
    __fp16 v_delayBufferB[FX_BUFFER_SIZE + 1];
#ifndef EURO_OMIT_C_HISTORY
    __fp16 v_delayBufferC[FX_BUFFER_SIZE + 1];
#endif
    uint8_t v_appliedB[FX_CONFIG_SIZE];
#ifndef EURO_OMIT_C_HISTORY
    uint8_t v_appliedC[FX_CONFIG_SIZE];
#endif
} FxHostState;
LXR_HOST_STATE(FxHostState, Fx, {
    0
})
LXR_HOST_ACCESSOR(FxBus, fxBus)
LXR_HOST_ACCESSOR(FxBus, fxBusB)
LXR_HOST_ACCESSOR(FxBus, fxBusC)
#define delayBufferB (hostState()->v_delayBufferB)
#define delayBufferC (hostState()->v_delayBufferC)
#define appliedB (hostState()->v_appliedB)
#define appliedC (hostState()->v_appliedC)
#else
INDTCMZ FxBus fxBus;
FxBus fxBusB;
#ifndef FREAKIT_DESKTOP_AB
FxBus fxBusC;
#endif
#ifdef FREAKIT_DESKTOP_DELAY
#include "DSPAudio/FX/DelayHistory.h"
_Static_assert((int)SEND_REVERB_SAMPLES <= (int)HISTORY_WORDS, "Check shared B history");
static __fp16 delayBufferB[HISTORY_WORDS];
#else
static __fp16 delayBufferB[FX_BUFFER_SIZE + 1];
#endif
#ifndef EURO_OMIT_C_HISTORY
static __fp16 delayBufferC[FX_BUFFER_SIZE + 1];
#endif
static uint8_t appliedB[FX_CONFIG_SIZE];
#ifndef EURO_OMIT_C_HISTORY
static uint8_t appliedC[FX_CONFIG_SIZE];
#endif
#endif







_Static_assert(SEND_REVERB_SAMPLES <= FX_BUFFER_SIZE + 1, "Reverb must fit in the FX buffer");

static const FxModule modules[] = {
	[FX_OFF] = {"lxr.fx.off", "Off", "Erica Synths", "GPL-3.0-only", 1, 0, {{0}}},
	[FX_DISTORTION] = {"lxr.fx.distortion", "Distortion", "Erica Synths", "GPL-3.0-only", 1, 0,
		{{PAR_FX_DIST_TYPE, "Distortion type"}, {PAR_FX_P1, "Drive"}, {PAR_FX_P2, "Color"},
		 {PAR_FX_P3, "Tone"}, {PAR_FX_P4, "Volume"}}},
	[FX_RING] = {"lxr.fx.ring", "Ring Mod", "Erica Synths", "GPL-3.0-only", 1, 0,
		{{PAR_FX_WAVE, "Ring waveform"}, {PAR_FX_P1, "Frequency"}}},
	[FX_COMPRESSOR] = {"lxr.fx.compressor", "Compressor", "Erica Synths", "GPL-3.0-only", 1, 0,
		{{PAR_FX_RATIO, "Ratio"}, {PAR_FX_P1, "Attack"}, {PAR_FX_P2, "Release"},
		 {PAR_FX_P3, "Threshold"}, {PAR_FX_P4, "Gain"}}},
	[FX_DELAY] = {"lxr.fx.delay", "Delay", "Erica Synths", "GPL-3.0-only", 1, sizeof(FX_BUFFER),
		{{PAR_FX_DELAY_TYPE, "Delay type"}, {PAR_FX_P1, "Time"}, {PAR_FX_P2, "Range"},
		 {PAR_FX_P3, "Filter"}, {PAR_FX_P4, "Feedback"}, {PAR_FX_RATIO, "Stereo"}}},
    [FX_REVERB] = {"lxr.fx.reverb", "Reverb", "LXR Custom Firmware", "GPL-3.0-only", 1,
        SEND_REVERB_SAMPLES * sizeof(__fp16),
        {{PAR_FX_P1, "Pre-delay"}, {PAR_FX_P2, "Decay"}, {PAR_FX_P3, "Damping"}, {PAR_FX_P4, "Size"}, {PAR_FX_RATIO, "Low Cut"}}},
};

const FxModule *FxBus_module(unsigned type)
{
	return type < sizeof(modules) / sizeof(*modules) ? &modules[type] : NULL;
}

int FxKit_hasExtension(const uint8_t *kit)
{
	return !memcmp(kit + PAR_RACK_TAG, "LXR1", 4) &&
	       !memcmp(kit + PAR_FX_KIT_TAG, "FX01", 4);
}

int FxKit_hasThird(const uint8_t *kit)
{
	return !memcmp(kit + PAR_FX_C_TAG, "FXC1", 4) && FxKit_hasExtension(kit);
}

int FxKit_hasDirect(const uint8_t *kit)
{
    return !memcmp(kit + PAR_FX_DIRECT_TAG, "FXD1", 4);
}

int FxKit_directControl(unsigned id)
{
    return id >= PAR_FX_B_MIX && id <= PAR_FX_C_BYPASS;
}

unsigned FxKit_sourceRoute(const uint8_t *kit, unsigned source)
{
    if (source < 6) return kit[PAR_AUDIO_OUT1 + source];
    return source == 6 ? kit[PAR_FX_ROUTING] : FxKit_get(kit, FxKit_busId(source - 6, PAR_FX_ROUTING));
}

/* Each output pair belongs to either stereo or mono. Exclude the source
   being edited so the last assignment can change the format in one turn. */
unsigned FxKit_outputMask(const uint8_t *kit, unsigned id)
{
    const int voice = id >= PAR_AUDIO_OUT1 && id <= PAR_AUDIO_OUT6;
    if (!voice && id != PAR_FX_ROUTING && id != PAR_FX_B_ROUTING && id != PAR_FX_C_ROUTING)
        return ~0u;
    unsigned mask = voice ? 0x1ffu : 0x3fu;
#if FREAKIT_SAFE >= 2
    if (voice) mask &= 0xffu;
#elif defined(FREAKIT_SAFE)
    if (voice) mask &= rack_engine(kit, 2) == 2 ? 0x7fu : 0xffu;
#endif
    for (unsigned source = 0; source < 9; ++source) {
        const unsigned field = source < 6 ? PAR_AUDIO_OUT1 + source :
                               FxKit_busId(source - 6, PAR_FX_ROUTING);
        if (field == id) continue;
        const unsigned route = FxKit_sourceRoute(kit, source);
        if (route < 2) mask &= ~(3u << (2 + 2 * route));
        else if (route < MIXER_ROUTING_FX_BUS) mask &= ~(1u << ((route - 2) / 2));
    }
    return mask;
}

/* A bypassed send still owns its algorithm. Master Hall is independent. */
static unsigned uniqueSend(unsigned type)
{
    return type == FX_DELAY || type == FX_REVERB ? 1u << type : 0;
}

unsigned FxKit_typeMask(const uint8_t *kit, unsigned id)
{
#ifdef FREAKIT_SAFE
    if (id >= PAR_FILTER_TYPE_1 && id <= PAR_FILTER_TYPE_6 &&
        !rack_value_allowed(kit, id, 0)) return 1u << (FILTER_OFF - 1);
    if (id == PAR_FX_C_TYPE) return 1;
#if FREAKIT_SAFE == 1
    if (id == PAR_FX_B_TYPE) return rack_engine(kit, 2) == 2 ? 1u : 1u | (1u << FX_REVERB);
    if (id == PAR_FX_TYPE)
        return rack_engine(kit, 2) == 2 ? (1u << (FX_DELAY+1))-1u : 1u | (1u << FX_DELAY);
#endif
#endif
    if (id != PAR_FX_TYPE && id != PAR_FX_B_TYPE && id != PAR_FX_C_TYPE) return ~0u;
    unsigned allowed = (1u << (FX_REVERB + 1)) - 1;
    if (id != PAR_FX_TYPE) allowed &= ~uniqueSend(kit[PAR_FX_TYPE]);
    if (id != PAR_FX_B_TYPE) allowed &= ~uniqueSend(FxKit_get(kit, PAR_FX_B_TYPE));
    if (id != PAR_FX_C_TYPE) allowed &= ~uniqueSend(FxKit_get(kit, PAR_FX_C_TYPE));
    return allowed;
}

int FxKit_typesAllowed(const uint8_t *kit, unsigned count)
{
    if (count < PAR_FX_C_TAG || !FxKit_hasExtension(kit)) return 1;
    const unsigned a = uniqueSend(kit[PAR_FX_TYPE]);
    const unsigned b = uniqueSend(kit[PAR_FX_B_TYPE]);
    const unsigned c = count >= PAR_FILTER_ENV_TAG && FxKit_hasThird(kit)
        ? uniqueSend(kit[PAR_FX_C_TYPE]) : 0;
    return !(a & b) && !((a | b) & c);
}

uint8_t FxKit_stepChoice(unsigned mask, uint8_t current, int delta)
{
    const int direction = delta > 0 ? 1 : -1;
    for (int i = current + direction; delta && i >= 0 && i < 16; i += direction) {
        if (mask & (1u << i)) {
            current = i;
            delta -= direction;
        }
    }
    return current;
}

int FxKit_selectsDirect(unsigned id, unsigned value)
{
    return id >= PAR_AUDIO_OUT1 && id <= PAR_AUDIO_OUT6 &&
           value >= MIXER_ROUTING_FX_BUS && value <= MIXER_ROUTING_FX_C;
}

void FxKit_enableDirect(uint8_t *kit)
{
    if (FxKit_hasDirect(kit)) return;
    for (unsigned id = PAR_FX_B_MIX; id <= PAR_FX_C_BYPASS; ++id)
        kit[id] = FxKit_default(id);
    kit[PAR_FX_DIRECT_A_MASK] = 0;
    memcpy(kit + PAR_FX_DIRECT_TAG, "FXD1", 4);
}

void FxKit_markDirectOutput(uint8_t *kit, unsigned id, unsigned value)
{
    if (!FxKit_selectsDirect(id, value)) return;
    FxKit_enableDirect(kit);
    if (value == MIXER_ROUTING_FX_BUS)
        kit[PAR_FX_DIRECT_A_MASK] |= 1u << (id - PAR_AUDIO_OUT1);
}

unsigned FxKit_mixId(unsigned bus)
{
    static const unsigned mix[] = {PAR_FX_DRY_WET, PAR_FX_B_MIX, PAR_FX_C_MIX};
    return mix[bus];
}

int FilterEnvKit_has(const uint8_t *kit)
{
    return !memcmp(kit + PAR_FILTER_ENV_TAG, "FAD1", 4);
}

int CutoffOffsetKit_has(const uint8_t *kit)
{
    return !memcmp(kit + PAR_CUTOFF_OFFSET_TAG, "COF1", 4);
}

int FilterEnvKit_control(unsigned id)
{
    return (id >= PAR_FILTER_ENV_VALUES && id < PAR_MATRIX_TAG) ||
           (id >= PAR_CUTOFF_OFFSET_VALUES && id < PAR_PERF_FX_TAG);
}

unsigned FilterEnvKit_max(unsigned id)
{
    return id >= PAR_CUTOFF_OFFSET_VALUES || (id - PAR_FILTER_ENV_VALUES) % 3 == 2 ? 200 : 127;
}

uint8_t FilterEnvKit_default(unsigned id)
{
    /* Biased signed amount so scene interpolation crosses zero naturally. */
    static const uint8_t defaults[] = {0, 32, 100};
    return id >= PAR_CUTOFF_OFFSET_VALUES ? 100 : defaults[(id - PAR_FILTER_ENV_VALUES) % 3];
}

uint8_t FilterEnvKit_get(const uint8_t *kit, unsigned id)
{
    const int present = id >= PAR_CUTOFF_OFFSET_VALUES ? CutoffOffsetKit_has(kit) : FilterEnvKit_has(kit);
    return present ? kit[id] : FilterEnvKit_default(id);
}

void FilterEnvKit_set(uint8_t *kit, unsigned id, uint8_t value)
{
    if (!FilterEnvKit_control(id)) return;
    if (id >= PAR_CUTOFF_OFFSET_VALUES) {
        if (!CutoffOffsetKit_has(kit)) {
            memset(kit + PAR_CUTOFF_OFFSET_VALUES, 100, PAR_PERF_FX_TAG - PAR_CUTOFF_OFFSET_VALUES);
            memcpy(kit + PAR_CUTOFF_OFFSET_TAG, "COF1", 4);
        }
    } else if (!FilterEnvKit_has(kit)) {
        for (unsigned field = PAR_FILTER_ENV_VALUES; field < PAR_MATRIX_TAG; ++field)
            kit[field] = FilterEnvKit_default(field);
        memcpy(kit + PAR_FILTER_ENV_TAG, "FAD1", 4);
    }
    const unsigned maximum = FilterEnvKit_max(id);
    kit[id] = value <= maximum ? value : maximum;
}

int PerformanceFxKit_has(const uint8_t *kit)
{
    return !memcmp(kit + PAR_PERF_FX_TAG, "PFX1", 4);
}

int PerformanceFxKit_control(unsigned id)
{
    return id >= PAR_PERF_FX_DJF && id <= PAR_PERF_FX_CRS;
}

unsigned PerformanceFxKit_max(unsigned id)
{
    return id == PAR_PERF_FX_DJF ? 200 : 100;
}

uint8_t PerformanceFxKit_default(unsigned id)
{
    return id == PAR_PERF_FX_DJF ? 100 : 0;
}

uint8_t PerformanceFxKit_get(const uint8_t *kit, unsigned id)
{
    if (!PerformanceFxKit_control(id)) return 0;
    return PerformanceFxKit_has(kit) ? kit[id] : PerformanceFxKit_default(id);
}

void PerformanceFxKit_set(uint8_t *kit, unsigned id, uint8_t value)
{
    if (!PerformanceFxKit_control(id)) return;
    const int present = PerformanceFxKit_has(kit);
    if (!present) {
        for (unsigned field = PAR_PERF_FX_DJF; field <= PAR_PERF_FX_CRS; ++field)
            kit[field] = PerformanceFxKit_default(field);
    }
    const unsigned maximum = PerformanceFxKit_max(id);
    kit[id] = value <= maximum ? value : maximum;
    if (!present) memcpy(kit + PAR_PERF_FX_TAG, "PFX1", 4);
}

#include "Performance/DuckKit.h"
enum { DUCK_OFFSET_TAG = 0xc5, MASTER_FIXED_TAG = 0x7d };

static int hasDuckKit(const uint8_t *kit)
{
    return !memcmp(kit + PAR_DUCK_TAG, "DUK2", 4) || !memcmp(kit + PAR_DUCK_TAG, "DUK1", 4);
}

static void initDuckKit(uint8_t *kit)
{
    if (!memcmp(kit + PAR_DUCK_TAG, "DUK2", 4)) return;
    if (hasDuckKit(kit)) {
        const unsigned shape = duck_kit_shape(kit);
        memset(kit + PAR_DUCK_SHAPE, 0, DUCK_TARGET_COUNT);
        kit[PAR_DUCK_SHAPE] = shape;
        memcpy(kit + PAR_DUCK_TAG, "DUK2", 4);
        return;
    }
    memset(kit + PAR_DUCK_TAG, 0, END_OF_SOUND_PARAMETERS - PAR_DUCK_TAG);
    kit[PAR_DUCK_BPM_LO] = DUCK_BPM_DEFAULT;
    memcpy(kit + PAR_DUCK_TAG, "DUK2", 4);
}

unsigned duck_kit_source(const uint8_t *kit)
{
    return hasDuckKit(kit) && kit[PAR_DUCK_SOURCE] <= 12 ? kit[PAR_DUCK_SOURCE] : 0;
}
unsigned duck_kit_mode(const uint8_t *kit)
{
    return hasDuckKit(kit) && kit[PAR_DUCK_MODE] == 1;
}
unsigned duck_kit_bpm(const uint8_t *kit)
{
    unsigned bpm = kit[PAR_DUCK_BPM_LO] | ((unsigned)kit[PAR_DUCK_BPM_HI] << 8);
    return hasDuckKit(kit) && bpm >= 30 && bpm <= 300 ? bpm : DUCK_BPM_DEFAULT;
}

static unsigned duckTargetValue(const uint8_t *kit, unsigned first, unsigned target)
{
    if (target >= DUCK_TARGET_COUNT || !hasDuckKit(kit)) return 0;
    unsigned value = kit[first + target];
    return value <= 100 ? value : 100;
}
unsigned duck_kit_depth(const uint8_t *kit, unsigned target)
{
    return duckTargetValue(kit, PAR_DUCK_DEPTH, target);
}
unsigned duck_kit_shape(const uint8_t *kit)
{
    // DUK1 had one shape per lane. Prefer the first audible lane in panel order.
    if (!memcmp(kit + PAR_DUCK_TAG, "DUK1", 4)) {
        for (unsigned lane = 0; lane < DUCK_TARGET_COUNT; ++lane)
            if (duck_kit_depth(kit, lane)) return duckTargetValue(kit, PAR_DUCK_SHAPE, lane);
        return 0;
    }
    return duckTargetValue(kit, PAR_DUCK_SHAPE, 0);
}
int duck_kit_offset(const uint8_t *kit)
{
    if (memcmp(kit + PAR_DUCK_TAG, "DUK2", 4) || kit[PAR_DUCK_OFFSET_TAG] != DUCK_OFFSET_TAG) return 0;
    const unsigned raw = kit[PAR_DUCK_OFFSET];
    if (raw <= DUCK_OFFSET_MAX) return (int)raw;
    if (raw >= 256 - DUCK_OFFSET_MAX) return (int)raw - 256;
    return 0;
}

void duck_kit_set_source(uint8_t *kit, unsigned source)
{
    if (source > 12) return;
    initDuckKit(kit);
    kit[PAR_DUCK_SOURCE] = source;
}
void duck_kit_set_mode(uint8_t *kit, unsigned mode)
{
    if (mode > 1) return;
    initDuckKit(kit);
    kit[PAR_DUCK_MODE] = mode;
}
void duck_kit_set_bpm(uint8_t *kit, unsigned bpm)
{
    if (bpm < 30 || bpm > 300) return;
    initDuckKit(kit);
    kit[PAR_DUCK_BPM_LO] = bpm & 255;
    kit[PAR_DUCK_BPM_HI] = bpm >> 8;
}
static void setDuckTarget(uint8_t *kit, unsigned first, unsigned target, unsigned value)
{
    if (target >= DUCK_TARGET_COUNT || value > 100) return;
    initDuckKit(kit);
    kit[first + target] = value;
}
void duck_kit_set_depth(uint8_t *kit, unsigned target, unsigned depth)
{
    setDuckTarget(kit, PAR_DUCK_DEPTH, target, depth);
}
void duck_kit_set_shape(uint8_t *kit, unsigned shape)
{
    setDuckTarget(kit, PAR_DUCK_SHAPE, 0, shape);
}

void duck_kit_set_offset(uint8_t *kit, int offset)
{
    if (offset < -DUCK_OFFSET_MAX || offset > DUCK_OFFSET_MAX) return;
    initDuckKit(kit);
    kit[PAR_DUCK_OFFSET] = (uint8_t)offset;
    kit[PAR_DUCK_OFFSET_TAG] = DUCK_OFFSET_TAG;
}

static unsigned fixedMasterValue(const uint8_t *kit, unsigned id, unsigned maximum)
{
    if (kit[PAR_MASTER_FIXED_TAG] != MASTER_FIXED_TAG ||
        memcmp(kit + PAR_DUCK_TAG, "DUK2", 4)) return 0;
    return kit[id] <= maximum ? kit[id] : 0;
}

static void setFixedMasterValue(uint8_t *kit, unsigned id, unsigned value, unsigned maximum)
{
    if (value > maximum) return;
    initDuckKit(kit);
    if (kit[PAR_MASTER_FIXED_TAG] != MASTER_FIXED_TAG) {
        kit[PAR_DUCK_MASTER_DEPTH] = kit[PAR_DUCK_EXCLUDE] = kit[PAR_MASTER_FIXED_CRS] = 0;
        kit[PAR_MASTER_FIXED_TAG] = MASTER_FIXED_TAG;
    }
    kit[id] = value;
}

unsigned duck_kit_master_depth(const uint8_t *kit)
{
    return fixedMasterValue(kit, PAR_DUCK_MASTER_DEPTH, 100);
}

unsigned duck_kit_exclude(const uint8_t *kit)
{
    return fixedMasterValue(kit, PAR_DUCK_EXCLUDE, 6);
}

void duck_kit_set_master_depth(uint8_t *kit, unsigned depth)
{
#if defined(FREAKIT_SAFE) && FREAKIT_SAFE < 3
    if (depth) return;
#endif
    setFixedMasterValue(kit, PAR_DUCK_MASTER_DEPTH, depth, 100);
}

void duck_kit_set_exclude(uint8_t *kit, unsigned voice)
{
    setFixedMasterValue(kit, PAR_DUCK_EXCLUDE, voice, 6);
}

/* Last two reserved DUK2 bytes. Untagged kits keep the original signal path. */
enum { MASTER_DRIVE_TAG = 0xd7 };
_Static_assert(PAR_MASTER_DRIVE_TAG + 1 == END_OF_SOUND_PARAMETERS, "DUK2 size");
unsigned MasterFxKit_drive(const uint8_t *kit)
{
    if (kit[PAR_MASTER_DRIVE_TAG] != MASTER_DRIVE_TAG ||
        memcmp(kit + PAR_DUCK_TAG, "DUK2", 4)) return 0;
    return kit[PAR_MASTER_FIXED_DRV] <= 100 ? kit[PAR_MASTER_FIXED_DRV] : 0;
}

void MasterFxKit_set_drive(uint8_t *kit, unsigned amount)
{
    if (amount > 100) return;
    initDuckKit(kit);
    kit[PAR_MASTER_FIXED_DRV] = amount;
    kit[PAR_MASTER_DRIVE_TAG] = MASTER_DRIVE_TAG;
}

unsigned MasterFxKit_crush(const uint8_t *kit)
{
    return fixedMasterValue(kit, PAR_MASTER_FIXED_CRS, 100);
}

void MasterFxKit_set_crush(uint8_t *kit, unsigned amount)
{
    setFixedMasterValue(kit, PAR_MASTER_FIXED_CRS, amount, 100);
}

int MasterFxKit_fixed_id(unsigned column)
{
    static const int ids[] = {PAR_MASTER_FIXED_CRS, PAR_DUCK_MASTER_DEPTH, PAR_MASTER_FIXED_DRV};
    return column < 3 ? ids[column] : -1;
}

int MasterFxKit_is_fixed(unsigned id)
{
    return id == PAR_MASTER_FIXED_CRS || id == PAR_DUCK_MASTER_DEPTH || id == PAR_MASTER_FIXED_DRV;
}

unsigned MasterFxKit_fixed_get(const uint8_t *kit, unsigned id)
{
    if (id == PAR_MASTER_FIXED_CRS) return MasterFxKit_crush(kit);
    if (id == PAR_DUCK_MASTER_DEPTH) return duck_kit_master_depth(kit);
    return id == PAR_MASTER_FIXED_DRV ? MasterFxKit_drive(kit) : 0;
}

void MasterFxKit_fixed_set(uint8_t *kit, unsigned id, unsigned value)
{
    if (id == PAR_MASTER_FIXED_CRS) MasterFxKit_set_crush(kit, value);
    else if (id == PAR_DUCK_MASTER_DEPTH) duck_kit_set_master_depth(kit, value);
    else if (id == PAR_MASTER_FIXED_DRV) MasterFxKit_set_drive(kit, value);
}

/* Short stock kits predate STR. Their compressor ratio is unrelated to Delay. */
int FxKit_stockStereo(const uint8_t *kit, unsigned count)
{
    return (count == PAR_CV_DEST_1 || count == 264) && kit[PAR_FX_TYPE] == FX_DELAY
           ? PAR_FX_RATIO : -1;
}

void FxKit_clearInvalid(uint8_t *kit, unsigned count)
{
#ifdef FREAKIT_EURO_STANDARD
    if (count >= PAR_FX_KIT_TAG) {
        for (unsigned ch = 0; ch < 6; ++ch) {
            uint8_t *voice = kit + PAR_RACK_VALUES + 32 * ch;
            if (rack_engine(kit, ch) == MH_ENGINE && voice[MH_LEVEL_TAG_BYTE] != MH_LEVEL_TAG) {
                voice[MH_OPEN_VOL] = voice[MH_CLOSED_VOL] = 100;
                voice[MH_LEVEL_TAG_BYTE] = MH_LEVEL_TAG;
            }
        }
    }
#endif
    const int legacyStereo = FxKit_stockStereo(kit, count);
    if (legacyStereo >= 0) kit[legacyStereo] = 0;
	if (count < PAR_FX_C_TAG || !FxKit_hasExtension(kit))
		memset(kit + PAR_FX_KIT_TAG, 0, PAR_FX_C_TAG - PAR_FX_KIT_TAG);
	if (count < PAR_FILTER_ENV_TAG || !FxKit_hasThird(kit))
		memset(kit + PAR_FX_C_TAG, 0, PAR_FILTER_ENV_TAG - PAR_FX_C_TAG);
    const int hasEnvelope = count >= PAR_MATRIX_TAG && FilterEnvKit_has(kit);
    if (!hasEnvelope) memset(kit + PAR_FILTER_ENV_TAG, 0, 4);
    for (unsigned id = PAR_FILTER_ENV_VALUES; id < PAR_MATRIX_TAG; ++id) {
        const unsigned maximum = FilterEnvKit_max(id);
        kit[id] = hasEnvelope ? (kit[id] <= maximum ? kit[id] : maximum) : FilterEnvKit_default(id);
    }
    if (count < PAR_FX_DIRECT_TAG || memcmp(kit + PAR_MATRIX_TAG, "MOD1", 4))
        memset(kit + PAR_MATRIX_TAG, 0, PAR_FX_DIRECT_TAG - PAR_MATRIX_TAG);
    if (count < PAR_CUTOFF_OFFSET_TAG || !FxKit_hasDirect(kit)) {
        memset(kit + PAR_FX_DIRECT_TAG, 0, PAR_CUTOFF_OFFSET_TAG - PAR_FX_DIRECT_TAG);
    } else {
        for (unsigned id = PAR_FX_B_MIX; id <= PAR_FX_C_BYPASS; ++id)
            kit[id] = FxKit_preview(id, kit[id]);
    }
    const int hasOffset = count >= PAR_PERF_FX_TAG && CutoffOffsetKit_has(kit);
    if (!hasOffset) memset(kit + PAR_CUTOFF_OFFSET_TAG, 0, 4);
    for (unsigned id = PAR_CUTOFF_OFFSET_VALUES; id < PAR_PERF_FX_TAG; ++id)
        kit[id] = hasOffset ? (kit[id] <= 200 ? kit[id] : 200) : 100;

    const int hasPerformanceFx = count >= PAR_MASTER_FX_TAG && PerformanceFxKit_has(kit);
    if (!hasPerformanceFx) memset(kit + PAR_PERF_FX_TAG, 0, 4);
    for (unsigned id = PAR_PERF_FX_DJF; id <= PAR_PERF_FX_CRS; ++id) {
        const unsigned maximum = PerformanceFxKit_max(id);
        kit[id] = hasPerformanceFx ? (kit[id] <= maximum ? kit[id] : maximum) : PerformanceFxKit_default(id);
    }
    if (count < END_OF_SOUND_PARAMETERS || !hasDuckKit(kit))
        memset(kit + PAR_DUCK_TAG, 0, END_OF_SOUND_PARAMETERS - PAR_DUCK_TAG);
    else initDuckKit(kit);
    if (count < PAR_DUCK_TAG || !MasterFxKit_has(kit)) {
        memset(kit + PAR_MASTER_FX_TAG, 0, PAR_DUCK_TAG - PAR_MASTER_FX_TAG);
    } else {
        for (unsigned slot = 0; slot < LXR_MASTER_SLOTS; ++slot)
            if (lxr_master_fx_definition(MasterFxKit_type(kit, slot)))
                MasterFxKit_set_value(kit, slot, MasterFxKit_value(kit, slot));
    }
}

unsigned FxKit_size(const uint8_t *kit)
{
    if (hasDuckKit(kit)) return END_OF_SOUND_PARAMETERS;
    if (MasterFxKit_has(kit)) return PAR_DUCK_TAG;
    if (PerformanceFxKit_has(kit)) return PAR_MASTER_FX_TAG;
    if (CutoffOffsetKit_has(kit)) return PAR_PERF_FX_TAG;
    if (FxKit_hasDirect(kit)) return PAR_CUTOFF_OFFSET_TAG;
    if (kit[PAR_MATRIX_TAG] == 'M') return PAR_FX_DIRECT_TAG;
    if (FilterEnvKit_has(kit)) return PAR_MATRIX_TAG;
	if (memcmp(kit + PAR_RACK_TAG, "LXR1", 4)) return PAR_RACK_TAG;
	if (!FxKit_hasExtension(kit)) return PAR_FX_KIT_TAG;
	return FxKit_hasThird(kit) ? PAR_FILTER_ENV_TAG : PAR_FX_C_TAG;
}

int FxKit_control(unsigned id)
{
	return FxKit_directControl(id) || (id >= PAR_SEND_A && id < PAR_FX_C_TAG) ||
	       (id >= PAR_SEND_C && id < PAR_FILTER_ENV_TAG);
}

static unsigned equivalentBId(unsigned id)
{
	return id >= PAR_FX_C_TYPE && id < PAR_FILTER_ENV_TAG
	       ? PAR_FX_B_TYPE + (id - PAR_FX_C_TYPE) : id;
}

uint8_t FxKit_default(unsigned id)
{
	switch (equivalentBId(id)) {
	case PAR_FX_B_MIX:
	case PAR_FX_C_MIX:
	case PAR_FX_A_RETURN:
	case PAR_FX_B_RETURN: return 100;
	case PAR_FX_B_P1: return 32;
	case PAR_FX_B_P2: return 65;
	case PAR_FX_B_P3: return 100;
	case PAR_FX_B_P4: return 40;
	default: return 0;
	}
}

uint8_t FxKit_preview(unsigned id, uint8_t raw)
{
	if ((id >= PAR_SEND_A && id <= PAR_FX_A_RETURN) ||
	    (id >= PAR_SEND_C && id < PAR_FX_C_TYPE)) return raw > 100 ? 100 : raw;
	switch (equivalentBId(id)) {
	case PAR_FX_A_PARALLEL: return raw != 0;
	case PAR_FX_TYPE:
	case PAR_FX_B_TYPE: return FxBus_module(raw) ? raw : FX_OFF;
	case PAR_FX_B_ROUTING: return raw <= MIXER_ROUTING_DAC2_R ? raw : MIXER_ROUTING_DAC1_STEREO;
	case PAR_FX_B_MIX:
    case PAR_FX_C_MIX:
    case PAR_FX_B_RETURN: return raw > 100 ? 100 : raw;
    case PAR_FX_A_BYPASS:
    case PAR_FX_B_BYPASS:
    case PAR_FX_C_BYPASS: return raw != 0;
	case PAR_FX_B_DIST_TYPE: return raw <= DISTORTION_RAT ? raw : DISTORTION_TUBE;
	case PAR_FX_B_RATIO: return raw < 6 ? raw : 0;
	case PAR_FX_B_WAVE: return raw < NUM_OSC_WAVEFORMS ? raw : SINE;
	case PAR_FX_B_DELAY_TYPE: return raw <= DELAY_PINGPONG ? raw : DELAY_NORMAL;
	default: return raw > 127 ? 127 : raw;
	}
}

uint8_t FxKit_get(const uint8_t *kit, unsigned id)
{
    if (FxKit_directControl(id))
        return FxKit_hasDirect(kit) ? kit[id] : FxKit_default(id);
	return FxKit_control(id) &&
	       (id >= PAR_SEND_C ? FxKit_hasThird(kit) : FxKit_hasExtension(kit))
	       ? kit[id] : FxKit_default(id);
}

int FxKit_enablesParallelA(unsigned id, unsigned value)
{
	return id >= PAR_SEND_A && id < PAR_SEND_B && value != 0;
}

void FxKit_set(uint8_t *kit, unsigned id, uint8_t value)
{
#ifdef FREAKIT_SAFE
    if (!rack_value_allowed(kit, id, value)) return;
#endif
	if (!FxKit_control(id)) return;
    if ((id == PAR_FX_B_TYPE || id == PAR_FX_C_TYPE) &&
        (value > FX_REVERB || !(FxKit_typeMask(kit, id) & (1u << value)))) return;
    if (FxKit_directControl(id)) {
        FxKit_enableDirect(kit);
        kit[id] = FxKit_preview(id, value);
        return;
    }
	if (!FxKit_hasExtension(kit)) {
		if (memcmp(kit + PAR_RACK_TAG, "LXR1", 4)) {
			memset(kit + PAR_RACK_TAG, 0, PAR_FX_KIT_TAG - PAR_RACK_TAG);
			memcpy(kit + PAR_RACK_TAG, "LXR1", 4);
		}
		memset(kit + PAR_FX_KIT_TAG, 0, PAR_FILTER_ENV_TAG - PAR_FX_KIT_TAG);
		for (unsigned control = PAR_SEND_A; control < PAR_FX_C_TAG; ++control)
			kit[control] = FxKit_default(control);
		/* Publish a complete FX01 block, even when the first edit is on C. */
		memcpy(kit + PAR_FX_KIT_TAG, "FX01", 4);
	}
	if (id >= PAR_SEND_C && !FxKit_hasThird(kit)) {
		for (unsigned control = PAR_SEND_C; control < PAR_FILTER_ENV_TAG; ++control)
			kit[control] = FxKit_default(control);
		kit[id] = value;
		memcpy(kit + PAR_FX_C_TAG, "FXC1", 4);
		return;
	}
	kit[id] = value;
	if (FxKit_enablesParallelA(id, value)) kit[PAR_FX_A_PARALLEL] = 1;
}

unsigned FxKit_originalId(unsigned id)
{
	static const uint16_t ids[] = {
		PAR_FX_TYPE, PAR_FX_ROUTING, PAR_FX_DRY_WET, PAR_FX_DIST_TYPE,
		PAR_FX_P1, PAR_FX_P2, PAR_FX_P3, PAR_FX_P4,
		PAR_FX_RATIO, PAR_FX_WAVE, PAR_FX_DELAY_TYPE
	};
	const unsigned b = equivalentBId(id);
	return b >= PAR_FX_B_TYPE && b < PAR_FX_C_TAG ? ids[b - PAR_FX_B_TYPE] : id;
}

unsigned FxKit_busId(unsigned bus, unsigned originalId)
{
	if (!bus) return originalId;
	for (unsigned id = PAR_FX_B_TYPE; id < PAR_FX_C_TAG; ++id) {
		if (FxKit_originalId(id) == originalId)
			return bus == 2 ? PAR_FX_C_TYPE + id - PAR_FX_B_TYPE : id;
	}
	return originalId;
}

/* The same kit byte is free in the Delay algorithm on each bus. */
int FxKit_delayBus(const uint8_t *kit, unsigned id)
{
    const int bus = id == PAR_FX_P1 ? 0 : id == PAR_FX_B_P1 ? 1 :
        id == PAR_FX_C_TYPE + (PAR_FX_B_P1 - PAR_FX_B_TYPE) ? 2 : -1;
    return bus >= 0 && kit[FxKit_busId(bus, PAR_FX_TYPE)] == FX_DELAY ? bus : -1;
}

int FxKit_stereoBus(unsigned id)
{
    if (id == PAR_FX_RATIO) return 0;
    if (id == PAR_FX_B_RATIO) return 1;
    if (id == PAR_FX_C_TYPE + (PAR_FX_B_RATIO - PAR_FX_B_TYPE)) return 2;
    return -1;
}

int FxKit_isDelayStereo(const uint8_t *kit, unsigned id)
{
    const int bus = FxKit_stereoBus(id);
    return bus >= 0 && kit[FxKit_busId(bus, PAR_FX_TYPE)] == FX_DELAY;
}

/* Raw panel values, indexed by algorithm. Only explicit assignment and reset
   use these. Decoding a kit, live automation and preset replay never do. */
static const uint8_t sendDefaults[][4] = {
    [FX_OFF] = {0},
    [FX_DISTORTION] = {28, 64, 82, 64},
    [FX_RING] = {40},
    [FX_COMPRESSOR] = {7, 62, 99, 12},
    [FX_DELAY] = {80, 98, 105, 50},
    [FX_REVERB] = {24, 84, 16, SEND_REVERB_DEFAULT_SIZE}
};

int FxKit_algorithmDefault(const uint8_t *kit, unsigned id)
{
    for (unsigned bus = 0; bus < 3; ++bus) {
        const unsigned type = kit[FxKit_busId(bus, PAR_FX_TYPE)];
        if (type >= sizeof sendDefaults / sizeof sendDefaults[0]) continue;
        const unsigned first = FxKit_busId(bus, PAR_FX_P1);
        if (id >= first && id < first+4) return sendDefaults[type][id-first];
        if (id == FxKit_busId(bus, PAR_FX_RATIO)) return type == FX_COMPRESSOR ? 2 : 0;
        if (id == FxKit_busId(bus, PAR_FX_DIST_TYPE) || id == FxKit_busId(bus, PAR_FX_WAVE) ||
            id == FxKit_busId(bus, PAR_FX_DELAY_TYPE)) return 0;
        if (id == FxKit_mixId(bus)) return 100;
    }
    return -1;
}

int FxKit_assign(uint8_t *kit, unsigned id, unsigned type)
{
    if (type >= sizeof sendDefaults / sizeof sendDefaults[0] ||
        !(FxKit_typeMask(kit, id) & (1u << type))) return 0;
    for (unsigned bus = 0; bus < 3; ++bus) {
        if (id != FxKit_busId(bus, PAR_FX_TYPE)) continue;
        if (bus) FxKit_set(kit, id, type);
        else kit[id] = type;
        FxKit_enableDirect(kit);
        static const unsigned controls[] = {PAR_FX_DIST_TYPE, PAR_FX_P1, PAR_FX_P2, PAR_FX_P3,
                                           PAR_FX_P4, PAR_FX_RATIO, PAR_FX_WAVE, PAR_FX_DELAY_TYPE};
        for (unsigned i = 0; i < sizeof controls / sizeof controls[0]; ++i) {
            unsigned field = FxKit_busId(bus, controls[i]);
            kit[field] = FxKit_algorithmDefault(kit, field);
        }
        kit[FxKit_mixId(bus)] = 100;
        return 1;
    }
    return 0;
}

const char *FxKit_initEmpty(uint8_t *kit)
{
#ifdef FREAKIT_EURO_STANDARD
    static const uint8_t avDefault[] = {
#include "AvDefaultKit.inc"
    };
    _Static_assert(sizeof avDefault == END_OF_SOUND_PARAMETERS, "Review empty kit format");
    memcpy(kit, avDefault, sizeof avDefault);
    FxKit_clearInvalid(kit, sizeof avDefault);
    return "AVdefaul";
#else
    FxKit_initDefaults(kit);
    return "Initkit";
#endif
}

void FxKit_initDefaults(uint8_t *kit)
{
    FxKit_set(kit, PAR_FX_C_RETURN, 100);
    for (unsigned i = 0; i < 6; ++i)
        kit[PAR_SEND_A+i] = kit[PAR_SEND_B+i] = kit[PAR_SEND_C+i] = 0;
    kit[PAR_FX_A_RETURN] = kit[PAR_FX_B_RETURN] = 100;
    kit[PAR_FX_B_TYPE] = kit[PAR_FX_C_TYPE] = FX_OFF;
    FxKit_assign(kit, PAR_FX_TYPE, FX_DELAY);
#ifdef FREAKIT_SAFE
    kit[PAR_FILTER_TYPE_5] = kit[PAR_FILTER_TYPE_6] = FILTER_OFF - 1;
#ifdef FREAKIT_EURO_STANDARD
    rack_assign(kit, 0, TKC_ENGINE);
    rack_assign(kit, 1, ASB_ENGINE);
    /* Keep the native Drum 3 on voice 3. */
    rack_assign(kit, 3, ACP_ENGINE);
    rack_assign(kit, 4, RACK_CHOICE_CLAP4);
    rack_assign(kit, 5, MH_ENGINE);
    duck_kit_set_source(kit, 1);
#else
    rack_assign(kit, 2, rack_flexible_layout() ? RACK_CHOICE_CLAP4 : ACP_ENGINE);
#endif
    FxKit_assign(kit, PAR_FX_B_TYPE, FX_REVERB);
#else
    FxKit_assign(kit, PAR_FX_B_TYPE, FX_DISTORTION);
    FxKit_assign(kit, PAR_FX_C_TYPE, FX_REVERB);
#endif
    MasterFxKit_materialize(kit);
    for (unsigned i = 0; i < LXR_MASTER_SLOTS; ++i) {
        const unsigned requested = i == 2 ? LXR_MASTER_OFF : LXR_MASTER_DJ_FILTER+i;
        const unsigned type = lxr_master_fx_definition(requested) ? requested : LXR_MASTER_OFF;
        MasterFxKit_set_type(kit, i, type);
        MasterFxKit_set_value(kit, i, lxr_master_fx_definition(type)->neutral);
    }
    kit[PAR_VOICE_DECIMATION_ALL] = 127;
}

void FxBus_initInstance(FxBus *bus, __fp16 *buffer, uint8_t resetHistory)
{
	memset(bus, 0, sizeof(*bus));
	bus->delay.buffer = buffer;
	bus->delay.clearedOnReset = resetHistory;
#ifdef FREAKIT_DESKTOP_DELAY
    // Only syncParallel's normalized B input and reset-on-type-change
    // lifecycle can use the packed ring. A may resume a suspended echo.
    bus->delay.packedHistory = buffer == delayBufferB;
#endif
	Distortion_init(&bus->distortion);
	Ringmod_init(&bus->ringmod);
	Compressor_init(&bus->compressor);
	Delay_init(&bus->delay);
}

void FxBus_init(void)
{
	memset(FX_BUFFER, 0, sizeof(FX_BUFFER));
	FxBus_initInstance(&fxBus, FX_BUFFER, 0);
	FxBus_initInstance(&fxBusB, delayBufferB, 1);
#ifndef EURO_OMIT_C_HISTORY
    FxBus_initInstance(&fxBusC, delayBufferC, 1);
#endif
	memset(appliedB, 0xff, sizeof(appliedB));
#ifndef EURO_OMIT_C_HISTORY
    memset(appliedC, 0xff, sizeof(appliedC));
#elif !defined(FREAKIT_DESKTOP_AB)
    fxBusC.fxType = FX_OFF;
    fxBusC.audioRouting = MIXER_ROUTING_DAC1_STEREO;
#endif
}

static int16_t *FxBus_output(unsigned routing, int16_t *outL, int16_t *outR,
                             int16_t *outL2, int16_t *outR2)
{
	switch (routing) {
	case MIXER_ROUTING_DAC2_STEREO:
	case MIXER_ROUTING_DAC2_L: return outL;
	case MIXER_ROUTING_DAC2_R: return outR;
	case MIXER_ROUTING_DAC1_R: return outR2;
	default: return outL2;
	}
}

void FxBus_mixDirectDry(unsigned routing, const int16_t *input, float left, float right, float gain,
                        int16_t *outL, int16_t *outR, int16_t *outL2, int16_t *outR2,
                        unsigned size)
{
    int16_t *out = FxBus_output(routing, outL, outR, outL2, outR2);
    if (routing < MIXER_ROUTING_DAC1_L) {
        left *= gain;
        right *= gain;
        for (unsigned i = 0; i < size; ++i) {
            uint32_t previous;
            memcpy(&previous, out + i * 2, sizeof(previous));
            const uint32_t sample = __PKHBT((int16_t)(input[i] * left), (int16_t)(input[i] * right), 16);
            const uint32_t sum = __QADD16(previous, sample);
            memcpy(out + i * 2, &sum, sizeof(sum));
        }
    } else {
        for (unsigned i = 0; i < size; ++i)
            out[i * 2] = __SSAT(out[i * 2] + (int16_t)(input[i] * gain), 16);
    }
}

static void FxBus_processTo(FxBus *bus, int16_t *fxBuffer, int16_t *out,
                            unsigned size, uint8_t channels, float mix)
{
	int16_t *out2 = channels == 2 ? out + 1 : NULL;

	switch(bus->fxType)
	{
	default:
	case FX_OFF:
		{
			if(channels == 2)
			{
				int32_t* stereoIn = (int32_t*)fxBuffer;
				int32_t* stereoOut = (int32_t*)out;

				for(uint8_t i=0;i<size;i++)
				{
					//add stereo samples using SIMD
					*stereoOut = __QADD16(*stereoOut, *stereoIn);
					stereoOut++;
					stereoIn++;
				}
			}
			else
			{
				int32_t* in = (int32_t*)fxBuffer;
				for(uint8_t i=0;i<size;i++)
				{
					*out =  __QADD16(*out, *in);
					out +=2;
					in++;

				}
			}
		}
		break;

	case FX_DISTORTION:
		Distortion_process(&bus->distortion, fxBuffer, out, out2, size, channels, mix);
		break;

	case FX_RING:
		Ringmod_process(&bus->ringmod, fxBuffer, out, out2, size, channels, mix);
		break;

	case FX_COMPRESSOR:
		Compressor_process(&bus->compressor, fxBuffer, out, out2, size, channels, mix);
		break;

	case FX_DELAY:
		if(bus->delay.delayType == DELAY_NORMAL)
		{
			Delay_process(&bus->delay, fxBuffer, out, out2, size, channels, mix);
		}
		else
		{
			Delay_processPingPong(&bus->delay, fxBuffer, out, out2, size, channels, mix);
		}
		break;
    case FX_REVERB:
        SendReverb_process(&bus->reverb, fxBuffer, out, size, channels, mix);
        break;

	}

}

void FxBus_process(int16_t *input, int16_t *outL, int16_t *outR,
                   int16_t *outL2, int16_t *outR2, uint32_t size)
{
	const uint8_t channels = fxBus.audioRouting < MIXER_ROUTING_DAC1_L ? 2 : 1;
#ifdef LXR_MAC_RETURN_MIXER
    if (!LxrReturn_busAudible(0)) {
        _Alignas(4) int16_t silentOutput[OUTPUT_DMA_SIZE * 2] = {0};
        FxBus_processTo(&fxBus, input, silentOutput, size, channels, fxBus.dryWet);
        return;
    }
#endif
	int16_t *out = FxBus_output(fxBus.audioRouting, outL, outR, outL2, outR2);
	FxBus_processTo(&fxBus, input, out, size, channels, fxBus.dryWet);
}

void FxBus_mixReturn(unsigned routing, const int16_t *input, int16_t *outL, int16_t *outR,
                     int16_t *outL2, int16_t *outR2, unsigned size, unsigned level)
{
	if (!level) return;
	int16_t *out = FxBus_output(routing, outL, outR, outL2, outR2);
    const unsigned channels = routing < MIXER_ROUTING_DAC1_L ? 2 : 1;
    if (level == 100 && channels == 2) {
        for (unsigned i = 0; i < size * 2; i += 2) {
            uint32_t dryPair, wetPair;
            memcpy(&dryPair, out + i, sizeof(dryPair));
            memcpy(&wetPair, input + i, sizeof(wetPair));
            const uint32_t sum = __QADD16(dryPair, wetPair);
            memcpy(out + i, &sum, sizeof(sum));
        }
        return;
    }
    const float gain = level * 0.01f;
	for (unsigned i = 0; i < size * 2; i += 2) {
		out[i] = __SSAT(out[i] + (int16_t)(input[i] * gain), 16);
		if (channels == 2) out[i + 1] = __SSAT(out[i + 1] + (int16_t)(input[i + 1] * gain), 16);
	}
}

void FxBus_renderWet(FxBus *bus, int16_t *input, int16_t *outL, int16_t *outR,
                     int16_t *outL2, int16_t *outR2, unsigned size, unsigned level)
{
	if (bus->fxType == FX_OFF || bus->fxType > FX_REVERB) return;
#ifdef FREAKIT_RETURN_SENDS
    const unsigned source = bus == &fxBus ? 0 : bus == &fxBusB ? 1 : 2;
#endif
#ifndef LXR_MAC_RETURN_MIXER
    if (
#ifdef FREAKIT_RETURN_SENDS
        !return_send_strip(source) &&
#endif
#ifdef FREAKIT_DUCKING
        !duck_active(bus == &fxBus ? 6 : bus == &fxBusB ? 7 : 8) &&
#endif
        bus->fxType == FX_REVERB && level == 100 && bus->audioRouting < MIXER_ROUTING_DAC1_L) {
        int16_t *out = FxBus_output(bus->audioRouting, outL, outR, outL2, outR2);
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    const uint32_t coreStart = DWT->CYCCNT;
#endif
        SendReverb_process(&bus->reverb, input, out, size, 2, FX_WET_ONLY);
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    if (bus != &fxBusC) audioCpuProfile.parts.core[bus == &fxBusB] = DWT->CYCCNT - coreStart;
#endif
        return;
    }
#endif
	_Alignas(4) int16_t wet[OUTPUT_DMA_SIZE * 2] = {0};
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    const uint32_t coreStart = DWT->CYCCNT;
#endif
	FxBus_processTo(bus, input, wet, size, 2, FX_WET_ONLY);
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    if (bus != &fxBusC) audioCpuProfile.parts.core[bus == &fxBusB] = DWT->CYCCNT - coreStart;
#endif
#ifdef FREAKIT_DUCKING
    const unsigned target = bus == &fxBus ? 6 : bus == &fxBusB ? 7 : 8;
    if (duck_active(target)) duck_apply(target, wet, size, 2, 2);
#endif
#ifdef LXR_MAC_RETURN_MIXER
    const unsigned index = bus == &fxBus ? 0 : bus == &fxBusB ? 1 : 2;
    LxrReturn_tap(index, wet, size, level);
    if (!LxrReturn_busAudible(index)) return;
#elif defined(FREAKIT_RETURN_SENDS)
    return_send_tap(source, wet, size, level);
#endif
    /* One reverb tap on mono routes. The two diffuse tails can cancel. */
	if (bus->audioRouting >= MIXER_ROUTING_DAC1_L && bus->fxType != FX_REVERB) {
		for (unsigned i = 0; i < size * 2; i += 2)
			wet[i] = ((int32_t)wet[i] + wet[i + 1]) / 2;
	}
	FxBus_mixReturn(bus->audioRouting, wet, outL, outR, outL2, outR2, size, level);
}

void FxBus_setRatioIndex(FxBus *bus, uint8_t value)
{
    bus->ratioIndex = value;
    if (bus->fxType == FX_DELAY) Delay_setStereo(&bus->delay, value);
    else Compressor_setRatio(&bus->compressor, value);
    if (bus->fxType == FX_REVERB) SendReverb_setLowCut(&bus->reverb, value);
}

void FxBus_setType(FxBus *bus, unsigned type)
{
    if (!FxBus_module(type)) type = FX_OFF;
    if (type == bus->fxType) return;
    if (type == FX_REVERB) {
        SendReverb_init(&bus->reverb, bus->delay.buffer);
    } else if (bus->fxType == FX_REVERB) {
        Delay_resetHistory(&bus->delay);
        bus->delay.validSamples = 0;
    }
    bus->fxType = type;
    FxBus_setRatioIndex(bus, bus->ratioIndex);
}

void FxBus_updateInstance(FxBus *bus)
{
	switch(bus->fxType)
	{
	case FX_OFF:

		break;

	case FX_DISTORTION:
		Distortion_setDrive(&bus->distortion, bus->parameter[0] );
		Distortion_setParam1(&bus->distortion, bus->parameter[1] );
		Distortion_setParam2(&bus->distortion, bus->parameter[2] );
		Distortion_setParam3(&bus->distortion, bus->parameter[3] );
		break;

	case FX_RING:
		Ringmod_setFreq(&bus->ringmod, bus->parameter[0] );
		//Ringmod_setWave(&bus->ringmod, bus->parameter[1] );
		break;

	case FX_COMPRESSOR:

		Compressor_setAttack(&bus->compressor , bus->parameter[0]);
		Compressor_setRelease(&bus->compressor , bus->parameter[1]);
		Compressor_setTreshold(&bus->compressor , bus->parameter[2]);
		Compressor_setGain(&bus->compressor , bus->parameter[3]);
		break;

	case FX_DELAY:
		Delay_setRange(&bus->delay, bus->parameter[1]);
		Delay_setDelayTime(&bus->delay, bus->parameter[0]);
		Delay_setFilter(&bus->delay, bus->parameter[2]);
		Delay_setFeedback(&bus->delay, bus->parameter[3]);

		break;
    case FX_REVERB:
        SendReverb_setParameters(&bus->reverb, bus->parameter[0], bus->parameter[1], bus->parameter[2], bus->parameter[3]);
        break;
	default:
		break;
	}
}

void FxBus_updateParameter(void)
{
	FxBus_updateInstance(&fxBus);
}

static void syncParallel(FxBus *bus, __fp16 *buffer, uint8_t *applied,
                         const uint8_t *parameters, int present)
{
	if (!present) {
		bus->fxType = FX_OFF;
        bus->audioRouting = MIXER_ROUTING_DAC1_STEREO;
		applied[0] = 0xff;
		return;
	}
	uint8_t values[FX_CONFIG_SIZE];
	memcpy(values, parameters, sizeof(values));
	if (!memcmp(values, applied, sizeof(values))) return;
	#define VALUE(id) FxKit_preview(id, values[(id) - PAR_FX_B_TYPE])
	const uint8_t type = VALUE(PAR_FX_B_TYPE);
	const uint8_t mode = VALUE(PAR_FX_B_DELAY_TYPE);
	const int changedType = type != bus->fxType;
	if (changedType) FxBus_initInstance(bus, buffer, 1);
	FxBus_setType(bus, type);
	bus->audioRouting = VALUE(PAR_FX_B_ROUTING);
	const unsigned firstParameter = PAR_FX_B_DIST_TYPE - PAR_FX_B_TYPE;
	const int changedDSP = changedType || memcmp(values + firstParameter, applied + firstParameter,
	                                          sizeof(values) - firstParameter);
	memcpy(applied, values, sizeof(values));
	if (type == FX_OFF || !changedDSP) return;
	if (mode != bus->delay.delayType) {
		bus->delay.delayType = mode;
		Delay_resetHistory(&bus->delay);
	}
	bus->distortion.distortionType = VALUE(PAR_FX_B_DIST_TYPE);
	Ringmod_setWave(&bus->ringmod, VALUE(PAR_FX_B_WAVE));
	FxBus_setRatioIndex(bus, type == FX_DELAY ? values[PAR_FX_B_RATIO - PAR_FX_B_TYPE] :
                        VALUE(PAR_FX_B_RATIO));
	for (unsigned i = 0; i < 4; ++i) bus->parameter[i] = VALUE(PAR_FX_B_P1 + i) / 127.f;
	#undef VALUE
	FxBus_updateInstance(bus);
}

void FxBus_syncParallel(const uint8_t *kit, int extended, int third)
{
	syncParallel(&fxBusB, delayBufferB, appliedB, kit + PAR_FX_B_TYPE, extended);
#ifndef EURO_OMIT_C_HISTORY
	if (third || fxBusC.fxType != FX_OFF || fxBusC.audioRouting != MIXER_ROUTING_DAC1_STEREO)
		syncParallel(&fxBusC, delayBufferC, appliedC, kit + PAR_FX_C_TYPE, third);
#elif defined(FREAKIT_DESKTOP_AB)
    (void)third; // Only A and B have physical DSP state on Desktop Standard.
#else
    /* Retain the stored output even when C has no wet signal. */
    fxBusC.audioRouting = third ? FxKit_preview(PAR_FX_B_ROUTING, kit[PAR_FX_C_ROUTING])
                                : MIXER_ROUTING_DAC1_STEREO;
#endif
}

IN_ITCM_RAM void FxBus_setParameter(uint8_t idx, float value)
{
	fxBus.parameter[idx] = value;

	FxBus_updateParameter();


}


