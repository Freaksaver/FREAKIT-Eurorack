/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "Soundengine/DSPAudio/AvSample.h"

typedef struct {
    uint32_t data, sourceFrames, frames, rate;
    uint8_t channels, bytes;
} AvWave;

/* Both APIs run in the control loop. Positions/counts use the native rate. */
AvSampleResult av_wave_open(AvWave *wave, AvSampleRead read, void *context);
unsigned av_wave_read(const AvWave *wave, AvSampleRead read, void *context,
                      uint32_t position, int16_t *destination, unsigned capacity);
