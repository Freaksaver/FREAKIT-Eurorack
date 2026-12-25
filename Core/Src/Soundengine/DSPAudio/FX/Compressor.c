/*
 * Compressor.c
 *
 *  Created on: Aug 27, 2020
 *      Author: julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */

#include "Soundengine/DSPAudio/FX/FxMix.h"
#include "Soundengine/DSPAudio/FX/Compressor.h"
#include "math.h"
#include "main.h"
#include <string.h>


enum
{
	RATIO_1,
	RATIO_2,
	RATIO_3,
	RATIO_4,
	RATIO_6,
	RATIO_8
};

static const double DC_OFFSET = 1.0E-25;

void Compressor_init(Compressor *c)
{
	c->attack = 0.1;
	c->release = 300;

	//c->filter = 0.0;
	c->env = 0.0;
	c->tresh = 3;
	c->markupGain = 1.0f;

}

#ifdef FREAKIT_EURO_STANDARD
/* Centers c = 1 + (i + 1/2)/16. Keep the range reduction in double
   and round once to the float used by the original detector and gain. */
static const struct { double reciprocal, logCenter, scale; } gainTable[16] = {
    {0.96969696969696972, 0.030771658666753687, 1},
    {0.91428571428571426, 0.089612158689687138, 0.9576032806985737},
    {0.86486486486486491, 0.14518200984449789, 0.91700404320467122},
    {0.82051282051282048, 0.19782574332991987, 0.87812608018664973},
    {0.78048780487804881, 0.24783616390458127, 0.8408964152537145},
    {0.7441860465116279, 0.2954642128938359, 0.80524516597462714},
    {0.71111111111111114, 0.34092658697059319, 0.77110541270397037},
    {0.68085106382978722, 0.38441169891033206, 0.73841307296974967},
    {0.65306122448979587, 0.42608439531090009, 0.70710678118654757},
    {0.62745098039215685, 0.46608972992459924, 0.67712777346844633},
    {0.60377358490566035, 0.50455601075239531, 0.64841977732550482},
    {0.58181818181818179, 0.54159728243274441, 0.620928906036742},
    {0.56140350877192979, 0.57731536503482361, 0.59460355750136051},
    {0.5423728813559322, 0.61180154110599294, 0.56939431737834578},
    {0.52459016393442626, 0.6451379613735847, 0.54525386633262884},
    {0.50793650793650791, 0.67739882359180614, 0.52213689121370688},
};

static inline float detectorLog(float x)
{
    uint32_t bits;
    memcpy(&bits, &x, sizeof bits);
    if (bits == 0x3f800000u) return 0.f;
    const int exponent = (int)(bits >> 23) - 127;
    if (exponent < -126 || exponent > 127) return logf(x);
    const unsigned i = (bits >> 19) & 15u;
    bits = (bits & 0x7fffffu) | 0x3f800000u;
    float mantissa;
    memcpy(&mantissa, &bits, sizeof bits);
    const double r = mantissa * gainTable[i].reciprocal - 1.;
    /* |r| <= 1/33. Expand log(1+r) on this short interval. */
    const double residual = r*(1. + r*(-.5 + r*(1./3. + r*(-.25 + r*(.2 - r/6.)))));
    return (float)(exponent * 0.69314718055994530942 + gainTable[i].logCenter + residual);
}

static inline float gainExp(float x)
{
    if (!(x <= 0.f && x >= -12.f)) return expf(x);
    /* Nearest 1/16 octave. Integer power of two via the float exponent.
       The polynomial sees at most ln(2)/32 in either direction. */
    const unsigned k = (unsigned)(x * -23.083120654223414f + .5f);
    const uint32_t bits = (127u - (k >> 4)) << 23;
    float scale;
    memcpy(&scale, &bits, sizeof scale);
    const double z = (double)x + k * 0.04332169878499658184;
    const double expZ = 1. + z*(1. + z*(.5 + z*(1./6. + z*(1./24. + z/120.))));
    return (float)(scale * gainTable[k & 15u].scale * expZ);
}
#endif

// linear -> dB conversion
static double lin2dB( double lin ) {
	static const double LOG_2_DB = 8.6858896380650365530225783783321;	// 20 / ln( 10 )
#ifdef FREAKIT_EURO_STANDARD
    return detectorLog((float)lin) * LOG_2_DB;
#else
    return logf(lin) * LOG_2_DB;
#endif
}

