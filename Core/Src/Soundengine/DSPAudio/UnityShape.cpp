/* SPDX-License-Identifier: GPL-3.0-only */
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
#include "Soundengine/DSPAudio/UnityShape.h"

/* Evaluate the M7 fused operations at compile time. SVF_prepareUnity
   checks every entry against the live filter before enabling the cache. */
static constexpr UnityShape makeUnityShape()
{
    UnityShape table{};
    for (unsigned i = 0; i <= SVF_UNITY_MAX; ++i) {
        const float x = i * (1.f / 32767.f);
        const float h = x * .5f;
        const float a = h*h;
        const float num = __builtin_fmaf(a, a+105.f, 945.f);
        const float den = __builtin_fmaf(a, __builtin_fmaf(a, 15.f, 420.f), 945.f);
        table.value[i] = x * (num / den);
    }
    return table;
}

constinit const UnityShape SVF_unityTable = makeUnityShape();
#endif
