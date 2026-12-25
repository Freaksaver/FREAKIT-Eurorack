/*
 * ResonantFilter.c
 *
 *  Created on: 05.04.2012
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */

#include "Soundengine/DSPAudio/ResonantFilter.h"
#include "Soundengine/DSPAudio/BufferTools.h"
#if LXR_CPU_PROFILE
#include "Soundengine/DiagnosticLog.h"
#endif


// to make the linker happy. __errno seems not defined
// so libm.a won't link without this int.
//int __errno;
//------------------------------------------------------------------------------------

//------------------------------------------------------------------------------------
IN_ITCM_RAM void SVF_setReso(ResonantFilter* filter, float feedback)
{
	filter->q = 1-feedback;
	if(filter->q<0.1f)filter->q = 0.02f;
}
//------------------------------------------------------------------------------------
void SVF_init(ResonantFilter* filter)
{
		filter->s1 = 0;
		filter->s2 = 0;

		filter->a =filter->b = 0;

		filter->f = 0.20f;
		filter->q = 0.9f;

		filter->drive = 0.315f;

		SVF_directSetFilterValue(filter,0.25f);

#if USE_SHAPER_NONLINEARITY
		setDistortionShape(&filter->shaper, 0);
#endif
}
//------------------------------------------------------------------------------------
void SVF_reset(ResonantFilter* filter)
{
	filter->s1 = 0;
	filter->s2 = 0;

#if ENABLE_NONLINEAR_INTEGRATORS
	filter->zi = 0;	//input z^(-1)
#endif

	filter->a = filter->b = 0;
}
//------------------------------------------------------------------------------------
IN_ITCM_RAM static float fastTanh(float var)
{
   if(var < -1.95f)     return -1.0f;
   else if(var > 1.95f) return  1.0f;
   else					return  4.15f*var/(4.29f+var*var);
}
//------------------------------------------------------------------------------------
static inline float fastTan(float x)
{
#if 1
	const float x2 = x*x;
	const float A = -15*x+x*x2;
	const float B = 3*(-5+2*x2);
	return A/B;
#else
	const float A = 5*(-21*x+2*x*x*x);
	const float B = 105-45*x*x+x*x*x*x;
	return A/B;
#endif
}
//------------------------------------------------------------------------------------
static inline void recalcCutoff(ResonantFilter* filter, float cutoff)
{
	if (cutoff != filter->coefficientCutoff)
	{
		filter->g = fastTan(M_PI * cutoff);
		filter->coefficientCutoff = cutoff;
	}
#if USE_SHAPER_NONLINEARITY
	setDistortionShape(&filter->shaper, filter->drive);
#endif
}
//------------------------------------------------------------------------------------
IN_ITCM_RAM void SVF_recalcFreq(ResonantFilter* filter)
{
	recalcCutoff(filter, filter->f);
}

IN_ITCM_RAM void SVF_recalcFreqOffset(ResonantFilter* filter, float offset)
{
	float cutoff = filter->f;
	if (offset != 0.f) {
		cutoff += offset;
		cutoff = cutoff < 0.f ? 0.f : cutoff > .45f ? .45f : cutoff;
	}
	recalcCutoff(filter, cutoff);
}
//------------------------------------------------------------------------------------
IN_ITCM_RAM void SVF_setDrive(ResonantFilter* filter,float drive)
{
#if USE_SHAPER_NONLINEARITY
	filter->drive = drive;
	setDistortionShape(&filter->shaper, filter->drive);
#else
	filter->drive =  0.4f + (drive)*(drive)*6;
#endif

}
//------------------------------------------------------------------------------------
IN_ITCM_RAM void SVF_directSetFilterValue(ResonantFilter* filter, float val)
{
	filter->f = val*(0.5f*0.90f);
	filter->g  = fastTan(M_PI * filter->f );
	filter->coefficientCutoff = filter->f;
}
//------------------------------------------------------------------------------------
//#if ENABLE_NONLINEAR_INTEGRATORS
static inline float tanhXdX(float x)
{
	const float a = x*x;
    // IIRC I got this as Pade-approx for tanh(sqrt(x))/sqrt(x)
	return ((a + 105)*a + 945) / ((15*a + 420)*a + 945);
}
//#endif
//------------------------------------------------------------------------------------
static inline float softClipTwo(float in)
{

	return in * tanhXdX(0.5f*in);

//	if(in > 0.76159415595576488811945828260479f) return fastTanh(in-0.76159415595576488811945828260479f)+0.76159415595576488811945828260479f;
//	if(in < -0.76159415595576488811945828260479f) return fastTanh(in+0.76159415595576488811945828260479f)-0.76159415595576488811945828260479f;

//	return in;
}
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
#include "Soundengine/DSPAudio/UnityShape.h"
unsigned SVF_unityReady;

