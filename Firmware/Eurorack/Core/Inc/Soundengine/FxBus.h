/*
 * FxBus.h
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

#ifndef INC_SOUNDENGINE_FXBUS_H_
#define INC_SOUNDENGINE_FXBUS_H_

/* The Euro Standard audio engine has no renderable C bus. Keep the
   independent Desktop profile and custom firmware build configurations. */
#if defined(FREAKIT_EURO_RAM) || (defined(FREAKIT_EURO_STANDARD) && (defined(LXR_HOST_INSTANCES) || defined(FREAKIT_DESKTOP_DELAY)))
#define EURO_OMIT_C_HISTORY 1
#endif

#include "Soundengine/globals.h"
#include "Soundengine/config.h"
#include "Soundengine/DSPAudio/FX/Distortion.h"
#include "Soundengine/DSPAudio/FX/Ringmod.h"
#include "Soundengine/DSPAudio/FX/Compressor.h"
#include "Soundengine/DSPAudio/FX/Delay.h"
#include "Soundengine/DSPAudio/FX/SendReverb.h"

#include "Parameters.h"

enum FxTypeEnum
{
	FX_OFF,
	FX_DISTORTION,
	FX_RING,
	FX_COMPRESSOR,
	FX_DELAY,
	FX_REVERB
};

enum { FX_MODULE_API_VERSION = 1, FX_MODULE_MAX_CONTROLS = 6 };

typedef struct {
	const char *id;
	const char *name;
	const char *author;
	const char *license;
	uint8_t version;
	unsigned bufferBytes;
	struct { uint16_t id; const char *label; } controls[FX_MODULE_MAX_CONTROLS];
} FxModule;

const FxModule *FxBus_module(unsigned type);
unsigned FxKit_busId(unsigned bus, unsigned originalId);

typedef struct FxStruct
{

	uint8_t fxType;
	uint8_t audioRouting;
    uint8_t ratioIndex; /* Algorithm-specific selector for Compressor, Reverb or Delay. */
	float dryWet;

	float parameter[4];


	MasterDistortion distortion;
	Ringmod ringmod;
	Compressor compressor;
	Delay delay;

	SendReverb reverb;

} FxBus;

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
LXR_HOST_LINK FxBus *lxr_host_fxBus(void);
#define fxBus (*lxr_host_fxBus())
#else
extern INDTCMZ FxBus fxBus;
#endif
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
LXR_HOST_LINK FxBus *lxr_host_fxBusB(void);
#define fxBusB (*lxr_host_fxBusB())
#else
extern FxBus fxBusB;
#endif
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
LXR_HOST_LINK FxBus *lxr_host_fxBusC(void);
#define fxBusC (*lxr_host_fxBusC())
#else
extern FxBus fxBusC;
#endif

/* Raw kit controls use stable IDs and are shared by firmware and desktop. */
int FxKit_hasExtension(const uint8_t *kit);
int FxKit_hasThird(const uint8_t *kit);
int FxKit_hasDirect(const uint8_t *kit);
int FxKit_directControl(unsigned id);
unsigned FxKit_sourceRoute(const uint8_t *kit, unsigned source);
unsigned FxKit_typeMask(const uint8_t *kit, unsigned id);
int FxKit_typesAllowed(const uint8_t *kit, unsigned count);
unsigned FxKit_outputMask(const uint8_t *kit, unsigned id);
uint8_t FxKit_stepChoice(unsigned mask, uint8_t current, int delta);
static inline uint8_t FxKit_stepOutput(unsigned mask, uint8_t current, int delta)
{
    return FxKit_stepChoice(mask & 0x1ffu, current, delta);
}
int FxKit_selectsDirect(unsigned id, unsigned value);
void FxKit_enableDirect(uint8_t *kit);
void FxKit_markDirectOutput(uint8_t *kit, unsigned id, unsigned value);
unsigned FxKit_mixId(unsigned bus);
const char *FxKit_initEmpty(uint8_t *kit);
void FxKit_initDefaults(uint8_t *kit);
int FxKit_assign(uint8_t *kit, unsigned id, unsigned type);
int FxKit_algorithmDefault(const uint8_t *kit, unsigned id);
void FxKit_clearInvalid(uint8_t *kit, unsigned count);
unsigned FxKit_size(const uint8_t *kit);
int FilterEnvKit_has(const uint8_t *kit);
int CutoffOffsetKit_has(const uint8_t *kit);
int FilterEnvKit_control(unsigned id);
unsigned FilterEnvKit_max(unsigned id);
uint8_t FilterEnvKit_default(unsigned id);
uint8_t FilterEnvKit_get(const uint8_t *kit, unsigned id);
void FilterEnvKit_set(uint8_t *kit, unsigned id, uint8_t value);
int PerformanceFxKit_has(const uint8_t *kit);
int PerformanceFxKit_control(unsigned id);
unsigned PerformanceFxKit_max(unsigned id);
uint8_t PerformanceFxKit_default(unsigned id);
uint8_t PerformanceFxKit_get(const uint8_t *kit, unsigned id);
void PerformanceFxKit_set(uint8_t *kit, unsigned id, uint8_t value);
uint8_t FxKit_default(unsigned id);
uint8_t FxKit_preview(unsigned id, uint8_t raw);
uint8_t FxKit_get(const uint8_t *kit, unsigned id);
void FxKit_set(uint8_t *kit, unsigned id, uint8_t value);
int FxKit_control(unsigned id);
int FxKit_enablesParallelA(unsigned id, unsigned value);
unsigned FxKit_originalId(unsigned id);
int FxKit_delayBus(const uint8_t *kit, unsigned id);
int FxKit_stockStereo(const uint8_t *kit, unsigned count);
int FxKit_stereoBus(unsigned id);
int FxKit_isDelayStereo(const uint8_t *kit, unsigned id);
void FxBus_syncParallel(const uint8_t *kit, int extended, int third);
/* Process a block of at most OUTPUT_DMA_SIZE frames. */
void FxBus_renderWet(FxBus *bus, int16_t *input, int16_t *left, int16_t *right,
                     int16_t *left1, int16_t *right1, unsigned size, unsigned level);
void FxBus_mixReturn(unsigned routing, const int16_t *input, int16_t *left, int16_t *right,
                     int16_t *left1, int16_t *right1, unsigned size, unsigned level);

/* Add the dry share of a panned mono voice to the bus's physical output. */
void FxBus_mixDirectDry(unsigned routing, const int16_t *input, float left, float right, float gain,
                        int16_t *outL, int16_t *outR, int16_t *outL2, int16_t *outR2,
                        unsigned size);

/* buffer is caller-owned and has FX_BUFFER_SIZE + 1 samples. */
void FxBus_initInstance(FxBus *bus, __fp16 *buffer, uint8_t lazyReset);
void FxBus_updateInstance(FxBus *bus);
void FxBus_init(void);
void FxBus_process(int16_t *fxBuffer, int16_t* outL,int16_t* outR,int16_t* outL2, int16_t* outR2, uint32_t size);
void FxBus_setParameter(uint8_t idx, float value);
void FxBus_updateParameter();
void FxBus_setRatioIndex(FxBus *bus, uint8_t value);
void FxBus_setType(FxBus *bus, unsigned type);


#endif /* INC_SOUNDENGINE_FXBUS_H_ */
