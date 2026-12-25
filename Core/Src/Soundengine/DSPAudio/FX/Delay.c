/*
 * Delay.c
 *
 *  Created on: 30.08.2020
 *      Author: julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */


#include "Soundengine/DSPAudio/FX/Delay.h"
#ifdef FREAKIT_DESKTOP_DELAY
#include "DelayHistory.h"
#endif
#include "Soundengine/DSPAudio/FX/FxMix.h"
#include <math.h>

void Delay_init(Delay* d)
{


	d->pendingDelayTime = 0.f;
	d->timePending = 0;
	d->oldRead = d->newRead = 0;
	d->fracReadNew = d->fracReadOld = 0;
	d->write = FX_BUFFER_SIZE/20-10;
	d->validSamples = d->clearedOnReset ? 0 : FX_BUFFER_SIZE + 1;
	/* The ping-pong rings must not share a cell at the wrap point. */
	d->rightOffset = (FX_BUFFER_SIZE + 1) / 2;
    d->spread = d->spreadNext = d->spreadTarget = 0;
    d->spreadFade = 0;

	d->feedback = 0.7f;
	//lp.setFreq(1);
	//d->rateFilter.setFreq(CALC_FILTER_FREQ(5000));

	//lpShaper.setShape(0.9f);
	//hpShaper.setShape(-0.9f);
	d->interpStep = d->interpValue = 0;

	initOnePole(&d->tone);
	initOnePole(&d->tone2);
}

void Delay_resetHistory(Delay *d)
{
	const float time = d->delayTime;
    const uint16_t spread = d->spreadTarget;
	Delay_init(d);
    d->spread = d->spreadTarget = spread;
	Delay_setDelayTime(d, time);
}

static inline float Delay_read(const Delay *d, uint32_t base, uint32_t index, uint32_t mask)
{
	/* A reset invalidates old samples in constant time, including on the audio thread. */
	if (d->validSamples <= mask && ((d->write - index - 1) & mask) >= d->validSamples)
		return 0.f;
#ifdef FREAKIT_DESKTOP_DELAY
    if (d->packedHistory) return historyRead(d->buffer, base + index);
#endif
    return d->buffer[base + index];
}

static inline void Delay_write(Delay *d, unsigned index, float value)
{
#ifdef FREAKIT_DESKTOP_DELAY
    if (d->packedHistory) {
        historyWrite(d->buffer, index, value);
        return;
    }
#endif
    d->buffer[index] = (__fp16)value;
}

float interpolate_s16(float a, float b, float x)
{
	return a*(1-x) + b*x;
}

void Delay_calcBufferPingPong(Delay* d, uint8_t bufferIdx)
{
	const uint32_t halfsize = FX_BUFFER_SIZE>>1;

	if(bufferIdx==0)
	{
		//calc with read pointer 0
		uint32_t pos2 = d->oldRead+1;
		pos2 = pos2 & (halfsize);
		d->tmpBuffer[0] = interpolate_s16(Delay_read(d, 0, d->oldRead, halfsize), Delay_read(d, 0, pos2, halfsize),d->fracReadOld)*32767.f ;
		d->tmpBuffer2[0] = interpolate_s16(Delay_read(d, d->rightOffset, d->oldRead, halfsize), Delay_read(d, d->rightOffset, pos2, halfsize),d->fracReadOld)*32767.f ;
		d->oldRead++;
		d->oldRead = d->oldRead & (halfsize);
	} else
	{
		//calc with read pointetr 2
		uint32_t pos2 = d->newRead+1;
		pos2 = pos2 & (halfsize);
		d->tmpBuffer[1] = interpolate_s16(Delay_read(d, 0, d->newRead, halfsize), Delay_read(d, 0, pos2, halfsize),d->fracReadNew)*32767.f;
		d->tmpBuffer2[1] = interpolate_s16(Delay_read(d, d->rightOffset, d->newRead, halfsize), Delay_read(d, d->rightOffset, pos2, halfsize),d->fracReadNew)*32767.f;
		d->newRead++;
		d->newRead = d->newRead & (halfsize);
	}

}