void SVF_prepareUnity(void)
{
    /* Once before the codec starts. A compiler or FPU rounding change
       must fall back to the original calculation, never alter kit sound. */
    for (unsigned i = 0; i <= SVF_UNITY_MAX; ++i) {
        const float x = i * (1.f / 32767.f);
        if (SVF_unityTable.value[i] != softClipTwo(x)) return;
    }
    SVF_unityReady = 1;
}
#endif

/* Use the IEEE bit pattern so that -ffast-math cannot fold away
   the NaN check. Keep infinities unchanged as in the original guard. */
static inline float cleanState(float in)
{
    uint32_t bits;
    __builtin_memcpy(&bits, &in, sizeof bits);
    return (bits & 0x7fffffffu) > 0x7f800000u ? 0.f : in;
}

float removeMaliciousSample(float in) { return cleanState(in); }

#define USE_FMAF 0
//------------------------------------------------------------------------------------
// A zero block is an exact no-op only for a filter whose active state has settled.
static inline int SVF_isSilent(const ResonantFilter *filter, uint8_t type,
                               const int16_t *buf, uint8_t size)
{
	if (type == FILTER_NAIVE_2_POLE)
		return filter->a == 0.f && filter->b == 0.f && bufferTool_isSilent(buf, size);

#if ENABLE_NONLINEAR_INTEGRATORS
	if (filter->zi != 0.f) return 0;
#endif
	return filter->s1 == 0.f && filter->s2 == 0.f && bufferTool_isSilent(buf, size);
}

#if !USE_SHAPER_NONLINEARITY
/* Separate the independent input saturators from the recursive state.
   Keep the same order of operations at the clipping and conversion steps. */
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
IN_ITCM_RAM
#endif
static __attribute__((noinline)) void shapeInput(const int16_t *restrict src, float *restrict dst, float drive, unsigned size)
{
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
    if (drive == 1.f && SVF_unityReady) {
        for (unsigned n = 0; n < size; ++n) {
            const int sample = src[n];
            const unsigned magnitude = sample < 0 ? -sample : sample;
            if (magnitude <= SVF_UNITY_MAX) {
                const float y = SVF_unityTable.value[magnitude];
                dst[n] = sample < 0 ? -y : y;
            } else {
                dst[n] = softClipTwo(sample * (1.f / 32767.f));
            }
        }
        return;
    }
#endif
    for (unsigned n = 0; n < size; ++n)
        dst[n] = softClipTwo((src[n] / 32767.f) * drive);
}
#endif

/* ARM GCC emits VMINNM/VMAXNM. Clang on Mac schedules comparisons faster. */
static inline float clampLP2(float x)
{
#if defined(__ARM_ARCH_7EM__)
    return fmaxf(-1.f, fminf(1.f, x));
#else
    if (x > 1.f) x = 1.f;
    else if (x < -1.f) x = -1.f;
    return x;
#endif
}

