/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_PERFORMANCE_SCENE_STORAGE_H
#define LXR_PERFORMANCE_SCENE_STORAGE_H

#include "ff.h"
#include "Performance/Scenes.h"

/* Private status for the kit loader, outside the FatFs result codes. */
#define LXR_KIT_LIMIT ((FRESULT)0x70)

const LxrSceneBank *lxr_scene_current_bank(void);
const uint8_t *lxr_scene_reference_kit(void);
void lxr_scene_commit(unsigned index, const LxrScene *scene);
void lxr_scene_saved(const uint8_t *base);
int lxr_kit_dirty(void);
FRESULT lxr_kit_stored_name(const char *path, char name[8], int *native);
FRESULT lxr_kit_read(const char *path, uint8_t *kit, char *name, int activate);
FRESULT lxr_kit_stage(const char *path, const uint8_t *kit, const char *name);
FRESULT lxr_scene_copy(unsigned index);
FRESULT lxr_scene_paste(unsigned index);
FRESULT lxr_scene_clear(unsigned index);
FRESULT lxr_scene_clear_all(void);
FRESULT lxr_scene_copy_all(void);
FRESULT lxr_scene_paste_all(void);

/* Called by the preset manager with an activated or successfully saved base kit. */
void lxr_scene_activate(const uint8_t *base);
void lxr_scene_activateEmbedded(const uint8_t *data, size_t size, const uint8_t *base);
#endif