void Delay_calcBuffer(Delay* d, uint8_t bufferIdx)
{
	if(bufferIdx==0)
	{
		//calc with read pointer 0
		uint32_t pos2 = d->oldRead+1;
		pos2 = pos2 & (FX_BUFFER_SIZE);
		d->tmpBuffer[0] = interpolate_s16(Delay_read(d, 0, d->oldRead, FX_BUFFER_SIZE), Delay_read(d, 0, pos2, FX_BUFFER_SIZE),d->fracReadOld)*32767.f ;
		d->oldRead++;
		d->oldRead = d->oldRead & (FX_BUFFER_SIZE);
	} else
	{
		//calc with read pointetr 2
		uint32_t pos2 = d->newRead+1;
		pos2 = pos2 & (FX_BUFFER_SIZE);
		d->tmpBuffer[1] = interpolate_s16(Delay_read(d, 0, d->newRead, FX_BUFFER_SIZE), Delay_read(d, 0, pos2, FX_BUFFER_SIZE),d->fracReadNew)*32767.f ;;
		d->newRead++;
		d->newRead = d->newRead & (FX_BUFFER_SIZE);
	}
}


static inline float Delay_filterSample(OnePoleFilter *filter, float input)
{
#ifdef LXR_HOST_INSTANCES
    /* A fully closed filter must release its last sample without feeding back DC. */
    if (filter->r == 0.0) {
        filter->b *= 0.997;
        if (fabs(filter->b) < 1.0) filter->b = 0.0;
        return filter->b;
    }
#endif
    return calcOnePole(filter, input);
}

void Delay_setStereo(Delay *d, unsigned ms)
{
    if (ms > DELAY_STEREO_MAX_MS) ms = 0;
    d->spreadTarget = (uint16_t)(ms * (.001f * REAL_FS) + .5f);
}

/* Read extra output taps from the existing rings. Leave feedback and TIM alone.
   At maximum delay move the pair earlier to keep both reads inside history. */
static inline void spreadPair(const Delay *d, unsigned head, float frac, unsigned separation,
                              int ping, float pair[2])
{
    const unsigned mask = FX_BUFFER_SIZE >> ping;
    const unsigned age = (d->write - head) & mask;
    const unsigned lag = age ? age : mask + 1;
    /* Keep alternating echoes in order, even at very short ping-pong times. */
    if (ping && separation >= lag) separation = lag - 1;
    const unsigned advance = lag + separation > mask + 1 ? lag + separation - (mask + 1) : 0;
    for (unsigned side = 0; side < 2; ++side) {
        const unsigned p = (head + advance - side * separation) & mask;
        const unsigned base = side && ping ? d->rightOffset : 0;
        pair[side] = interpolate_s16(Delay_read(d, base, p, mask),
            Delay_read(d, base, (p + 1) & mask, mask), frac) * 32767.f;
    }
}

static inline void spreadAt(const Delay *d, unsigned separation, int ping, float pair[2])
{
    spreadPair(d, d->oldRead, d->fracReadOld, separation, ping, pair);
    if (d->interpValue > 0.f) {
        float next[2];
        spreadPair(d, d->newRead, d->fracReadNew, separation, ping, next);
        for (unsigned i = 0; i < 2; ++i)
            pair[i] += (1.f - d->interpValue) * (next[i] - pair[i]);
    }
}

/* Crossfade stationary taps over 256 samples. Coalesce rapid knob moves. */
static inline int stereoTaps(Delay *d, int ping, int16_t pair[2])
{
    if (!d->spreadFade && d->spread != d->spreadTarget) {
        if (!d->spread) {
            d->spreadTone[0] = d->tone;
            d->spreadTone[1] = ping ? d->tone2 : d->tone;
        }
        d->spreadNext = d->spreadTarget;
        d->spreadFade = 256;
    }
    if (!d->spread && !d->spreadFade) return 0;
    float taps[2];
    spreadAt(d, d->spread, ping, taps);
    if (d->spreadFade) {
        float next[2];
        spreadAt(d, d->spreadNext, ping, next);
        const float mix = 1.f - (--d->spreadFade * (1.f / 256.f));
        for (unsigned i = 0; i < 2; ++i) taps[i] += mix * (next[i] - taps[i]);
        if (!d->spreadFade) d->spread = d->spreadNext;
    }
    for (unsigned i = 0; i < 2; ++i)
        pair[i] = Delay_filterSample(&d->spreadTone[i], taps[i]);
    return 1;
}

