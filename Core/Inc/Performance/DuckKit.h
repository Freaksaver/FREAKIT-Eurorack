/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { DUCK_TARGET_COUNT = 9, DUCK_BPM_DEFAULT = 160, DUCK_OFFSET_MAX = 100 };
unsigned duck_kit_source(const uint8_t *kit);
unsigned duck_kit_mode(const uint8_t *kit);
unsigned duck_kit_bpm(const uint8_t *kit);
unsigned duck_kit_depth(const uint8_t *kit, unsigned target);
unsigned duck_kit_shape(const uint8_t *kit);
int duck_kit_offset(const uint8_t *kit);
unsigned duck_kit_master_depth(const uint8_t *kit);
unsigned duck_kit_exclude(const uint8_t *kit); /* 0 = none, 1..6 = voice. */
void duck_kit_set_source(uint8_t *kit, unsigned source);
void duck_kit_set_mode(uint8_t *kit, unsigned mode);
void duck_kit_set_bpm(uint8_t *kit, unsigned bpm);
void duck_kit_set_depth(uint8_t *kit, unsigned target, unsigned depth);
void duck_kit_set_shape(uint8_t *kit, unsigned shape);
void duck_kit_set_offset(uint8_t *kit, int offset);
void duck_kit_set_master_depth(uint8_t *kit, unsigned depth);
void duck_kit_set_exclude(uint8_t *kit, unsigned voice);
#ifdef __cplusplus
}
#endif
