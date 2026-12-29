#ifdef FREAKIT_DUCKING
#include "Performance/Ducking.h"
#endif
#include "Performance/Playback.h"
/*
 * mixer.c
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

#include "Soundengine/DSPAudio/ChannelRack.h"
#include <Soundengine/ModMatrix_Processor.h>
#include <Soundengine/TriggerProcessor.h>
#include "Soundengine/DSPAudio/mixer.h"
#ifdef LXR_MAC_RETURN_MIXER
#include "ReturnMixer.h"
#include "DawOutput.h"
#endif
#include "Soundengine/config.h"
#include "Soundengine/AudioCodecManager.h"
#include "Soundengine/DSPAudio/CymbalVoice.h"
#include "Soundengine/DSPAudio/DrumVoice.h"
#include "Soundengine/DSPAudio/Snare.h"
#include "Soundengine/DSPAudio/HiHat.h"
#include "Soundengine/DSPAudio/BufferTools.h"
#include "Soundengine/DSPAudio/squareRootLut.h"
#include "main.h"
#include "menu/menu.h"
#include "Soundengine/FxBus.h"
#ifdef FREAKIT_RETURN_SENDS
#include "Soundengine/ReturnSends.h"
#endif
#if LXR_CPU_PROFILE
#include "Soundengine/Soundengine.h"
#endif
#include "Soundengine/MIDI/MidiVoiceControl.h"

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    uint8_t v_r2_Available;
    uint8_t v_l1_Available;
    uint8_t v_l2_Available;
    uint8_t v_r1_Available;
    uint8_t v_mixer_audioRouting[6];
    volatile uint8_t v_mixer_muteMask;
    uint8_t v_mixer_hatOpen;
    float v_mixer_decimation_rate[7];
    float v_mixer_decimation_cnt[6];
    int16_t v_mixer_voice_samples[6];
} MixerHostState;
LXR_HOST_STATE(MixerHostState, Mixer, {
    0
})
#define r2_Available (hostState()->v_r2_Available)
#define l1_Available (hostState()->v_l1_Available)
#define l2_Available (hostState()->v_l2_Available)
#define r1_Available (hostState()->v_r1_Available)
LXR_HOST_ACCESSOR(LxrHost_mixer_audioRouting, mixer_audioRouting)
LXR_HOST_ACCESSOR(volatile uint8_t, mixer_muteMask)
LXR_HOST_ACCESSOR(uint8_t, mixer_hatOpen)
LXR_HOST_ACCESSOR(LxrHost_mixer_decimation_rate, mixer_decimation_rate)
#define mixer_decimation_cnt (hostState()->v_mixer_decimation_cnt)
#define mixer_voice_samples (hostState()->v_mixer_voice_samples)
void lxr_host_enable_jacks(void) { r2_Available = l1_Available = l2_Available = r1_Available = 1; }
#else
	uint8_t r2_Available;
	uint8_t l1_Available;
	uint8_t l2_Available;
	uint8_t r1_Available;
INDTCMZ uint8_t mixer_audioRouting[6];
INDTCMZ volatile uint8_t mixer_muteMask;
INDTCMZ uint8_t mixer_hatOpen;
INDTCMZ float mixer_decimation_rate[7];		/**<sets the sample rate decimation. 0..1 = full rate*/
INDTCMZ float mixer_decimation_cnt[6];		/**<s'n'h counter for decimator*/
INDTCMZ int16_t mixer_voice_samples[6];		/**< stores the last outputted sample of the 6 voices*/
#endif





//-----------------------------------------------------------------------

//-----------------------------------------------------------------------
#if USE_DECIMATOR