void Delay_processPingPong(Delay *d, int16_t *fxBuffer,int16_t* outL, int16_t* outR, uint16_t size,  uint8_t channels, float dryWet)
{

	int32_t x;
	int32_t* stereoOut = (int32_t*)outL;
	int16_t* monoOut = outL;
	const unsigned mask = FX_BUFFER_SIZE >> 1;
	d->write &= mask;
	d->oldRead &= mask;
	d->newRead &= mask;

	for(uint8_t i=0;i<size;i++)
	{

		const uint8_t idx1 = i*2;
		const uint8_t idx2 = i*2+1;


			int16_t outL, outR;
            int16_t pair[2];
            const int spread = channels == 2 && stereoTaps(d, 1, pair);


			if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
			{
				Delay_calcBufferPingPong(d, 0);
				outL = d->tmpBuffer[0];
				outR = d->tmpBuffer2[0];
				//if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
				{
					//lfo modulation can cause pending delay times
					if(	d->timePending )
					{
						d->timePending = 0;
						Delay_setDelayTime(d, d->pendingDelayTime);
					}
				}
				//out = fourPole.process(out,sizeParameter,variationParameter*5);
			} else
			{
				Delay_calcBufferPingPong(d, 0);
				Delay_calcBufferPingPong(d, 1);

				outL = d->tmpBuffer[0] * d->interpValue + d->tmpBuffer[1] * (1.0 - d->interpValue);
				outR = d->tmpBuffer2[0] * d->interpValue + d->tmpBuffer2[1] * (1.0 - d->interpValue);
				//out = fourPole.process(out,sizeParameter,variationParameter*200);
				d->interpValue -= d->interpStep; //decrement InterpFactor toward zero


				if (d->interpValue <= 0.0)
				{
					d->oldRead = d->newRead; //update the OldParms after crossfade finished
					d->fracReadOld = d->fracReadNew;
				}
			}

			//calc tone filter
			outL = Delay_filterSample(&d->tone, outL);
			outR = Delay_filterSample(&d->tone2, outR);

			//-------------
            /* Inject the mono send only on the left. Feedback crosses sides
               on every repeat, including for a centred voice. */
            const int32_t mono = ((int32_t)fxBuffer[idx1] + fxBuffer[idx2]) / 2;
            const int32_t left = __SSAT(mono + (int32_t)(outR * d->feedback), 16);
            Delay_write(d, d->write, left * (1.f / 32768.f));
            Delay_write(d, d->rightOffset + d->write, outL * d->feedback * (1.f / 32768.f));
            ++d->write;

			d->write &= FX_BUFFER_SIZE>>1;
			if (d->validSamples <= (FX_BUFFER_SIZE >> 1)) ++d->validSamples;


			//*fxBuffer = out;//dryWetMixer(out,*signalAudio,d->dryWet);
			int16_t wet = channels == 1 ? __SSAT((int32_t)outL + outR, 16) :
                (spread ? pair[0] : outL);

			if(channels == 2)
			{
				int16_t wet2 = spread ? pair[1] : outR;

				x = __PKHBT(__SSAT(FxMix_sample(fxBuffer[idx1], wet, dryWet),16),   __SSAT(FxMix_sample(fxBuffer[idx2], wet2, dryWet),16), 16);
				//LERP dryWet
				*stereoOut = __QADD16(*stereoOut, x);
				stereoOut++;
			}
			else
			{
				int16_t tmp = __SSAT(FxMix_sample(fxBuffer[idx1], wet, dryWet),16);
				*monoOut = __SSAT(*monoOut + tmp, 16);
				monoOut+=2;
			}
			//*input1 = dryWet*out + (1-dryWet)* (*input1);




	}
}

