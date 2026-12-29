/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_PERFORMANCE_SCENES_H
#define LXR_PERFORMANCE_SCENES_H

#include <stddef.h>
#include <stdint.h>

enum {
    LXR_SCENE_COUNT = 7,
    LXR_SCENE_NAME = 16,
    LXR_SCENE_MAX_ENTRIES = 384,
    LXR_SCENE_FULL = 1000,
    LXR_SCENE_WIRE_MAX = 12 + LXR_SCENE_COUNT * (LXR_SCENE_NAME + 2 + LXR_SCENE_MAX_ENTRIES * 6)
};

typedef struct {
    uint16_t parameter;
    uint8_t module, target;
#ifndef FREAKIT_EURO_RAM
    uint8_t mode, reserved;
#endif
} LxrSceneEntry;

/* LXPS v1 rejects nonzero mode and reserved before committing a bank.
   The hardware needs only the validated fields. Keep the public host ABI. */
#ifdef FREAKIT_EURO_RAM
#define LXR_ENTRY_MODE(entry) 0u
#define LXR_ENTRY_RESERVED(entry) 0u
#else
#define LXR_ENTRY_MODE(entry) ((entry)->mode)
#define LXR_ENTRY_RESERVED(entry) ((entry)->reserved)
#endif

typedef struct {
    char name[LXR_SCENE_NAME];
    uint16_t count;
    LxrSceneEntry entries[LXR_SCENE_MAX_ENTRIES];
} LxrScene;

typedef struct {
    LxrScene scenes[LXR_SCENE_COUNT];
} LxrSceneBank;

/* FK01 + base length + reserved + named kit + scene bank + CRC32. */
enum { LXR_KIT_WIRE_MAX = 12 + 2048 + LXR_SCENE_WIRE_MAX };
size_t lxr_kit_finish(uint8_t *file, size_t base, size_t scenes);
size_t lxr_kit_validate(const uint8_t *file, size_t size);
LxrScene *lxr_scene_at(LxrSceneBank *bank, unsigned index);
int duck_depth_parameter(unsigned id);
void lxr_scene_map(const uint8_t *kit, int8_t *map);
int lxr_scene_entry_valid(const LxrSceneEntry *entry, const int8_t *map);
int lxr_scene_module(const uint8_t *kit, unsigned parameter);
int lxr_scene_set(LxrScene *scene, unsigned parameter, unsigned module, unsigned target);
const LxrSceneEntry *lxr_scene_find(const LxrScene *scene, unsigned parameter);
int lxr_scene_has(const LxrScene *scene, unsigned parameter);
unsigned lxr_scene_filter(LxrScene *scene, const uint8_t *kit);
size_t lxr_scene_encode(const LxrSceneBank *bank, uint8_t *out, size_t capacity);
int lxr_scene_decode(LxrSceneBank *bank, const uint8_t *data, size_t size);
uint8_t lxr_scene_interpolate(uint8_t base, uint8_t target, unsigned permille);
unsigned lxr_scene_cv(float normalized, unsigned bipolar, unsigned inverted);

#endif