#endif
//-----------------------------------------------------------------------
void mixer_init()
{
    rack_reset();
#if USE_DECIMATOR
	int i;
	for(i=0;i<6;i++)
	{
		mixer_decimation_rate[i] 	= 1;
		mixer_decimation_cnt[i] 	= 0;
		mixer_voice_samples[i] 		= 0;
		mixer_audioRouting[i]		= 0;
	}
	mixer_decimation_rate[6] 		= 1;
#endif

	FxBus_init();
}
//-----------------------------------------------------------------------
IN_ITCM_RAM void mixer_decimateBlock(const uint8_t voiceNr, int16_t* buffer)
{
	uint8_t i;
    const float phaseInc = mixer_decimation_rate[voiceNr] * mixer_decimation_rate[6];
    const float phase = mixer_decimation_cnt[voiceNr];
#ifdef LXR_HOST_INSTANCES
    if (phaseInc == 0.f && bufferTool_isSilent(buffer, OUTPUT_DMA_SIZE)) {
        /* Release a held sample when the voice ends, even at a frozen rate. */
        const int16_t held = mixer_voice_samples[voiceNr];
        if (held) {
            for (int sample = 0; sample < OUTPUT_DMA_SIZE; ++sample)
                buffer[sample] = held * (OUTPUT_DMA_SIZE - 1 - sample) / OUTPUT_DMA_SIZE;
            mixer_voice_samples[voiceNr] = 0;
        }
        return;
    }
#endif
    if (phaseInc == 1.f && phase >= 0.f && phase <= 1.f) {
        // At full rate each output equals its input. One rounded step puts the
        // fractional phase on the same float grid as the sample-by-sample loop.
        volatile float advanced = phase + 1.f;
        mixer_decimation_cnt[voiceNr] = advanced - 1.f;
        mixer_voice_samples[voiceNr] = buffer[OUTPUT_DMA_SIZE - 1];
        return;
    }
	for(i=0;i<OUTPUT_DMA_SIZE;i++)
	{
		mixer_decimation_cnt[voiceNr] += phaseInc;
		if(mixer_decimation_cnt[voiceNr] >= 1.f)
		{
			mixer_decimation_cnt[voiceNr] -= 1.f;
			mixer_voice_samples[voiceNr] = buffer[i];

		}
		buffer[i] = mixer_voice_samples[voiceNr];
	}
}
//#pragma GCC push_options
//#pragma GCC optimize ("O0")
//-----------------------------------------------------------------------
/*IN_ITCM_RAM*/ uint8_t mixer_checkOutJackAvailable(uint8_t dest)
{
	//read input pins
	//TODO move pin reading in low priority idle loop
	/*
	 #define switch_l1_Pin GPIO_PIN_6
#define switch_l1_GPIO_Port GPIOD
#define switch_r1_Pin GPIO_PIN_7
#define switch_r1_GPIO_Port GPIOD
#define switch_l2_Pin GPIO_PIN_3
#define switch_l2_GPIO_Port GPIOB
#define switch_r2_Pin GPIO_PIN_4
#define switch_r2_GPIO_Port GPIOB
	 */


	//return MIXER_ROUTING_DAC2_STEREO;

	switch(dest)
	{
		case MIXER_ROUTING_FX_BUS:
			return MIXER_ROUTING_FX_BUS;
			break;

		case MIXER_ROUTING_DAC1_STEREO:
			if(r1_Available && l1_Available) {
				return MIXER_ROUTING_DAC1_STEREO;
			} else
			if (r2_Available && l2_Available) {
				return MIXER_ROUTING_DAC2_STEREO;
			}
			else if(r1_Available) {
				return MIXER_ROUTING_DAC1_R;
			}else if(l1_Available) {
				return MIXER_ROUTING_DAC1_L;
			} else
			if (r2_Available) {
				return MIXER_ROUTING_DAC2_R;
			}else
			if (l2_Available) {
				return MIXER_ROUTING_DAC2_L;
			}
			break;

		case MIXER_ROUTING_DAC2_STEREO:

			if (r2_Available && l2_Available) {
				return MIXER_ROUTING_DAC2_STEREO;
			} else
			if(r1_Available && l1_Available) {
				return MIXER_ROUTING_DAC1_STEREO;
			}
			else
			if (r2_Available) {
				return MIXER_ROUTING_DAC2_R;
			}else
			if (l2_Available) {
				return MIXER_ROUTING_DAC2_L;
			}else if(r1_Available) {
				return MIXER_ROUTING_DAC1_R;
			}else if(l1_Available) {
				return MIXER_ROUTING_DAC1_L;
			}
			break;

		case MIXER_ROUTING_DAC1_L:
			if(l1_Available) {
				return dest;
			} else if (r1_Available) {
				return MIXER_ROUTING_DAC1_R;
			} else if (l2_Available) {
				return MIXER_ROUTING_DAC2_L;
			} else if (r2_Available) {
				return MIXER_ROUTING_DAC2_R;
			}
			break;

		case MIXER_ROUTING_DAC1_R:
			if(r1_Available) {
				return dest;
			} else if (l1_Available) {
				return MIXER_ROUTING_DAC1_L;
			} else if (l2_Available) {
				return MIXER_ROUTING_DAC2_L;
			} else if (r2_Available) {
				return MIXER_ROUTING_DAC2_R;
			}
			break;

		case MIXER_ROUTING_DAC2_L:
			if(l2_Available) {
				return dest;
			} else if (r2_Available) {
				return MIXER_ROUTING_DAC2_R;
			} else if (l1_Available) {
				return MIXER_ROUTING_DAC1_L;
			} else if (r1_Available) {
				return MIXER_ROUTING_DAC1_R;
			}
			break;

		case MIXER_ROUTING_DAC2_R:
			if(r2_Available) {
				return dest;
			} else if (l2_Available) {
				return MIXER_ROUTING_DAC2_L;
			} else if (r1_Available) {
				return MIXER_ROUTING_DAC1_R;
			} else if (l1_Available) {
				return MIXER_ROUTING_DAC1_L;
			}
			break;
	}
	return dest;
}

//-----------------------------------------------------------------------
#if 0
static inline void mixer_moveDataToOutput(uint8_t dest, const float panL, const float panR, int16_t* data,int16_t* outL,int16_t* outR,int16_t* outL2, int16_t* outR2)
{
	//check if a cable is in the selected out
	dest = mixer_checkOutJackAvailable(dest);

	uint8_t i;
	switch(dest)
	{

	case MIXER_ROUTING_DAC1_STEREO:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outL2 = data[i] * panL;
			outL2 += 2;

			*outR2 = data[i] * panR;
			outR2 += 2;
		}
		break;
	case MIXER_ROUTING_DAC2_STEREO:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outL = data[i] * panL;
			outL += 2;

			*outR = data[i] * panR;
			outR += 2;
		}
		break;
	case MIXER_ROUTING_DAC1_L:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outL2 = data[i];
			outL2 += 2;
		}
		break;
	case MIXER_ROUTING_DAC1_R:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outR2 = data[i];
			outR2 += 2;
		}
		break;
	case MIXER_ROUTING_DAC2_L:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outL = data[i];
			outL += 2;
		}
		break;
	case MIXER_ROUTING_DAC2_R:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outR = data[i];
			outR += 2;
		}
		break;
	}
}
#endif
//-----------------------------------------------------------------------
#if 0
static float fastTanh(float var)
{
   if(var < -1.95f)     return -1.0f;
   else if(var > 1.95f) return  1.0f;
   else					return  4.15f*var/(4.29f+var*var);
}




double ecc83(float x, float v)
{
	/*
	double input = x -0.05*v*x +0.01*v;//(h100f(x -0.05*v*x +0.01*v))*(1.0+0.55*v) +0.55*v;
	input += 1.0; // [0:2]
	input *= 64.0;
	uint8_t itg = input;
	float frac = input-itg;
	double val;
	if(itg<127)
		val = (1.0-frac) * ecc83Table[itg] + frac * ecc83Table[itg+1];
	else val = ecc83Table[127];
	val = val *(1.0+0.55*v) +0.55*v;
	//if(val>0.999999)val =0.999999;
	return val;
	*/
}