/* Keep the closed-filter case out of scarce ITCM. At zero the integrators
   would otherwise hold the last sample indefinitely. Fade it over one block. */
static __attribute__((noinline)) void closeLP2(ResonantFilter *filter, int16_t *buf, unsigned size)
{
    if (!size) return;
    if (filter->b == 0.f) {
        bufferTool_clearBuffer(buf, size);
    } else {
        const float step = filter->b * FILTER_GAIN / size;
        for (unsigned i = 0; i < size; ++i)
            buf[i] = (int16_t)(step * (size - 1u - i));
    }
    filter->a = filter->b = 0.f;
}

/* Both voice paths share one LP2 loop and keep both states in registers. */
static IN_ITCM_RAM __attribute__((noinline)) void processLP2(ResonantFilter *filter, int16_t *buf, unsigned size)
{
    // Use the same envelope and offset as the other filter modes.
    const float f = filter->coefficientCutoff * 2.21f;
    if (f == 0.f) {
        closeLP2(filter, buf, size);
        return;
    }
    const float feedback = 1.f - filter->q;
    const float q = feedback * 1.4 + feedback / (1.0 - f);
    const float drive = filter->drive;
    float a = filter->a, b = filter->b;
    for (unsigned i = 0; i < size; ++i) {
        const float x = softClipTwo((buf[i] / 32767.f) * drive);
        a += f * ((x - a) + q * (a - b));
        a = clampLP2(a);
        b += f * (a - b);
        b = clampLP2(b);
        buf[i] = (int16_t)(b * FILTER_GAIN);
    }
    filter->a = a;
    filter->b = b;
}

#if !USE_SHAPER_NONLINEARITY && !ENABLE_NONLINEAR_INTEGRATORS && !USE_FMAF
#ifdef FREAKIT_EURO_STANDARD
/* Standard LP/HP share the nonlinear feedback and the input shaper.
   Compute gains once per block. Reuse the input scratch for the output
   so clipping and integer conversion stay outside the recursive loop. */
static IN_ITCM_RAM __attribute__((noinline)) void processLPHP(ResonantFilter *filter,
        int16_t *restrict buf, float *restrict inputs, unsigned size, float f, float R, int hp)
{
    const float g0 = 1.f / (1.f + f*2*R);
    const float f1 = (f*f)*g0;
    const float inv = 1.f / (1.f + f1);
    const float fg = f*g0;
    /* Approximate 2*tanh(s1/2) with a bounded cubic. Reduce the correction
       near Nyquist, where the second integrator amplifies feedback errors. */
    const float limit = fminf(.225f, .8f*inv);
    float s1 = filter->s1, s2 = filter->s2;
    for (unsigned i = 0; i < size; ++i) {
        const float x = inputs[i];
        const float low = (f1*x + s2 + fg*s1)*inv;
        const float v = s1*s1;
        const float clipped = s1*(1.f-fminf(limit, v*.075f));
        const float band = (clipped + f*(x - low))*g0;
        s1 = 2.f*band - clipped;  /* trapezoidal integrator update */
        s2 += 2.f*f*band;
        inputs[i] = hp ? x - 2.f*R*band - low : low;
    }
    if (hp) {
        for (unsigned i = 0; i < size; ++i)
            buf[i] = __SSAT((int32_t)(inputs[i]*FILTER_GAIN), 16);
    } else {
        for (unsigned i = 0; i < size; ++i)
            buf[i] = (int16_t)(fastTanh(inputs[i])*FILTER_GAIN);
    }
    filter->s1 = s1;
    filter->s2 = s2;
}
#else
/* Keep the LP integrators local across the block. The input shaper and
   the final transfer function keep their original order of operations. */
