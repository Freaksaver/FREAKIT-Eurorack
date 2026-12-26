/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_KIT_FILES_H
#define LXR_KIT_FILES_H
#include "Preset/SdFiles.h"
/* The current directory is PROJ00. Never write during lookup. */
FRESULT lxr_kit_find(unsigned slot, char path[13]);
FRESULT lxr_kit_store(unsigned slot, const uint8_t *kit, const char name[8], int confirmed);
#endif
