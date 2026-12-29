/*
 * HiHat.c
 *
 *  Created on: 18.04.2012
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */



#include <Soundengine/TriggerProcessor.h>
#include "Soundengine/DSPAudio/HiHat.h"
#include "Soundengine/DSPAudio/squareRootLut.h"
#include "Soundengine/DSPAudio/modulationNode.h"
#include "Soundengine/MIDI/MidiVoiceControl.h"
#include "IO/adcPots.h"
#include "Soundengine/FxBus.h"

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    HiHatVoice v_hatVoice;
} HiHatHostState;
LXR_HOST_STATE(HiHatHostState, HiHat, {
    0
})
LXR_HOST_ACCESSOR(HiHatVoice, hatVoice)
#else
INDTCMZ HiHatVoice hatVoice;
#endif

//---------------------------------------------------
void HiHat_setPan(const uint8_t pan)
{
	//hatVoice.panL = squareRootLut[127-pan];
	//hatVoice.panR = squareRootLut[pan];
	hatVoice.pan = pan;
}
//---------------------------------------------------

void rack_HiHat_init(HiHatVoice *v)
{
//	initOnePole(&v->FaderVolumeFilter);
//	setOnePoleCoef(&v->FaderVolumeFilter,0.1);

	SnapEg_init(&v->snapEg);
	v->pan = 0;
	v->vol = 0.8f;
	v->cvFreq = 0.5f;

	v->decayClosed = 0.002f;
	v->decayOpen = 0.002f;

	//v->panModifier = 1.f;

	transient_init(&v->transGen);

	v->fmModAmount1 = 0.5f;
	v->fmModAmount2 = 0.5f;

	setDistortionShape(&v->distortion, 0.f);

	v->modOsc.freq = 440;
	v->modOsc.waveform = SINE;
	v->modOsc.fmMod = 0;
	v->modOsc.midiFreq = 70<<8 | 64 ;
	v->modOsc.pitchMod = 1.0f;
	v->modOsc.modNodeValue = 1;
	v->modOsc.cvFreq = -1.f;

	v->modOsc2.freq = 440;
	v->modOsc2.waveform = NOISE;//SINE;
	v->modOsc2.fmMod = 0;
	v->modOsc2.midiFreq = 70<<8 | 64;
	v->modOsc2.pitchMod = 1.0f;
	v->modOsc2.modNodeValue = 1;
	v->modOsc2.cvFreq = -1.f;

	v->osc.freq = 440;
	v->osc.waveform = 1;
	v->osc.fmMod = 1;
	v->osc.midiFreq = 70<<8 | 64;
	v->osc.pitchMod = 1.0f;
	v->osc.modNodeValue = 1;
	v->osc.cvFreq = -1.f;

	v->volumeMod = 1;

	slopeEg2_init(&v->oscVolEg);

	SVF_init(&v->filter);

	lfo_init(&v->lfo);
}

void HiHat_init()
{
    rack_HiHat_init(&hatVoice);
}

//---------------------------------------------------
void HiHat_updatePan()
{
	hatVoice.triggeredPanL = sqrtf((127-hatVoice.pan)/127.f);
	hatVoice.triggeredPanR = sqrtf(hatVoice.pan/127.f);
}
//---------------------------------------------------
void HiHat_setCv1VOct(float oct)
{
	hatVoice.osc.cvFreq		= oct;		// the main fm oscillator
	hatVoice.modOsc.cvFreq	= oct;		// the mod osc
	hatVoice.modOsc2.cvFreq	= oct;		// the mod osc
	hatVoice.transGen.cvFreq = oct;
}
//---------------------------------------------------
void rack_HiHat_trigger(HiHatVoice *v, uint8_t channel, uint8_t vel, uint8_t isOpen, const uint8_t note)
{
	lfo_retrigger(channel);

	//update velocity modulation
#if OLD_LFO_ROUTING
	modNode_updateValue(&velocityModulators[5],vel/127.f);
#else
	v->velocity = vel/127.f;
#endif
	float offset = 1;
	if(v->transGen.waveform==1) //offset mode
	{
		offset -= v->transGen.volume;
	}
	if(v->osc.waveform == SINE)
		v->osc.phase = (0x3ff<<20)*offset;//voiceArray[channel].osc.startPhase ;
	else if(v->osc.waveform > SINE && v->osc.waveform <= REC)
		v->osc.phase = (0xff<<22)*offset;
	else
		v->osc.phase = 0;

	v->modOsc.phase = 0;
	v->modOsc2.phase = 0;

	osc_setBaseNote(&v->osc,note);
	osc_setBaseNote(&v->modOsc,note);
	osc_setBaseNote(&v->modOsc2,note);

	v->isOpen = isOpen;
	v->oscVolEg.decay = isOpen?v->decayOpen:v->decayClosed;

	slopeEg2_trigger(&v->oscVolEg);
	v->velo = vel/127.f;
	transient_trigger(&v->transGen);

	SnapEg_trigger(&v->snapEg);

	v->triggeredPanL = sqrtf((127-v->pan)/127.f);
	v->triggeredPanR = sqrtf(v->pan/127.f);
}