void Delay_process(Delay *d, int16_t *fxBuffer,int16_t* outL, int16_t* outR, uint16_t size,  uint8_t channels, float dryWet)
{
	//FX_BUFFER[0] = 0;

	int32_t x;
	int32_t* stereoOut = (int32_t*)outL;
	int16_t* monoOut = outL;
	for(uint8_t i=0;i<size;i++)
	{

		const uint8_t idx1 = i*2;
		const uint8_t idx2 = i*2+1;

	#if 0
		int16_t out;

		if(phase>=1)
		{
			phase-=1;
		}

		phase+=variationParameter*variationParameter*0.25;

		if(phase>=0.5) out=32767;
		else out=-32767;

		return out;

	#else
            int16_t pair[2];
            const int spread = channels == 2 && stereoTaps(d, 0, pair);
			int16_t out;


			if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
			{
				Delay_calcBuffer(d, 0);
				out = d->tmpBuffer[0];
				//if(d->interpValue <= 0.f) //no parameter change in progress -> no crossfade
				{
					//lfo modulation can cause pending delay times
					if(	d->timePending )
					{
						d->timePending = 0;
						Delay_setDelayTime(d, d->pendingDelayTime);
					}
				}
				//out = fourPole.process(out,sizeParameter,variationParameter*5);
			} else
			{
				Delay_calcBuffer(d, 0);
				Delay_calcBuffer(d, 1);

				out = d->tmpBuffer[0] * d->interpValue + d->tmpBuffer[1] * (1.0 - d->interpValue);
				//out = fourPole.process(out,sizeParameter,variationParameter*200);
				d->interpValue -= d->interpStep; //decrement InterpFactor toward zero


				if (d->interpValue <= 0.0)
				{
					d->oldRead = d->newRead; //update the OldParms after crossfade finished
					d->fracReadOld = d->fracReadNew;
				}
			}

			//calc tone filter
			out = Delay_filterSample(&d->tone, out);

			//-------------

	#if 0
			float floatDataOversampled[2];
			float in = out/32767.f;
			float filtered[2];


			oversampler.upsample2(&in,floatDataOversampled,1);

			#if USE_SVF

				floatDataOversampled[0] = floatDataOversampled[0]*svf.getGain();
				floatDataOversampled[1] = floatDataOversampled[1]*svf.getGain();

				svf.process<SVF_LP_2>(floatDataOversampled[0]);
				svf.process<SVF_LP_2>(floatDataOversampled[1]);

				floatDataOversampled[0] = svf.clip(floatDataOversampled[0],1);
				floatDataOversampled[1] = svf.clip(floatDataOversampled[1],1);
			#else
			floatDataOversampled[0] = fourPole.process(floatDataOversampled[0],fc,variationParameter*4);
			floatDataOversampled[1] = fourPole.process(floatDataOversampled[1],fc,variationParameter*4);
			#endif

			oversampler.downsample2(floatDataOversampled,filtered,1);
			filtered[0] *= 32767;
			out = filtered[0];
			//---------



	#endif

			//we add both stereo channels together for a mono delay
			int16_t itg = (__QADD16(__QADD16(fxBuffer[idx1], fxBuffer[idx2]) , (int16_t)(out*d->feedback)));
			//int16_t itg = (__QADD16(fxBuffer[idx1] , (int16_t)(out*d->feedback)));
			float val = itg/32767.f;
			if(val > 1.f) val = 1.f;
			else if(val < -1.f) val = -1.f;
			Delay_write(d, d->write++, val);
			//*signalFeedback = out;

			d->write &= FX_BUFFER_SIZE;
			if (d->validSamples <= FX_BUFFER_SIZE) ++d->validSamples;


			//*fxBuffer = out;//dryWetMixer(out,*signalAudio,d->dryWet);
			int16_t wet = spread ? pair[0] : out;

			if(channels == 2)
			{
				int16_t wet2 = spread ? pair[1] : out;

				x = __PKHBT(__SSAT(FxMix_sample(fxBuffer[idx1], wet, dryWet),16),   __SSAT(FxMix_sample(fxBuffer[idx2], wet2, dryWet),16), 16);
				//LERP dryWet
				*stereoOut = __QADD16(*stereoOut, x);
				stereoOut++;
			}
			else
			{
				int16_t tmp = __SSAT(FxMix_sample(fxBuffer[idx1], wet, dryWet),16);
				*monoOut = __SSAT(*monoOut + tmp, 16);
				monoOut+=2;
			}

			//*input1 = dryWet*out + (1-dryWet)* (*input1);
	#endif
	}
}

