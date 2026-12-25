/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_FOREGROUND_SCRATCH_H
#define LXR_FOREGROUND_SCRATCH_H

#include "Performance/Scenes.h"

/* Eurorack main loop: kit transactions and WAV page fills run to completion.
   The audio service during an SD transfer only consumes published PCM pages. */
typedef union {
    uint8_t kit[LXR_KIT_WIRE_MAX];
    uint8_t wave[8960];
} LxrForegroundScratch;
extern LxrForegroundScratch lxr_foreground_scratch;

#endif