void HiHat_trigger(uint8_t vel, uint8_t isOpen, const uint8_t note)
{
    rack_HiHat_trigger(&hatVoice, 5, vel, isOpen, note);
}
//---------------------------------------------------
IN_ITCM_RAM void rack_HiHat_async(HiHatVoice *v)
{
	//calc the osc  vol eg
	v->egValueOscVol = slopeEg2_calc(&v->oscVolEg);

	//turn off trigger signal if trigger gate mode is on and volume == 0
	/*
	if(trigger_isGateModeOn())
	{
		if(!v->egValueOscVol)
		{
			if(v->isOpen)
			{
				//trigger_triggerVoice(TRIGGER_7, TRIGGER_OFF);
				voiceControl_noteOff(TRIGGER_7);
			} else {
				//trigger_triggerVoice(TRIGGER_6, TRIGGER_OFF);
				voiceControl_noteOff(TRIGGER_6);
			}
		}
	}
	*/

	//calc snap EG if transient sample 0 is activated
	if(v->transGen.waveform == 0)
	{
		const float snapVal = SnapEg_calc(&v->snapEg, v->transGen.pitch);
		v->osc.pitchMod = 1 + snapVal*v->transGen.volume;
	}

	osc_setFreq(&v->osc);
	osc_setFreq(&v->modOsc);
	osc_setFreq(&v->modOsc2);


}

void HiHat_calcAsync()
{
    rack_HiHat_async(&hatVoice);
}
//---------------------------------------------------
void rack_HiHat_render(HiHatVoice *v, int16_t* buf, const uint8_t size)
{
	//2 buffers for the mod oscs
	int16_t mod1[size],mod2[size];
	//calc next mod osc samples, scaled with mod amount
	calcNextOscSampleBlock(&v->modOsc,mod1,size, v->fmModAmount1, v->pwm);
	calcNextOscSampleBlock(&v->modOsc2,mod2,size,  v->fmModAmount2, v->pwm);

	//combine both mod oscs to 1 modulation signal
	bufferTool_addBuffersSaturating(mod1,mod2,size);

	calcNextOscSampleFmBlock(&v->osc,mod1,buf,size,0.5f, v->pwm) ;

#if USE_REVERB
	if(fxBus.fxType != FX_REVERB)
	{
#endif
		SVF_calcBlockZDF(&v->filter,v->filterType,buf,size);

#if USE_REVERB
	}
	else
	{
		SVF_calcBlockCheapZDF(&v->filter,v->filterType,buf,size);
	}
#endif
	//calc transient sample
	transient_calcBlock(&v->transGen,mod1,size);

	uint8_t j;
	if(v->volumeMod)
	{
		v->combinedVolume = v->vol * v->velo * v->egValueOscVol; ;
		//const float vol =

#if 1
			int32_t* x = (int32_t*)buf;
			int32_t* y = (int32_t*)mod1;

			//add filter to buffer
			for(uint8_t i=0;i<size/2;i++)
			{
				x[i] = __QADD16(x[i],y[i]);
			}

			for(j=0;j<size;j++)
			{
				//add volume
				buf[j] *=  v->combinedVolume ;//* calcOnePole( &v->FaderVolumeFilter, adc_getFaderVolume(5));
			}
#else
		for(j=0;j<size;j++)
		{
			//add filter to buffer
			buf[j] = __QADD16(buf[j],mod1[j]);
			buf[j] *= vol;
		}
#endif
	}
	else
	{
		v->combinedVolume = v->vol * v->egValueOscVol;
		//const float vol = v->combinedVolume ;
#if 1
			int32_t* x = (int32_t*)buf;
			int32_t* y = (int32_t*)mod1;

			//add filter to buffer
			for(uint8_t i=0;i<size/2;i++)
			{
				x[i] = __QADD16(x[i],y[i]);
			}

			for(j=0;j<size;j++)
			{
				//add volume
				buf[j] *=  v->combinedVolume ;//* calcOnePole( &v->FaderVolumeFilter, adc_getFaderVolume(5));
			}
#else
		for(j=0;j<size;j++)
		{
			//add filter to buffer
			buf[j] = __QADD16(buf[j],mod1[j]);

			buf[j] *= vol;
		}
#endif
	}

	calcDistBlock(&v->distortion,buf,size);
}

void HiHat_calcSyncBlock(int16_t* buf, const uint8_t size)
{
    rack_HiHat_render(&hatVoice, buf, size);
}
//---------------------------------------------------

