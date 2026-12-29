/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "Performance/Scenes.h"
#include "Parameters.h"

/* FK01 / LXPS v1 primitives shared by contiguous and block I/O. */
static inline unsigned sceneRead16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline void sceneWrite16(uint8_t *p, unsigned value) { p[0] = value; p[1] = value >> 8; }

static inline uint32_t sceneWireUpdate(uint32_t crc, const uint8_t *data, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
    }
    return crc;
}

static const uint8_t sceneWireHeader[] = {'L','X','P','S',1,LXR_SCENE_COUNT,0,0};

#define LXR_KIT_MAGIC "FK01"
#define SCENE_BASE_MAX (LXR_KIT_WIRE_MAX - LXR_SCENE_WIRE_MAX - 12)
#define SCENE_BASE_MIN (8 + PAR_RACK_TAG)

// Use only side-effect-free arguments. Keep the M7 validation code unchanged.
#define SCENE_ENTRY_INVALID(id, p, i, previous) \
    ((id) >= END_OF_SOUND_PARAMETERS || (p)[2] > 127 || (p)[4] || (p)[5] || ((i) && (id) <= (previous)))
