/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_FX_MIX_H
#define LXR_FX_MIX_H

#include "Soundengine/globals.h"

#define FX_WET_ONLY 2.f

static inline int32_t FxMix_sample(int16_t dry, int16_t wet, float mix)
{
    if (mix == FX_WET_ONLY) return wet;
    return dry + __SSAT((wet - dry) * mix, 16);
}

#endif