void mixer_saturateOutputs(float gain,  int16_t* outL,int16_t* outR,int16_t* outL2, int16_t* outR2)
{
    gain = 1+gain*2;
    //float v = gain
	for(uint32_t i=0;i<OUTPUT_DMA_SIZE;i++)
	{
		/*
		*outR = __SSAT((int32_t)(ecc83(*outR/32768.0f, gain) * 32768.0f), 16); ;
		outR += 2;

		*outL =  __SSAT((int32_t)(ecc83(*outL/32768.0f, gain) * 32768.0f), 16); ;
		outL += 2;
		*/

		*outR2 =  __SSAT((int32_t)(ecc83(*outR2/32768.0f*gain, 1.) * 32768.0f), 16); ;
		outR2 += 2;

		*outL2 =  __SSAT((int32_t)(ecc83(*outL2/32768.0f*gain, 1.) * 32768.0f), 16); ;
		outL2 += 2;
	}
}
#endif
//-----------------------------------------------------------------------
IN_ITCM_RAM static inline void mixer_addDataToOutputFilteredPan(uint8_t dest, const float pan,  int16_t* data,int16_t* outL,int16_t* outR,int16_t* outL2, int16_t* outR2, int16_t *fxBuffer, OnePoleFilter* filter)
{


	//check if a cable is in the selected out
	dest = mixer_checkOutJackAvailable(dest);
	//assert_param(dest <= MIXER_ROUTING_DAC2_R);

	//TODO may be possible to optimize here using both halfwords of add for stereo mixing
	uint8_t i;
	switch(dest)
	{

	case MIXER_ROUTING_FX_BUS:
#if 0
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			fxBuffer[i] = __QADD16(fxBuffer[i],data[i]) & 0xFFFF;
		}
#else
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{

			//----
			float mixPan 	= calcOnePole(filter, pan);
			float panL = sqrtf((127-mixPan)/127.f);
			float panR = sqrtf(mixPan/127.f);
			//----
			int32_t y;
			int32_t x;
			y = *((int32_t*)fxBuffer);
			x = __PKHBT( (int16_t)(data[i] * panL), (int16_t)(data[i] * panR), 16);

			*((int32_t*)fxBuffer) = __QADD16(x, y);
			fxBuffer += 2;
		}
#endif
		break;

	case MIXER_ROUTING_DAC1_STEREO:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			//----
			float mixPan 	= calcOnePole(filter, pan);
			float panL = sqrtf((127-mixPan)/127.f);
			float panR = sqrtf(mixPan/127.f);
			//----
#if 1
			int32_t y;
			int32_t x;
			y = *((int32_t*)outL2);
			//x = ((int16_t)(data[i] * panL)& 0xFFFF) | (((int16_t)(data[i] * panR)& 0xFFFF)<<16);
			x = __PKHBT( (int16_t)(data[i] * panL), (int16_t)(data[i] * panR), 16);
			*((int32_t*)outL2) = __QADD16(x, y);
			outL2 += 2;
#else


			*outL2 = __QADD16(*outL2,(int16_t)(data[i] * panL)) & 0xFFFF;
			outL2 += 2;

			*outR2 = __QADD16(*outR2,(int16_t)(data[i] * panR)) & 0xFFFF;
			outR2 += 2;
#endif
		}
		break;
	case MIXER_ROUTING_DAC2_STEREO:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			//----
			float mixPan 	= calcOnePole(filter, pan);
			float panL = sqrtf((127-mixPan)/127.f);
			float panR = sqrtf(mixPan/127.f);
			//----
#if 1
			int32_t x,y;
			y = *((int32_t*)outL);
			//simdBuffer x;
			//x = ((int16_t)(data[i] * panL)& 0xFFFF) | (((int16_t)(data[i] * panR)& 0xFFFF)<<16);
			//*((int32_t*)outL) = __SADD16(x, y);
			//x.word[0] = data[i] * panL;
			//x.word[1] = data[i] * panR;
			x = __PKHBT(data[i] * panL, data[i] * panR, 16);
			*((int32_t*)outL) = __QADD16(x, y);
			outL += 2;
#else
			*outL = __QADD16(*outL,(int16_t)(data[i] * panL)) & 0xFFFF;
			outL += 2;

			*outR = __QADD16(*outR,(int16_t)(data[i] * panR)) & 0xFFFF;
			outR += 2;
#endif
		}
		break;
	case MIXER_ROUTING_DAC1_L:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{

			*outL2 = __QADD16(*outL2,data[i]);
			outL2 += 2;
		}
		break;
	case MIXER_ROUTING_DAC1_R:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outR2 = __QADD16(*outR2,data[i]) ;
			outR2 += 2;
		}
		break;
	case MIXER_ROUTING_DAC2_L:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outL = __QADD16(*outL,data[i]);
			outL += 2;
		}
		break;
	case MIXER_ROUTING_DAC2_R:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outR = __QADD16(*outR,data[i]);
			outR += 2;
		}
		break;

	}
}
//-----------------------------------------------------------------------
IN_ITCM_RAM static inline void mixer_addDataToOutput(uint8_t dest, const float panL, const float panR,  int16_t* data,int16_t* outL,int16_t* outR,int16_t* outL2, int16_t* outR2, int16_t *fxBuffer)
{
	//TODO may be possible to optimize here using both halfwords of add for stereo mixing
	uint8_t i;
	switch(dest)
	{

	case MIXER_ROUTING_FX_BUS:
#if 0
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			fxBuffer[i] = __QADD16(fxBuffer[i],data[i]) & 0xFFFF;
		}
#else
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			int32_t y;
			int32_t x;
			y = *((int32_t*)fxBuffer);
			x = __PKHBT( (int16_t)(data[i] * panL), (int16_t)(data[i] * panR), 16);

			*((int32_t*)fxBuffer) = __QADD16(x, y);
			fxBuffer += 2;
		}