// dB -> linear conversion
static double dB2lin( double dB ) {
	static const double DB_2_LOG = 0.11512925464970228420089957273422;	// ln( 10 ) / 20
#ifdef FREAKIT_EURO_STANDARD
    return gainExp((float)(dB * DB_2_LOG));
#else
    return expf(dB * DB_2_LOG);
#endif
}

//att/release, time in ms to reach 63% of final value
void Compressor_setAttack(Compressor *c, float a)
{
	c->attack = 0.03f + a *100.f; //[ms]
	c->attack = exp( -1000.0 / ( c->attack * REAL_FS ) );
}
void Compressor_setTreshold(Compressor *c, float t)
{
	c->tresh = -96 + t*96; //[-96:0]dB
}

void Compressor_setGain(Compressor *c, float g)
{
	c->markupGain = 1.f + g*2;
}
void Compressor_setRelease(Compressor *c, float r)
{
	c->release = 25+r*175.f; //[ms]
	c->release = exp( -1000.0 / ( c->release * REAL_FS ) );
}

void Compressor_setRatio(Compressor *c, uint8_t r)
{
	switch(r)
	{
	default:
	case RATIO_1:
		c->ratio = 1.0f;
		break;

	case RATIO_2:
		c->ratio = 0.5f;
		break;
	case RATIO_3:
		c->ratio = 1.f/3.f;
		break;
	case RATIO_4:
		c->ratio = 0.25f;
		break;
	case RATIO_6:
		c->ratio = 1.f/6.f;
		break;
	case RATIO_8:
		c->ratio = 0.125f;
		break;
	}
}

/* Stay just below threshold when skipping the logarithm. Values close
   to the knee still take the original dB path, including its rounding. */
static inline double compressorGain(Compressor *c, float magnitude, float quiet)
{
    double over = 0.0;
    if (magnitude >= quiet) {
        over = lin2dB(magnitude + DC_OFFSET) - c->tresh;
        if (over < 0.0) over = 0.0;
    }
    const double coeff = over > c->env ? c->attack : c->release;
    c->env = over + coeff * (c->env - over);
    if (c->env == 0.0 || c->ratio == 1.f) return 1.0;
    return dB2lin(c->env * (c->ratio - 1.0));
}

void Compressor_process(Compressor *c, int16_t *fxBuffer, int16_t *outL, int16_t *outR,
                        uint16_t size, uint8_t channels, float dryWet)
{
    const float quiet = (float)dB2lin(c->tresh) * .9999f;
    if (channels == 2 && dryWet == FX_WET_ONLY) {
        /* Both gain factors are binary32. Their product in binary64 is
           exact, as is the original sample times gain before markup. */
        const double markup = c->markupGain;
        for (unsigned i = 0; i < size; ++i) {
            const int16_t l = fxBuffer[i*2], r = fxBuffer[i*2+1];
            if (!(l | r)) {
                c->env *= c->release;
                continue;
            }
            const double gain = compressorGain(c, fabsf((l + r) / 65536.f), quiet) * markup;
            const int16_t left = __SSAT(l * gain, 16);
            const int16_t right = __SSAT(r * gain, 16);
            const uint32_t wet = __PKHBT(left, right, 16);
            uint32_t pair;
            memcpy(&pair, outL + i*2, sizeof pair);
            pair = __QADD16(pair, wet);
            memcpy(outL + i*2, &pair, sizeof pair);
        }
        return;
    }
    if (channels == 2) {
        int32_t *stereoOut = (int32_t *)outL;
        for (unsigned i = 0; i < size; ++i) {
            const int16_t l = fxBuffer[i*2], r = fxBuffer[i*2+1];
            const double gr = compressorGain(c, fabsf((l + r) / 65536.f), quiet);
            const int16_t left = __SSAT(l * gr * c->markupGain, 16);
            const int16_t right = __SSAT(r * gr * c->markupGain, 16);
            const int32_t x = __PKHBT(FxMix_sample(l, left, dryWet), FxMix_sample(r, right, dryWet), 16);
            stereoOut[i] = __QADD16(stereoOut[i], x);
        }
    } else {
        for (unsigned i = 0; i < size; ++i) {
            const int16_t in = fxBuffer[i*2];
            const double gr = compressorGain(c, fabsf(in / 32768.f), quiet);
            const int16_t wet = in * gr * c->markupGain;
            const int16_t dw = FxMix_sample(in, wet, dryWet);
            outL[i*2] = __QADD16(outL[i*2], dw);
        }
    }
}
