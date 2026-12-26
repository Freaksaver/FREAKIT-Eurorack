/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_COMPONENT_BANK_H
#define LXR_COMPONENT_BANK_H

#include "Preset/SdFiles.h"
#include "Preset/ComponentPreset.h"

/* Bank and item indices are zero-based. Call from the foreground only. */
/* first is the lowest occupied index, end is one past the highest. Both are zero for an empty bank. */
FRESULT lxr_component_bank_span(const char *id, unsigned bank, unsigned *first, unsigned *end);
FRESULT lxr_component_bank_name(const char *id, unsigned bank, unsigned item, char name[17]);
FRESULT lxr_component_bank_load(const char *id, unsigned bank, unsigned item, LxrComponentPreset *preset);
/* Empty indices can be saved directly. Replacing a record requires overwrite. */
FRESULT lxr_component_bank_save(unsigned bank, unsigned item, const LxrComponentPreset *preset, int overwrite);

#endif
