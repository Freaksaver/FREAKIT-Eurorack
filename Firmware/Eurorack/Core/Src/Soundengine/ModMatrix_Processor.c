#include "Performance/Playback.h"
#include "Performance/Ducking.h"
/*
 * CV_Processor.c
 *
 *  Created on: Apr 20, 2022
 *      Author: julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */

#include <Soundengine/ModMatrix_Processor.h>
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/FxBus.h"
#include <string.h>
#include "Soundengine/config.h"
#include "Soundengine/DSPAudio/modulationNode.h"
#include "IO/adcPots.h"
#include "menu/menu.h"
#include "Soundengine/DSPAudio/CymbalVoice.h"
#include "Soundengine/DSPAudio/DrumVoice.h"
#include "Soundengine/DSPAudio/Snare.h"
#include "Soundengine/DSPAudio/HiHat.h"
#include <Soundengine/TriggerProcessor.h>

typedef struct {
    unsigned key;
    MatrixTarget target;
    uint8_t filter, fx, pan, send;
} MatrixRoute;

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    ModulationNode v_cvModulators[NUM_MOD_SLOTS];
    MatrixRoute v_routes[NUM_MOD_SLOTS];
    uint8_t v_modulatedKit[END_OF_SOUND_PARAMETERS];
} ModulationHostState;
LXR_HOST_STATE(ModulationHostState, Modulation, {
    0
})
LXR_HOST_ACCESSOR(LxrHost_cvModulators, cvModulators)
#define routes (hostState()->v_routes)
#define modulatedKit (hostState()->v_modulatedKit)
#else
static MatrixRoute routes[NUM_MOD_SLOTS];
static uint8_t modulatedKit[END_OF_SOUND_PARAMETERS];
INDTCMZ ModulationNode cvModulators[NUM_MOD_SLOTS];
#endif

void CV_Init()
{
	memset(routes, 0, sizeof(routes));
	for(uint8_t i=0;i<NUM_MOD_SLOTS;i++)
	{
		modNode_init(&cvModulators[i]);
	}
}

