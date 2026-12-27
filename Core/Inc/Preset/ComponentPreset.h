/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_COMPONENT_PRESET_H
#define LXR_COMPONENT_PRESET_H

#include <stdint.h>

typedef enum {
    LXR_COMPONENT_SOUND,
    LXR_COMPONENT_FX
} LxrComponentKind;

/* Shared Eurorack profile. Each ID is scoped to the component's permanent string ID. */
enum {
    LXR_LIBRARY_VOICES = 6, LXR_LIBRARY_SENDS = 3,
    LXR_COMPONENT_BANKS = 8, LXR_COMPONENT_BANK_LIMIT = 999,
    LXR_COMPONENT_EDIT_SIZE = 20, LXR_COMPONENT_MAX_CONTROLS = 48 + LXR_COMPONENT_EDIT_SIZE,
    LXR_COMPONENT_MAX_VALUES = 48, LXR_COMPONENT_HEADER_SIZE = 62,
    LXR_COMPONENT_V1_SIZE = LXR_COMPONENT_HEADER_SIZE + LXR_COMPONENT_MAX_VALUES + 2,
    LXR_COMPONENT_WIRE_SIZE = LXR_COMPONENT_HEADER_SIZE + 2 * LXR_COMPONENT_MAX_VALUES + 2
};

typedef struct LxrComponentPreset {
    char id[40];
    char name[17];
    uint8_t count, values[LXR_COMPONENT_MAX_VALUES];
    uint8_t hasEdit, localTargets, edit[LXR_COMPONENT_EDIT_SIZE];
} LxrComponentPreset;

const char *lxr_component_folder(const char *id);

/* Kits contain END_OF_SOUND_PARAMETERS bytes. Slots are zero-based. */
/* Select the algorithm on a scratch kit before reading its preset. Leave the send mixer untouched. */
int lxr_component_select_fx(uint8_t *kit, unsigned slot, unsigned type);
int lxr_component_capture(const uint8_t *kit, LxrComponentKind kind, unsigned slot, LxrComponentPreset *preset);
int lxr_component_apply(uint8_t *kit, LxrComponentKind kind, unsigned slot, const LxrComponentPreset *preset);
/* Internal lookup keys are not persisted. */
unsigned lxr_component_key(const uint8_t *kit, LxrComponentKind kind, unsigned slot);
/* ids must hold LXR_COMPONENT_MAX_CONTROLS entries. */
unsigned lxr_component_controls(const uint8_t *kit, LxrComponentKind kind, unsigned slot, uint16_t *ids);
int lxr_component_encode(uint8_t *bytes, const LxrComponentPreset *preset);
int lxr_component_decode(LxrComponentPreset *preset, const uint8_t *bytes, unsigned size);
int lxr_component_read_name(char name[17], const char *id, const uint8_t *header);

#endif
