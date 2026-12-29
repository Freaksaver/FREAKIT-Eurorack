/*
 * mixer.h
 *
 *  Created on: 11.04.2012
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */


#ifndef MIXER_H_
#define MIXER_H_

#include "stm32f7xx_hal.h"

#define USE_SWITCH_ROUTING 1
#define USE_DECIMATOR 1
#define USE_TRIGGERED_PAN 1

#if USE_DECIMATOR
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef float LxrHost_mixer_decimation_rate[7];
LXR_HOST_LINK LxrHost_mixer_decimation_rate *lxr_host_mixer_decimation_rate(void);
#define mixer_decimation_rate (*lxr_host_mixer_decimation_rate())
#else
extern float mixer_decimation_rate[7];		/**<sets the sample rate decimation. 0..1 = full rate*/
#endif
#endif

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef uint8_t LxrHost_mixer_audioRouting[6];
LXR_HOST_LINK LxrHost_mixer_audioRouting *lxr_host_mixer_audioRouting(void);
#define mixer_audioRouting (*lxr_host_mixer_audioRouting())
LXR_HOST_LINK volatile uint8_t *lxr_host_mixer_muteMask(void);
LXR_HOST_LINK uint8_t *lxr_host_mixer_hatOpen(void);
#define mixer_muteMask (*lxr_host_mixer_muteMask())
#define mixer_hatOpen (*lxr_host_mixer_hatOpen())
#else
extern uint8_t mixer_audioRouting[6];
extern volatile uint8_t mixer_muteMask;
extern uint8_t mixer_hatOpen;
#endif

/* The two hi-hat trigger slots share one mixer channel. */
enum { MIXER_HAT_CHANNEL = 5, MIXER_OPEN_HAT_BIT = 1u << 6 };

enum
{
	MIXER_ROUTING_DAC1_STEREO,
	MIXER_ROUTING_DAC2_STEREO,
	MIXER_ROUTING_DAC1_L,
	MIXER_ROUTING_DAC1_R,
	MIXER_ROUTING_DAC2_L,
	MIXER_ROUTING_DAC2_R,
	MIXER_ROUTING_FX_BUS, /* FX A, original kit value */
	MIXER_ROUTING_FX_B,
	MIXER_ROUTING_FX_C,
};

void mixer_init();
void  mixer_calcNextSampleBlock(int16_t* output,int16_t* output2);

#endif /* MIXER_H_ */