const uint8_t *CV_process(const uint8_t *kit, unsigned *panMask)
{
    uint8_t *overlay = NULL;
    *panMask = 0;
    /* The scratch kit may change on every block. Cache only the route
       classification, never values from a previous kit or scene. */
    int sendsReady = -1, offsetsReady = -1;
    unsigned previousChannel = 6;
    unsigned engine = 0;
    for (unsigned i = 0; i < NUM_MOD_SLOTS; ++i) {
        ModulationNode *node = &cvModulators[i];
        const unsigned amount = kit[PAR_CV_MOD_AMT_1 + i];
        if (!amount) {
            node->destination = PAR_NONE;
            continue;
        }
        const unsigned channel = i / 3;
        if (channel != previousChannel) {
            engine = rack_engine(kit, channel);
            previousChannel = channel;
        }
        const unsigned code = kit[PAR_MATRIX_TAG] == 'M' ? kit[PAR_MATRIX_VALUES + i] : MATRIX_LEGACY;
        unsigned key = 1u + engine + (code << 8) + (kit[PAR_CV_DEST_1 + i] << 16);
#ifdef FREAKIT_EURO_STANDARD
        if (engine == ACP_ENGINE && kit[PAR_RACK_VALUES + channel * 32 + ACP_SNARE_MIX])
            key |= 0x80u; /* Same engine ID, different available modulation targets. */
#endif
        MatrixRoute *route = &routes[i];
        if (route->key != key) {
            route->target = Matrix_target(channel, engine, Matrix_code(kit, i));
            const unsigned id = route->target.id;
            route->pan = id == voicePanParameter(channel);
            route->filter = FilterEnvKit_control(id);
            route->fx = FxKit_control(id);
            route->send = id == PAR_SEND_A + channel || id == PAR_SEND_B + channel ||
                          id == PAR_SEND_C + channel;
            route->key = key;
        }
        const unsigned id = route->target.id;
        /* Apply pan to the rendered block, leaving the voice's trigger-latched pan intact. */
        const unsigned pan = route->pan;
        node->destination = id <= 255 && !pan ? id : PAR_NONE;
        if (id == PAR_NONE) continue;
        float cv = 0;

		switch(kit[PAR_CV_SRC_1 + i])
		{
		case 0: //{"cv1"},
		case 1: //{"cv2"},
		case 2: //{"cv3"},
		case 3: //{"cv4"},
		case 4: //{"cv5"},
			cv = adc_getCvValue(kit[PAR_CV_SRC_1 + i]);

			break;

		case 5: //{"lf1"},
			cv = voiceArray[0].lfo.value;
			break;

		case 6: //{"lf2"},
			cv = voiceArray[1].lfo.value;
			break;
		case 7: //{"lf3"},
			cv = voiceArray[2].lfo.value;
			break;
		case 8: //{"lf4"},
			cv = snareVoice.lfo.value;
			break;
		case 9: //{"lf5"},
			cv = cymbalVoice.lfo.value;
			break;
		case 10: //{"lf6"},
			cv = hatVoice.lfo.value;
			break;

		case 11: //{"ac1"},
			cv = Trigger_getAccent(0)/127.f;//voiceArray[0].velocity;
			break;
		case 12: //{"ac2"},
			cv = Trigger_getAccent(1)/127.f;//voiceArray[1].velocity;
			break;
		case 13: //{"ac3"},
			cv = Trigger_getAccent(2)/127.f;//voiceArray[2].velocity;
			break;
		case 14: //{"ac4"},
			cv = Trigger_getAccent(3)/127.f;//snareVoice.velocity;
			break;
		case 15: //{"ac5"},
			cv = Trigger_getAccent(4)/127.f;//cymbalVoice.velocity;
			break;
		case 16: //{"ac6"}
			cv = Trigger_getAccent(5)/127.f;//hatVoice.velocity;
			break;

        case 17:
            /* Both matrix paths map [0,1] to [-1,1]. Zero attenuation must
               leave the base parameter unchanged. */
            cv = .5f + .5f * duck_modulation();
            break;
		}

        node->amount = amount / 100.f;
        if (node->destination != PAR_NONE) {
            modNode_updateValue(node, cv);
            continue;
        }
        if (pan) *panMask |= 1u << channel;

        /* Runtime values live in a scratch kit. Saved bytes, automation and
           the scene interpolation remain separate from the modulation. */
        const MatrixTarget target = route->target;
        unsigned base = kit[id];
        if (route->send && sendsReady < 0) sendsReady = FxKit_hasThird(kit);
        if (id == PAR_CUTOFF_OFFSET_VALUES + channel && offsetsReady < 0)
            offsetsReady = CutoffOffsetKit_has(kit);
        const int directSend = route->send && sendsReady == 1;
        const int directOffset = id == PAR_CUTOFF_OFFSET_VALUES + channel && offsetsReady == 1;
        if (route->filter && !directOffset) base = FilterEnvKit_get(kit, id);
        else if (route->fx && !directSend) base = FxKit_get(kit, id);
        else if (!pan && !directSend && !directOffset) {
            const int index = rack_techno_parameter_index(kit, id);
            if (index >= 0) base = rack_techno_edit_value(kit, id, index);
        }
        float value = base + (target.max - target.min) * node->amount * (cv * 2.f - 1.f);
        if (value < target.min) value = target.min;
        else if (value > target.max) value = target.max;
        if (!overlay) {
            overlay = modulatedKit;
            memcpy(overlay, kit, END_OF_SOUND_PARAMETERS);
        }
        if (directOffset) overlay[id] = (uint8_t)(value + .5f);
        else if (route->filter) FilterEnvKit_set(overlay, id, (uint8_t)(value + .5f));
        else if (route->fx) {
            if (directSend) overlay[id] = (uint8_t)(value + .5f);
            else FxKit_set(overlay, id, (uint8_t)(value + .5f));
            if (id >= PAR_SEND_A && id < PAR_SEND_A + 6) overlay[PAR_FX_A_PARALLEL] = 1;
        } else {
            if (engine == TKC_ENGINE) rack_upgrade_techno_core(overlay, channel);
            overlay[id] = (uint8_t)(value + .5f);
        }
    }
    return overlay ? overlay : kit;
}

float CV_getBpm()
{
 return 0.f;
}
