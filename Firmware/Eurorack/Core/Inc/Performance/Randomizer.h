/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    LXR_RANDOM_VARIATION, LXR_RANDOM_FULL, LXR_RANDOM_RHYTHMIC,
    LXR_RANDOM_TONAL, LXR_RANDOM_TEXTURE, LXR_RANDOM_TYPE_COUNT
};
enum {
    LXR_RANDOM_TIMING = 1, LXR_RANDOM_PITCH = 2, LXR_RANDOM_COLOR = 4,
    LXR_RANDOM_LOCKED = 8, LXR_RANDOM_DISCRETE = 16
};
enum { LXR_RANDOM_VOICES = 6, LXR_RANDOM_KIT = 6, LXR_RANDOM_MAX = 6 * 32 };

typedef struct {
    uint16_t parameter;
    uint8_t value;
} LxrRandomizerChange;

typedef struct {
    unsigned count;
    LxrRandomizerChange changes[LXR_RANDOM_MAX];
} LxrRandomizerBatch;

typedef struct LxrRandomizer LxrRandomizer;

/* Module rules are keyed by RackInstrument ID and a stable module-local control ID.
   A module supplies the matching rack index through lxr_randomizer_module_index. */
typedef struct {
    uint16_t stableId;
    uint8_t minimum, maximum, sensitivity, flags;
} LxrRandomizerRule;

const LxrRandomizerRule *lxr_randomizer_module_rules(const char *engineId, unsigned *count);
int lxr_randomizer_module_index(const char *engineId, uint16_t stableId);
LxrRandomizer *lxr_randomizer_create(uint32_t seed);
void lxr_randomizer_destroy(LxrRandomizer *state);
void lxr_randomizer_reset(LxrRandomizer *state);
void lxr_randomizer_sync_context(LxrRandomizer *state, uint32_t context);
void lxr_randomizer_forget_parameter(LxrRandomizer *state, unsigned parameter);
void lxr_randomizer_commit(LxrRandomizer *state);
void lxr_randomizer_forget_voice(LxrRandomizer *state, const uint8_t *kit, unsigned voice);
unsigned lxr_randomizer_categories(unsigned type, unsigned locks);
int lxr_randomizer_roll(LxrRandomizer *state, const uint8_t *kit, unsigned target, unsigned amount,
                       unsigned type, unsigned locks, LxrRandomizerBatch *batch);
int lxr_randomizer_undo(LxrRandomizer *state, const uint8_t *kit, unsigned target, LxrRandomizerBatch *batch);
int lxr_randomizer_undo_voices(LxrRandomizer *state, const uint8_t *kit, LxrRandomizerBatch *batch);
int lxr_randomizer_revert(LxrRandomizer *state, const uint8_t *kit, const uint8_t *reference,
                         unsigned target, LxrRandomizerBatch *batch);
unsigned lxr_randomizer_revert_mask(const uint8_t *kit, const uint8_t *reference);
unsigned lxr_randomizer_undo_mask(const LxrRandomizer *state, const uint8_t *kit);
void lxr_randomizer_save_view(const LxrRandomizer *state, const uint8_t *kit, uint8_t *out);

#ifdef __cplusplus
}
#endif