static inline int16_t lpSample(float x, float f, float R, float g0, float f1,
                               float clipped, float *s1, float *s2)
{
    const float y1 = (f1*x + *s2 + f*g0*(*s1)) / (f1 + 1.f);
    const float xx = x - y1;
    const float y0 = (clipped + f*xx)*g0;
    *s1 = clipped + 2*f*(xx - 2*R*y0);
    *s2 += 2*f*y0;
    const int32_t sample = fastTanh(y1) * FILTER_GAIN;
    return __SSAT(sample, 16);
}

static IN_ITCM_RAM __attribute__((noinline)) void processLP(ResonantFilter *filter,
        int16_t *restrict buf, const float *restrict inputs, unsigned size, float f, float R)
{
    const float g0 = 1.f / (1.f + f*2*R);
    const float f1 = (f*f)*g0;
    float s1 = filter->s1, s2 = filter->s2;
    unsigned i = 0;
    /* In tanhXdX(s1/2), a <= 2^-24 makes both polynomials round to
       945.f (largest increment < 2^-15, half an ulp). The ratio is 1.
       Check each sample until the first exit, then keep the hot loop
       branch-free with respect to the state magnitude. */
    for (; i < size && fabsf(s1) <= 0x1p-11f; ++i)
        buf[i] = lpSample(inputs[i], f, R, g0, f1, s1, &s1, &s2);
    for (; i < size; ++i)
        buf[i] = lpSample(inputs[i], f, R, g0, f1, softClipTwo(s1), &s1, &s2);
    filter->s1 = s1;
    filter->s2 = s2;
}
#endif
#endif

