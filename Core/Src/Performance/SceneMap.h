/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "Parameters.h"
#include "Performance/OutputFx.h"

/* One owner per cache. The panel and audio interrupt may run concurrently. */
typedef struct {
    uint8_t layout[13 + LXR_MASTER_SLOTS];
    uint8_t valid;
    int8_t modules[END_OF_SOUND_PARAMETERS];
} SceneMap;

int lxr_scene_refresh_map(SceneMap *cache, const uint8_t *kit);
