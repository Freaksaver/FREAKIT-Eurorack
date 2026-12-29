/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

void duck_reset(void);
void duck_tempo(float bpm);
float duck_tempo_bpm(const uint8_t *kit);
unsigned duck_estimated_bpm(void);
/* Audio thread, after duck_prepare: samples since the selected edge or UINT32_MAX. */
uint32_t duck_chopper_clock(const uint8_t *kit, float *bpm);
void duck_trigger(unsigned zeroBasedTrigger);
void duck_cv(unsigned zeroBasedInput, float normalized);
void duck_prepare(const uint8_t *kit);
/* Unipolar attenuation, sampled at the matrix control rate. */
float duck_modulation(void);
int duck_active(unsigned target);
void duck_apply(unsigned target, int16_t *samples, unsigned frames, unsigned stride, unsigned channels);

#ifdef __cplusplus
}
#endif