IN_ITCM_RAM void SVF_calcBlockZDF(ResonantFilter* filter, const uint8_t type, int16_t* buf, const uint8_t size)
{
	uint8_t i;
	const float f 	= filter->g;
	//fix unstable filter for high f and r settings
	const float R 	= filter->f >= 0.4499f ? 1 : filter->q;
	const float ff 	= f*f;

	if (type == FILTER_OFF || SVF_isSilent(filter, type, buf, size)) return;
#if LXR_CPU_PROFILE
    const uint32_t started = DWT->CYCCNT;
#endif
	if (type == FILTER_NAIVE_2_POLE) {
        processLP2(filter, buf, size);
    } else {

		filter->s1 = cleanState(filter->s1);
		filter->s2 = cleanState(filter->s2);
#if !ENABLE_NONLINEAR_INTEGRATORS && !USE_FMAF
		// With linear integrators both gains are constant for this block.
		const float g0 = 1.f / (1.f + f*2*R);
		const float f1 = ff*g0;
#endif
#if !USE_SHAPER_NONLINEARITY
        float inputs[size ? size : 1];
        shapeInput(buf, inputs, filter->drive, size);
#endif
#if !USE_SHAPER_NONLINEARITY && !ENABLE_NONLINEAR_INTEGRATORS && !USE_FMAF
#ifdef FREAKIT_EURO_STANDARD
        if (type == FILTER_LP || type == FILTER_HP) {
            processLPHP(filter, buf, inputs, size, f, R, type == FILTER_HP);
#else
        if (type == FILTER_LP) {
            processLP(filter, buf, inputs, size, f, R);
#endif
        } else
#endif
		for(i=0;i<size;i++)
		{




	#if USE_SHAPER_NONLINEARITY
			const float x = (buf[i]/((float)0x7fff));
	#else
			const float x = inputs[i];
	#endif

	#if ENABLE_NONLINEAR_INTEGRATORS
			// input with half sample delay, for non-linearities
			float ih = 0.5f * (x + filter->zi);
			filter->zi = x;
	#endif

			// evaluate the non-linear gains
			/*
			You can travially remove any saturator by setting the corresponding gain t0,...,t1 to 1. Also, you can simply scale any saturator (i.e. change clipping threshold) to 1/a*tanh(a*x) by writing
			double t1 = tanhXdX(a*s[0]);
			*/
	#if ENABLE_NONLINEAR_INTEGRATORS
			const float scale = 0.5f;
			const float t0 = tanhXdX(scale* (ih - 2*R*filter->s1 - filter->s2 ) );
			const float t1 = tanhXdX(scale* (filter->s1 ) );
	#else
			const float t0 = 1;
			const float t1 = 1;
	#endif

			// g# the denominators for solutions of individual stages

#if !USE_FMAF && ENABLE_NONLINEAR_INTEGRATORS
			const float g0 = 1.f / (1.f + f*t0*2*R);
#elif USE_FMAF
			//result = a × b + c
			const float g0 = 1.f / fmaf(f*t0 , 2.f*R, 1.f);
#endif
			const float s1 = filter->s1;
			const float s2 = filter->s2;

			// solve feedback
#if ENABLE_NONLINEAR_INTEGRATORS || USE_FMAF
			const float f1 = ff*g0*t0*t1;
#endif

#if !USE_FMAF
			float y1=(f1*x+s2+f*g0*t1*s1)/(f1+1);
#else
			const float tmpA = fmaf(f1, x, s2);
			const float tmpB = fmaf(f*g0, t1*s1, tmpA);
			const float y1 =  tmpB / (f1+1);
#endif


			// solve the remaining stages with nonlinear gain
			 const float xx = t0*(x - y1);
			 const float clippedS1 = softClipTwo(s1);
			 const float y0 = (clippedS1 + f*xx)*g0;

#if !USE_FMAF
			filter->s1   = clippedS1 + 2*f*(xx - t0*2*R*y0);
#else
			 filter->s1 = fmaf(2*f , (xx - t0*2*R*y0), clippedS1);
#endif

#if !USE_FMAF
			filter->s2   = (filter->s2)    + 2*f* t1*y0;
#else
			//result = a × b + c
			filter->s2 = fmaf(2*f , t1*y0, filter->s2);
#endif

			int32_t tmp;
			switch(type)
			{
			default:
				return;
				break;
			case FILTER_LP:
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * fastTanh( distortion_calcSampleFloat(&filter->shaper, y1));
	#else
				tmp = fastTanh(y1) * 0x7fff ;//FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
				break;

			case FILTER_HP:
			{
				const float ugb = 2*R*y0;
				const float h = x - ugb - y1;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, h);

	#else
				tmp = h * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
				break;

			case FILTER_BP:
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, y0);
	#else
				tmp = y0 * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
				break;

			case FILTER_UNITY_BP:
			{
				const float ugb = 2*R*y0;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, ugb);
	#else
				tmp = ugb * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
				break;

			case FILTER_NOTCH:
			{
				const float ugb = 2*R*y0;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, (x-ugb));
	#else
				tmp = (x-ugb) * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
				break;

			case FILTER_PEAK:
			{
				const float ugb = 2*R*y0;
				const float h = x - ugb - y1;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, (y1-h));
	#else
				tmp = (y1-h) * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
			break;

			}

		}
	}
#if LXR_CPU_PROFILE
    audioCpuProfile.filterCycles += DWT->CYCCNT - started;
#endif
}


//----------------------------------------------------------------------
/* Standard uses the independent send reverb. Keep the legacy voice
   fallback only on builds with a caller, or for host regression tests. */