float interpolate(float a, float b, float x)
{
	return a*(1-x) + b*x;
}
static float delaySamples(unsigned type, float range, float timeCv)
{
	if(type == DELAY_NORMAL)
	{
		const float min = interpolate(LOW_MIN,HI_MIN,range);
		const float max = interpolate(LOW_MAX,HI_MAX,range);
		return interpolate(min,max,timeCv);
	}
	else
	{
		const float min = interpolate(LOW_MIN,HI_MIN,range);
		const float max = interpolate(LOW_MAX,HI_MAX*0.48f,range);
		return interpolate(min,max,timeCv);
	}

}

float calcDelayTime(Delay *d, float timeCv)
{
    return delaySamples(d->delayType, d->range, timeCv);
}

/* Retain the original DSP and two stored bytes. Only a deliberate panel
   edit moves onto the monotone TIM=RNG curve. Loading is lossless. */
float Delay_panelMs(unsigned ping, unsigned time, unsigned range)
{
    const float r = range / 127.f;
    return delaySamples(ping, r, (time / 127.f) * r) * (1000.f / REAL_FS);
}

unsigned Delay_panelPosition(unsigned ping, unsigned time, unsigned range)
{
    if (time == range) return time;
    const float ms = Delay_panelMs(ping, time, range);
    unsigned lo = 0, hi = 127;
    while (lo + 1 < hi) {
        const unsigned mid = (lo + hi) / 2;
        if (Delay_panelMs(ping, mid, mid) < ms) lo = mid;
        else hi = mid;
    }
    return ms - Delay_panelMs(ping, lo, lo) <= Delay_panelMs(ping, hi, hi) - ms ? lo : hi;
}

void Delay_setDelayTime(Delay* d, float t)
{




#if 1
	if(d->interpValue <=0)
	{
		d->delayTime = t;//rateFilter.process(t);


		//uint32_t offset = medianFilter(delayTime*SRAM_SIZE*range);
		float offset =  /*medianFilter*/(calcDelayTime(d, d->delayTime * d->range));
		//timeBuffer.write(offset);
		//offset = timeBuffer.getAverage();

		uint32_t offItg = (uint32_t)offset;
		d->fracReadNew = offset-offItg;


		//MainApplication::setLedTempo(offset/(float)(SAMPLE_RATE)*500.f);

		//newRead = medianFilter((uint32_t)(write-1-delayTime*SRAM_SIZE*range));
		d->newRead = (d->write-1-  offItg);

		//read = (uint32_t)(write-t*44100);
		if(d->delayType == DELAY_NORMAL)
		{
			d->newRead = d->newRead & (FX_BUFFER_SIZE);
		}
		else
		{
			d->newRead = d->newRead & (FX_BUFFER_SIZE>>1);
		}

		d->interpValue = 1.f;
		const float fadeSeconds = 0.01f;//100 ms
		const float fadeInSamps = REAL_FS * fadeSeconds;
		d->interpStep = 1.0f / fadeInSamps;
	}
	else
	{
		d->pendingDelayTime = t;
		d->timePending = 1;
	}
#else
	d->delayTime = t;

	d->oldRead = (uint32_t)(d->write - 1 -  (d->delayTime*d->bufferSize));
	d->oldRead = d->oldRead & (d->bufferSize);

#endif

}

void Delay_setFeedback(Delay* d, float fb)
{
	d->feedback = fb;
}
void Delay_setRange(Delay* d, float r)
{
	d->range = r;
	Delay_setDelayTime(d, d->delayTime);

}
void Delay_setFilter(Delay* d, float f)
{
	setOnePoleCoef(&d->tone, f*f);
	setOnePoleCoef(&d->tone2, f*f);
    setOnePoleCoef(&d->spreadTone[0], f*f);
    setOnePoleCoef(&d->spreadTone[1], f*f);
}