#endif
		break;

	case MIXER_ROUTING_DAC1_STEREO:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
#if 1
			int32_t y;
			int32_t x;
			y = *((int32_t*)outL2);
			//x = ((int16_t)(data[i] * panL)& 0xFFFF) | (((int16_t)(data[i] * panR)& 0xFFFF)<<16);
			x = __PKHBT( (int16_t)(data[i] * panL), (int16_t)(data[i] * panR), 16);
			*((int32_t*)outL2) = __QADD16(x, y);
			outL2 += 2;
#else


			*outL2 = __QADD16(*outL2,(int16_t)(data[i] * panL)) & 0xFFFF;
			outL2 += 2;

			*outR2 = __QADD16(*outR2,(int16_t)(data[i] * panR)) & 0xFFFF;
			outR2 += 2;
#endif
		}
		break;
	case MIXER_ROUTING_DAC2_STEREO:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
#if 1
			int32_t x,y;
			y = *((int32_t*)outL);
			//simdBuffer x;
			//x = ((int16_t)(data[i] * panL)& 0xFFFF) | (((int16_t)(data[i] * panR)& 0xFFFF)<<16);
			//*((int32_t*)outL) = __SADD16(x, y);
			//x.word[0] = data[i] * panL;
			//x.word[1] = data[i] * panR;
			x = __PKHBT( (int16_t)(data[i] * panL), (int16_t)(data[i] * panR), 16);
			//x = __PKHBT(data[i] * panL, data[i] * panR, 16);
			*((int32_t*)outL) = __QADD16(x, y);
			outL += 2;
#else
			*outL = __QADD16(*outL,(int16_t)(data[i] * panL)) & 0xFFFF;
			outL += 2;

			*outR = __QADD16(*outR,(int16_t)(data[i] * panR)) & 0xFFFF;
			outR += 2;
#endif
		}
		break;
	case MIXER_ROUTING_DAC1_L:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outL2 = __QADD16(*outL2,data[i]);
			outL2 += 2;
		}
		break;
	case MIXER_ROUTING_DAC1_R:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outR2 = __QADD16(*outR2,data[i]) ;
			outR2 += 2;
		}
		break;
	case MIXER_ROUTING_DAC2_L:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outL = __QADD16(*outL,data[i]);
			outL += 2;
		}
		break;
	case MIXER_ROUTING_DAC2_R:
		for(i=0;i<OUTPUT_DMA_SIZE;i++)
		{
			*outR = __QADD16(*outR,data[i]);
			outR += 2;
		}
		break;

	}
}
//#pragma GCC pop_options
//-----------------------------------------------------------------------
#ifndef LXR_HOST_INSTANCES
#include "Performance/OutputFx.h"
#endif

/* Resolve once per block outside the limited ITCM sample loop. */
static __attribute__((noinline)) unsigned mixer_resolveOutputs(
    FxBus *const buses[3], unsigned used, unsigned stereoPairs, unsigned monoPairs, uint8_t voiceRoutes[6])
{
    /* Keep tails running between triggers. Direct FX paths may pass dry
       audio even when the bus itself is off or bypassed. */
    for (unsigned bus = 0; bus < 3; ++bus) {
        const unsigned route = buses[bus]->audioRouting;
        if (!(used & (1u << bus))) continue;
        if (route < 2) stereoPairs |= 1u << route;
        else if (route < MIXER_ROUTING_FX_BUS) monoPairs |= 1u << ((route - 2) / 2);
    }
    /* A missing cable must not fold a mono stem into a stereo pair or
       redirect a stereo voice to a pair reserved for mono. */
    for (unsigned channel = 0; channel < 6; ++channel) {
        const unsigned route = mixer_audioRouting[channel];
        voiceRoutes[channel] = route;
        if (route >= MIXER_ROUTING_FX_BUS) continue;
        const unsigned fallback = mixer_checkOutJackAvailable(route);
        if (fallback == route) continue;
        const unsigned pair = fallback < 2 ? fallback : (fallback - 2) / 2;
        if (route < 2) {
            if (monoPairs & (1u << pair)) continue;
            stereoPairs |= 1u << pair;
        } else if (stereoPairs & (1u << pair)) continue;
        voiceRoutes[channel] = fallback;
    }
    return stereoPairs;
}

/* Dry stereo and parallel sends use the same mono sample. Keep the
   per-voice saturation and the original float-to-int truncation on each bus. */
typedef struct { int16_t *out; float l, r; } StereoTarget;

#if !defined(LXR_HOST_INSTANCES)
static inline void addStereo(const StereoTarget *target, unsigned i, float sample)
{
    uint32_t previous;
    int16_t *out = target->out + 2*i;
    __builtin_memcpy(&previous, out, sizeof previous);
    const uint32_t pair = __PKHBT((int16_t)(sample * target->l), (int16_t)(sample * target->r), 16);
    const uint32_t mixed = __QADD16(pair, previous);
    __builtin_memcpy(out, &mixed, sizeof mixed);
}

static inline void mixTargets(const StereoTarget *targets, unsigned count, const int16_t *data)
{
    for (unsigned i = 0; i < OUTPUT_DMA_SIZE; ++i) {
        const float sample = data[i];
        addStereo(targets, i, sample);
        if (count > 1) addStereo(targets+1, i, sample);
        if (count > 2) addStereo(targets+2, i, sample);
        if (count > 3) addStereo(targets+3, i, sample);
    }
}

#endif