#if !defined(FREAKIT_EURO_STANDARD) || !defined(STM32F765xx) || USE_REVERB
IN_ITCM_RAM void SVF_calcBlockCheapZDF(ResonantFilter* filter, const uint8_t type, int16_t* buf, const uint8_t size)
{
	uint8_t i;
	const float f 	= filter->g;
	//fix unstable filter for high f and r settings
	const float R 	= filter->f >= 0.4499f ? 1 : filter->q;
	const float ff 	= f*f;

	if (type == FILTER_OFF || SVF_isSilent(filter, type, buf, size)) return;
#if LXR_CPU_PROFILE
    const uint32_t started = DWT->CYCCNT;
#endif
	if (type == FILTER_NAIVE_2_POLE) {
        processLP2(filter, buf, size);
    } else {

		for(i=0;i<size;i++)
		{
	#if USE_SHAPER_NONLINEARITY
			const float x = (buf[i]/((float)0x7fff));
	#else
			const float x = softClipTwo((buf[i]/((float)0x7fff))*filter->drive);
	#endif

	#if 0
			// input with half sample delay, for non-linearities
			float ih = 0.5f * (x + filter->zi);
			filter->zi = x;
	#endif

			// evaluate the non-linear gains
			/*
			You can travially remove any saturator by setting the corresponding gain t0,...,t1 to 1. Also, you can simply scale any saturator (i.e. change clipping threshold) to 1/a*tanh(a*x) by writing
			double t1 = tanhXdX(a*s[0]);
			*/
	#if 0
			const float scale = 0.5f;
			const float t0 = tanhXdX(scale* (ih - 2*R*filter->s1 - filter->s2 ) );
			const float t1 = tanhXdX(scale* (filter->s1 ) );
	#else
			const float t0 = 1;
			const float t1 = 1;
	#endif

			// g# the denominators for solutions of individual stages
#if !USE_FMAF
			const float g0 = 1.f / (1.f + f*t0*2*R);
#else

			//result = a × b + c
			const float g0 = 1.f / fmaf(f*t0 , 2.f*R, 1.f);
#endif
			const float s1 = filter->s1;
			const float s2 = filter->s2;

			// solve feedback
			const float f1 = ff*g0*t0*t1;
			//float y1=(f1*x+s2+f*g0*t1*s1)/(f1+1);
			const float tmpA = fmaf(f1, x, s2);
			const float tmpB = fmaf(f*g0, t1*s1, tmpA);
			const float y1 =  tmpB / (f1+1);


			// solve the remaining stages with nonlinear gain
			 const float xx = t0*(x - y1);
			 const float y0 = (softClipTwo(s1) + f*xx)*g0;

#if !USE_FMAF
			filter->s1   = softClipTwo(filter->s1) + 2*f*(xx - t0*2*R*y0);
#else
			 filter->s1 = fmaf(2*f , (xx - t0*2*R*y0), softClipTwo(filter->s1));
#endif

#if !USE_FMAF
			filter->s2   = (filter->s2)    + 2*f* t1*y0;
#else
			//result = a × b + c
			filter->s2 = fmaf(2*f , t1*y0, filter->s2);
#endif

			int32_t tmp;
			switch(type)
			{
			default:
				return;
				break;
			case FILTER_LP:
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * fastTanh( distortion_calcSampleFloat(&filter->shaper, y1));
	#else
				tmp = fastTanh(y1) * 0x7fff ;//FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
				break;

			case FILTER_HP:
			{
				const float ugb = 2*R*y0;
				const float h = x - ugb - y1;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, h);
	#else
				tmp = h * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
				break;

			case FILTER_BP:
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, y0);
	#else
				tmp = y0 * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
				break;

			case FILTER_UNITY_BP:
			{
				const float ugb = 2*R*y0;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, ugb);
	#else
				tmp = ugb * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
				break;

			case FILTER_NOTCH:
			{
				const float ugb = 2*R*y0;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, (x-ugb));
	#else
				tmp = (x-ugb) * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
				break;

			case FILTER_PEAK:
			{
				const float ugb = 2*R*y0;
				const float h = x - ugb - y1;
	#if USE_SHAPER_NONLINEARITY

				buf[i] = FILTER_GAIN * distortion_calcSampleFloat(&filter->shaper, (y1-h));
	#else
				tmp = (y1-h) * FILTER_GAIN;
				buf[i] = __SSAT(tmp,16);
	#endif
			}
				break;

				}
			buf[i] = __SSAT(buf[i],16);
		}
	}
#if LXR_CPU_PROFILE
    audioCpuProfile.filterCycles += DWT->CYCCNT - started;
#endif
}
#endif
