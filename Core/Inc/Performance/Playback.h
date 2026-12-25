/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_PERFORMANCE_PLAYBACK_H
#define LXR_PERFORMANCE_PLAYBACK_H

#include "Performance/Scenes.h"
#ifdef FREAKIT_DESKTOP_SCENES
#include "SceneRam.h"
typedef SceneRam LxrPlayScene;
#else
typedef LxrScene LxrPlayScene;
#endif

// Scene smoothing uses the original 64-frame time step on the module and both hosts.
static inline unsigned lxr_scene_smooth(unsigned current, unsigned target)
{
#ifdef FREAKIT_TEST_128
    const unsigned steps = 2;
#else
    const unsigned steps = 1;
#endif
    for (unsigned i = 0; i < steps; ++i) {
        const int delta = (int)target - (int)current;
        if (delta <= 3 && delta >= -3) return target;
        current = (int)current + delta / 4;
    }
    return current;
}

void lxr_scene_prepare(const uint8_t *base, const LxrPlayScene *scene, unsigned amount, int changed);
typedef int (*LxrSceneOverrideLookup)(unsigned parameter, unsigned module, uint32_t generation);
void lxr_scene_prepare_with_overrides(const uint8_t *base, const LxrPlayScene *scene, unsigned amount, int changed,
                                     int overridesChanged, LxrSceneOverrideLookup lookup, uint32_t generation);
void lxr_scene_clear_playback(void);
const uint8_t *lxr_scene_dsp_kit(const uint8_t *base);

#endif