/* Specialize the loop per active target count without duplicating it in ITCM. */
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
IN_ITCM_RAM
#endif
static __attribute__((noinline)) void mixVoice(const StereoTarget *targets, unsigned count, const int16_t *data)
{
#if defined(LXR_HOST_INSTANCES)
    /* The desktop compiler can vectorize across frames on a single bus.
       M7 instead packs both channels in QADD16 and reuses the mono load. */
    for (unsigned bus = 0; bus < count; ++bus) {
        int16_t *restrict out = targets[bus].out;
        const float left = targets[bus].l, right = targets[bus].r;
        for (unsigned i = 0; i < OUTPUT_DMA_SIZE; ++i) {
            out[2*i] = emu_sat16(out[2*i] + (int16_t)(data[i] * left));
            out[2*i+1] = emu_sat16(out[2*i+1] + (int16_t)(data[i] * right));
        }
    }
#else
    switch (count) {
        case 1: mixTargets(targets, 1, data); break;
        case 2: mixTargets(targets, 2, data); break;
        case 3: mixTargets(targets, 3, data); break;
        case 4: mixTargets(targets, 4, data); break;
    }
#endif
}

IN_ITCM_RAM void mixer_calcNextSampleBlock(int16_t* output,int16_t* output2)
{
	const uint8_t *kit = lxr_scene_dsp_kit(activeParameters);
	voiceControl_processQueue();
#ifdef FREAKIT_DUCKING
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    audioCpuProfile.parts = (DiagParts){0};
    const uint32_t duckStart = DWT->CYCCNT;
#endif
    duck_prepare(kit);
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    audioCpuProfile.parts.duckPrep = DWT->CYCCNT - duckStart;
#endif
#endif
    const unsigned triggerMutes = mixer_muteMask;
    unsigned channelMutes = triggerMutes & ((1u << MIXER_HAT_CHANNEL) - 1);
    if (triggerMutes & (1u << (MIXER_HAT_CHANNEL + mixer_hatOpen)))
        channelMutes |= 1u << MIXER_HAT_CHANNEL;
#if !EURORACK_MODULE
	r2_Available = (switch_r2_GPIO_Port->IDR & switch_r2_Pin)>0;
	l1_Available = (switch_l1_GPIO_Port->IDR & switch_l1_Pin)>0;
	l2_Available = (switch_l2_GPIO_Port->IDR & switch_l2_Pin)>0;
	r1_Available = (switch_r1_GPIO_Port->IDR & switch_r1_Pin)>0;
#endif


#if OLD_LFO_ROUTING
	//re assign velocity modulation
	modNode_reassignVeloMod();
#endif
#if LXR_CPU_PROFILE
    audioCpuProfile.filterCycles = 0;
#if FREAKIT_SAFE == 3
    audioCpuProfile.hatCycles[0] = audioCpuProfile.hatCycles[1] = 0;
#endif
    const uint32_t modStart = DWT->CYCCNT;
#endif
	//calc and dispatch LFO
	lfo_standardModule.process(&voiceArray[0].lfo);
	lfo_standardModule.process(&voiceArray[1].lfo);
	lfo_standardModule.process(&voiceArray[2].lfo);
	lfo_standardModule.process(&snareVoice.lfo);
	lfo_standardModule.process(&cymbalVoice.lfo);
	lfo_standardModule.process(&hatVoice.lfo);

	modNode_resetTargets();

	//update filter frequencies
	unsigned panMask;
	kit = CV_process(kit, &panMask);
	float cutoffOffsets[6];
	unsigned cutoffMask = rack_filter_envelopes(kit, cutoffOffsets);
    if (kit[PAR_CUTOFF_OFFSET_TAG] == 'C') {
        for (unsigned channel = 0; channel < 6; ++channel) {
            const int percent = (int)kit[PAR_CUTOFF_OFFSET_VALUES + channel] - 100;
            if (!percent) continue;
            const unsigned bit = 1u << channel;
            const float envelope = (cutoffMask & bit) ? cutoffOffsets[channel] : 0.f;
            cutoffOffsets[channel] = envelope + percent * .0045f;
            cutoffMask |= bit;
        }
    }

	//--- Calc async -----
	#if LXR_CPU_PROFILE
    audioCpuProfile.modCycles = DWT->CYCCNT - modStart;
#endif
    /* Both phases of a block must use the same voice selection. */
    uint8_t engines[6];
    for (unsigned i = 0; i < 6; ++i) engines[i] = rack_engine(kit, i);
    if (engines[0] == 0) calcDrumVoiceAsync(0);
	if (engines[1] == 1) calcDrumVoiceAsync(1);
	if (engines[2] == 2) calcDrumVoiceAsync(2);

	if (engines[3] == 3) Snare_calcAsync();
	if (engines[4] == 4) Cymbal_calcAsync();
	if (engines[5] == 5) HiHat_calcAsync();

	//calculate trigger io phase
	//trigger_tickPhaseCounter();

	//an array to store intermediate voice samples
	//befor output distribution
	int16_t sampleData[OUTPUT_DMA_SIZE];
	_Alignas(4) int16_t legacyFx[OUTPUT_DMA_SIZE * 2];
	_Alignas(4) int16_t sendA[OUTPUT_DMA_SIZE * 2];
	_Alignas(4) int16_t sendB[OUTPUT_DMA_SIZE * 2];
#ifdef EURO_OMIT_C_HISTORY
    /* C cannot be wet in Standard. The shared dry routing still sees its output. */
    int16_t *const sendC = NULL;
#else
	_Alignas(4) int16_t sendC[OUTPUT_DMA_SIZE * 2];
#endif
	const int extended = FxKit_hasExtension(kit);
	const int third = extended && kit[PAR_FX_C_TAG] == 'F' && FxKit_hasThird(kit);
	const unsigned returnA = extended ? kit[PAR_FX_A_RETURN] : 100;
	const unsigned returnB = extended ? kit[PAR_FX_B_RETURN] : 100;
	const unsigned levelA = returnA > 100 ? 100 : returnA;
	const unsigned levelB = returnB > 100 ? 100 : returnB;
    const int direct = FxKit_hasDirect(kit);
    const unsigned directA = direct ? kit[PAR_FX_DIRECT_A_MASK] : 0;
    const unsigned bypass = direct ? (kit[PAR_FX_A_BYPASS] != 0) |
        ((kit[PAR_FX_B_BYPASS] != 0) << 1) | ((kit[PAR_FX_C_BYPASS] != 0) << 2) : 0;
    unsigned stereoPairs = 0, monoPairs = 0, routedFX = 0;
    int hasLegacy = 0;
    int hasDirectA = 0;
    int parallelA = extended && kit[PAR_FX_A_PARALLEL];
    for (unsigned channel = 0; channel < 6; ++channel) {
        const unsigned route = mixer_audioRouting[channel];
        if (route < 2) stereoPairs |= 1u << route;
        else if (route < MIXER_ROUTING_FX_BUS) monoPairs |= 1u << ((route - 2) / 2);
        else if (route <= MIXER_ROUTING_FX_C)
            routedFX |= 1u << (route - MIXER_ROUTING_FX_BUS);
        const int toA = route == MIXER_ROUTING_FX_BUS;
        const int toDirectA = toA && (directA & (1u << channel));
        hasLegacy |= toA && !toDirectA;
        hasDirectA |= toDirectA;
        parallelA |= extended && !toDirectA && kit[PAR_SEND_A + channel] != 0;
    }
	#ifdef LXR_MAC_RETURN_MIXER
    LxrReturn_prepare();
    const int voiceDryAudible = LxrReturn_voiceDryAudible();
    const int fxAudible[] = {LxrReturn_busAudible(0), LxrReturn_busAudible(1), LxrReturn_busAudible(2)};
    const unsigned levelC = kit[PAR_FX_C_RETURN];
    unsigned voiceActivity = 0;
    parallelA |= LxrReturn_hasIncoming(0);
    int preserveLegacy = !hasDirectA && !(bypass & 1) && !parallelA && levelA == 100 && !LxrReturn_hasStripEdits(0);
#else
#ifdef FREAKIT_RETURN_SENDS
    return_send_prepare();
    parallelA |= return_send_incoming(0);
#endif
    int preserveLegacy = !hasDirectA && !(bypass & 1) && !parallelA && levelA == 100;
#ifdef FREAKIT_RETURN_SENDS
    if (return_send_strip(0)) preserveLegacy = 0;
#endif
#endif
	#ifdef FREAKIT_DUCKING
    if (duck_active(6)) preserveLegacy = 0; /* Keep legacy dry separate from the ducked wet return. */
#endif
	FxBus_syncParallel(kit, extended, third);
    const int runA = fxBus.fxType != FX_OFF && !(bypass & 1);
    const int runB = fxBusB.fxType != FX_OFF && !(bypass & 2);
#ifdef EURO_OMIT_C_HISTORY
    const int runC = 0;
#else
    const int runC = fxBusC.fxType != FX_OFF && !(bypass & 4);
#endif
    FxBus *const buses[] = {&fxBus, &fxBusB, &fxBusC};
    int16_t *const busInputs[] = {sendA, sendB, sendC};
    const unsigned activeBuses = runA | (runB << 1) | (runC << 2);
    uint8_t voiceRoutes[6];
    stereoPairs = mixer_resolveOutputs(buses, activeBuses | routedFX, stereoPairs, monoPairs, voiceRoutes);
#ifdef LXR_MAC_RETURN_MIXER
    LxrDaw_beginBlock(kit, stereoPairs);
#endif
    int16_t *fxOutput[] = {output, output, output};
    int16_t *fxOutput2[] = {output2, output2, output2};
#ifdef LXR_MAC_RETURN_MIXER
    for (unsigned bus = 0; bus < 3; ++bus)
        LxrDaw_target(6 + bus, &fxOutput[bus], &fxOutput2[bus]);
#endif
    float wetMix[3];
    if (direct) {
        wetMix[0] = fxBus.dryWet;
        wetMix[1] = (kit[PAR_FX_B_MIX] > 100 ? 100 : kit[PAR_FX_B_MIX]) * 0.01f;
        wetMix[2] = (kit[PAR_FX_C_MIX] > 100 ? 100 : kit[PAR_FX_C_MIX]) * 0.01f;
    }


	//Clear is necessary, otherwise we keep trash data on non routed outputs
	bufferTool_clearBuffer(output,OUTPUT_DMA_SIZE*2);
	bufferTool_clearBuffer(output2,OUTPUT_DMA_SIZE*2);

	if (hasLegacy || (preserveLegacy && fxBus.fxType != FX_OFF))
		bufferTool_clearBuffer(legacyFx, OUTPUT_DMA_SIZE * 2);
	if (!preserveLegacy && runA) bufferTool_clearBuffer(sendA, OUTPUT_DMA_SIZE * 2);
	if (runB) bufferTool_clearBuffer(sendB, OUTPUT_DMA_SIZE * 2);
	if (runC) bufferTool_clearBuffer(sendC, OUTPUT_DMA_SIZE * 2);

    for (unsigned channel = 0; channel < 6; channel++) {
        float left, right;
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
        const uint32_t previousFilter = audioCpuProfile.filterCycles;
        const uint32_t voiceStart = DWT->CYCCNT;
#endif
        const int shaped = (cutoffMask & (1u << channel)) != 0;
        const float cutoffOffset = shaped ? cutoffOffsets[channel] : 0.f;
        if (!rack_render(kit, channel, engines[channel], sampleData, &left, &right, cutoffOffset)) {
            /* Resolve the native cutoff once, after both modulation sources.
               A zero offset also restores the base after an envelope ends.
               Rack substitutions calculate their own filter in rack_render. */
            ResonantFilter *filter = channel < 3 ? &voiceArray[channel].filter :
                channel == 3 ? &snareVoice.filter : channel == 4 ? &cymbalVoice.filter : &hatVoice.filter;
            SVF_recalcFreqOffset(filter, cutoffOffset);
            if (channel < 3) {
                calcDrumVoiceSyncBlock(channel, sampleData, NATIVE_VOICE_FRAMES);
#ifdef FREAKIT_TEST_128
                calcDrumVoiceAsync(channel);
                calcDrumVoiceSyncBlock(channel, sampleData + NATIVE_VOICE_FRAMES, NATIVE_VOICE_FRAMES);
#endif
                left = voiceArray[channel].triggeredPanL; right = voiceArray[channel].triggeredPanR;
            }
            else if (channel == 3) {
                Snare_calcSyncBlock(sampleData, NATIVE_VOICE_FRAMES);
#ifdef FREAKIT_TEST_128
                Snare_calcAsync();
                Snare_calcSyncBlock(sampleData + NATIVE_VOICE_FRAMES, NATIVE_VOICE_FRAMES);
#endif
                left = snareVoice.triggeredPanL; right = snareVoice.triggeredPanR;
            }
            else if (channel == 4) {
                Cymbal_calcSyncBlock(sampleData, NATIVE_VOICE_FRAMES);
#ifdef FREAKIT_TEST_128
                Cymbal_calcAsync();
                Cymbal_calcSyncBlock(sampleData + NATIVE_VOICE_FRAMES, NATIVE_VOICE_FRAMES);
#endif
                left = cymbalVoice.triggeredPanL; right = cymbalVoice.triggeredPanR;
            }
            else {
                HiHat_calcSyncBlock(sampleData, NATIVE_VOICE_FRAMES);
#ifdef FREAKIT_TEST_128
                HiHat_calcAsync();
                HiHat_calcSyncBlock(sampleData + NATIVE_VOICE_FRAMES, NATIVE_VOICE_FRAMES);
#endif
                left = hatVoice.triggeredPanL; right = hatVoice.triggeredPanR;
            }
        }
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
        const uint32_t voiceTime = DWT->CYCCNT - voiceStart;
        audioCpuProfile.parts.voice[channel] = voiceTime - (audioCpuProfile.filterCycles - previousFilter);
        const uint32_t routeStart = DWT->CYCCNT;
#endif
        if (panMask & (1u << channel)) {
            const unsigned pan = kit[voicePanParameter(channel)];
            left = sqrtf((127 - pan) / 127.f);
            right = sqrtf(pan / 127.f);
        }
        mixer_decimateBlock(channel, sampleData);
        /* Gate the voice before any dry, send or direct FX routing. */
        if (channelMutes & (1u << channel)) {
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
            audioCpuProfile.parts.mix += DWT->CYCCNT - routeStart;
#endif
            continue;
        }
#ifdef FREAKIT_DUCKING
        if (duck_active(channel)) duck_apply(channel, sampleData, OUTPUT_DMA_SIZE, 1, 1);
#endif
        if (bufferTool_isSilent(sampleData, OUTPUT_DMA_SIZE)) {
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
            audioCpuProfile.parts.mix += DWT->CYCCNT - routeStart;
#endif
            continue;
        }
        uint8_t routing = voiceRoutes[channel];
        const int directBus = direct && routing >= MIXER_ROUTING_FX_BUS && routing <= MIXER_ROUTING_FX_C &&
            (routing != MIXER_ROUTING_FX_BUS || (directA & (1u << channel))) ? routing - MIXER_ROUTING_FX_BUS : -1;
#ifdef LXR_MAC_RETURN_MIXER
        int audible;
#endif
        StereoTarget targets[4];
        unsigned count = 0;
        if (directBus < 0) {
            int16_t *voiceOutput = output;
            int16_t *voiceOutput2 = output2;
#ifdef LXR_MAC_RETURN_MIXER
            audible = routing == MIXER_ROUTING_FX_BUS
                ? fxAudible[0] && (!runA || fxBus.dryWet < 1.f || levelA)
                : voiceDryAudible;
            if (routing < MIXER_ROUTING_FX_BUS) LxrDaw_target(channel, &voiceOutput, &voiceOutput2);
            if (voiceDryAudible || routing == MIXER_ROUTING_FX_BUS)
#endif
            {
                if (routing == MIXER_ROUTING_DAC1_STEREO || routing == MIXER_ROUTING_DAC2_STEREO)
                    targets[count++] = (StereoTarget){routing == MIXER_ROUTING_DAC1_STEREO ? voiceOutput2 : voiceOutput, left, right};
                else mixer_addDataToOutput(routing, left, right, sampleData,
                    voiceOutput, voiceOutput + 1, voiceOutput2, voiceOutput2 + 1, legacyFx);
            }
        } else {
            const float wet = (activeBuses & (1u << directBus)) ? wetMix[directBus] : 0.f;
            const float dry = 1.f - wet;
#ifdef LXR_MAC_RETURN_MIXER
            const unsigned level = directBus == 0 ? levelA : directBus == 1 ? levelB : levelC;
            audible = fxAudible[directBus] && (dry > 0.f || level);
#endif
            if (dry > 0.f
#ifdef LXR_MAC_RETURN_MIXER
                && fxAudible[directBus]
#endif
            )
                FxBus_mixDirectDry(buses[directBus]->audioRouting, sampleData, left, right, dry,
                    fxOutput[directBus], fxOutput[directBus] + 1, fxOutput2[directBus], fxOutput2[directBus] + 1,
                    OUTPUT_DMA_SIZE);
            /* The shared nonlinear processor sees the direct wet share and parallel sends. */
            if (wet > 0.f)
                targets[count++] = (StereoTarget){busInputs[directBus], left * wet, right * wet};
        }

        const unsigned levels[] = {
            extended && parallelA && runA ? kit[PAR_SEND_A + channel] : 0,
            extended && runB ? kit[PAR_SEND_B + channel] : 0,
            runC ? kit[PAR_SEND_C + channel] : 0
        };
        for (int bus = 0; bus < 3; ++bus) {
            if (bus == directBus || !levels[bus]) continue;
            const float gain = (levels[bus] > 100 ? 100 : levels[bus]) * 0.01f;
            targets[count++] = (StereoTarget){busInputs[bus], left * gain, right * gain};
#ifdef LXR_MAC_RETURN_MIXER
            audible |= fxAudible[bus] && (bus == 0 ? levelA : bus == 1 ? levelB : levelC);
#endif
        }
        if (count) mixVoice(targets, count, sampleData);
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
        audioCpuProfile.parts.mix += DWT->CYCCNT - routeStart;
#endif
#ifdef LXR_MAC_RETURN_MIXER
        /* Read the voice before shared FX can add tails. */
        if (audible && LxrDaw_voiceHasSignal(channel, sampleData, OUTPUT_DMA_SIZE))
            voiceActivity |= 1u << channel;
#endif
    }

#ifdef LXR_MAC_RETURN_MIXER
    LxrDaw_publishActivity(voiceActivity, channelMutes);
    LxrReturn_feed(busInputs, activeBuses);
#elif defined(FREAKIT_RETURN_SENDS)
    return_send_feed(busInputs, activeBuses);
#endif

#if LXR_CPU_PROFILE
    uint32_t fxStart = DWT->CYCCNT;
#endif
    if (preserveLegacy) {
        if (hasLegacy || fxBus.fxType != FX_OFF)
            FxBus_process(legacyFx, fxOutput[0], fxOutput[0] + 1, fxOutput2[0], fxOutput2[0] + 1, OUTPUT_DMA_SIZE);
    } else {
        const float mix = runA ? fxBus.dryWet : 0.f;
        if (hasLegacy) {
            // Legacy-routed channels contribute their original dry share to FX A's output.
            const unsigned dry = (unsigned)((1.f - mix) * 100.f + 0.5f);
#ifdef LXR_MAC_RETURN_MIXER
            if (LxrReturn_busAudible(0))
#endif
            FxBus_mixReturn(fxBus.audioRouting, legacyFx, fxOutput[0], fxOutput[0] + 1,
                fxOutput2[0], fxOutput2[0] + 1, OUTPUT_DMA_SIZE, dry);
            if (runA) {
                if (parallelA || hasDirectA) {
                    for (unsigned i = 0; i < OUTPUT_DMA_SIZE * 2; ++i)
                        sendA[i] = __SSAT(sendA[i] + (int16_t)(legacyFx[i] * mix), 16);
                } else {
                    memcpy(sendA, legacyFx, sizeof(sendA));
                }
            }
        }
        if (runA) {
            const unsigned wet = hasDirectA || parallelA ? levelA : (unsigned)(levelA * mix + 0.5f);
            FxBus_renderWet(&fxBus, sendA, fxOutput[0], fxOutput[0] + 1, fxOutput2[0], fxOutput2[0] + 1, OUTPUT_DMA_SIZE, wet);
        }
    }
#if LXR_CPU_PROFILE
    audioCpuProfile.fxACycles = DWT->CYCCNT - fxStart;
    if (audioCpuProfile.fxACycles > audioCpuProfile.fxAPeak)
        audioCpuProfile.fxAPeak = audioCpuProfile.fxACycles;
    fxStart = DWT->CYCCNT;
#endif
    if (runB)
        FxBus_renderWet(&fxBusB, sendB, fxOutput[1], fxOutput[1] + 1, fxOutput2[1], fxOutput2[1] + 1, OUTPUT_DMA_SIZE, levelB);
#if LXR_CPU_PROFILE
    audioCpuProfile.fxBCycles = DWT->CYCCNT - fxStart;
    if (audioCpuProfile.fxBCycles > audioCpuProfile.fxBPeak)
        audioCpuProfile.fxBPeak = audioCpuProfile.fxBCycles;
    fxStart = DWT->CYCCNT;
#endif
    if (runC) {
        const unsigned level = kit[PAR_FX_C_RETURN];
        FxBus_renderWet(&fxBusC, sendC, fxOutput[2], fxOutput[2] + 1, fxOutput2[2], fxOutput2[2] + 1,
                        OUTPUT_DMA_SIZE, level > 100 ? 100 : level);
    }
#if LXR_CPU_PROFILE
    audioCpuProfile.fxCCycles = runC ? DWT->CYCCNT - fxStart : 0;
    if (audioCpuProfile.fxCCycles > audioCpuProfile.fxCPeak)
        audioCpuProfile.fxCPeak = audioCpuProfile.fxCCycles;
#endif
#ifndef LXR_HOST_INSTANCES
#if LXR_CPU_PROFILE
    fxStart = DWT->CYCCNT;
#endif
    lxr_output_fx_render_jacks(kit, output, output2, stereoPairs);
#if LXR_CPU_PROFILE
    audioCpuProfile.masterCycles = DWT->CYCCNT - fxStart;
#endif
#endif
/*
	if(kit[UNUSED_PAR_GLO_SAT])
	{
		mixer_saturateOutputs(kit[UNUSED_PAR_GLO_SAT]/127.f, &output[pos],&output[pos+1],&output2[pos],&output2[pos+1]);
	}
	*/


}
