/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/RandomizerDevice.h"
#include "Performance/Randomizer.h"
#include "Performance/SceneStorage.h"
#include "Parameters.h"
#include "frontPanelParser_ui.h"
#include "Preset/presetManager.h"
#include "Soundengine/MIDI/MidiParser.h"
#include "menu/menu.h"

static LxrRandomizer *randomizer;
static LxrRandomizerBatch batch;
static unsigned pending, cursor;

int lxr_random_device_busy(void)
{
    return __atomic_load_n(&pending, __ATOMIC_ACQUIRE);
}

/* A pending pad-7 roll has priority. Otherwise KIT groups voice rolls. */
unsigned lxr_random_device_kit_voices(void)
{
    if (!randomizer || lxr_random_device_busy()) return 0;
    const unsigned mask = lxr_randomizer_undo_mask(randomizer, activeParameters);
    return mask & (1u << LXR_RANDOM_KIT) ? 0 : mask;
}

int lxr_random_device_action(unsigned target, unsigned amount, unsigned type, unsigned locks,
                             LxrRandomDeviceAction action)
{
    if (lxr_random_device_busy()) return 0;
    if (!randomizer) randomizer = lxr_randomizer_create(HAL_GetTick() ^ 0x4c585232u);
    int changed;
    switch (action) {
        case LXR_DEVICE_RANDOM_UNDO:
            changed = target == LXR_RANDOM_KIT && lxr_random_device_kit_voices()
                ? lxr_randomizer_undo_voices(randomizer, activeParameters, &batch)
                : lxr_randomizer_undo(randomizer, activeParameters, target, &batch);
            break;
        case LXR_DEVICE_RANDOM_REVERT:
            changed = lxr_randomizer_revert(randomizer, activeParameters, lxr_scene_reference_kit(), target, &batch);
            break;
        default:
            changed = lxr_randomizer_roll(randomizer, activeParameters, target, amount, type, locks, &batch);
            break;
    }
    if (batch.count) {
        cursor = 0;
        __atomic_store_n(&pending, 1, __ATOMIC_RELEASE);
    }
    return changed;
}

unsigned lxr_random_device_revert_mask(void)
{
    return lxr_randomizer_revert_mask(activeParameters, lxr_scene_reference_kit());
}

void lxr_random_device_prepare_audio(void)
{
    if (!lxr_random_device_busy()) return;
    /* Limit the extra DSP setter work in one DMA period. Higher rack IDs
       are read directly by the mixer, along with the Performance Scene. */
    unsigned remaining = 6;
    while (cursor < batch.count && remaining--) {
        const LxrRandomizerChange change = batch.changes[cursor++];
        const unsigned id = change.parameter;
        activeParameters[id] = change.value;
        if (id >= PAR_RACK_TAG) continue;
        const uint8_t morph = preset_morphValue;
        MidiMsg msg = {0};
        msg.status = id < 128 ? MIDI_CC : CC_2;
        msg.data1 = id < 128 ? id + 1 : id - 128;
        msg.data2 = morph ? preset_getMorphValue(id, morph) : change.value;
        midiParser_ccHandler(msg, 1, 0, 0);
    }
    if (cursor == batch.count) __atomic_store_n(&pending, 0, __ATOMIC_RELEASE);
}

void lxr_random_device_reset(void)
{
    __atomic_store_n(&pending, 0, __ATOMIC_RELEASE);
    if (randomizer) lxr_randomizer_reset(randomizer);
}

void lxr_random_device_commit(void)
{
    if (randomizer) lxr_randomizer_commit(randomizer);
}

void lxr_random_device_forget_voice(unsigned voice)
{
    if (randomizer) lxr_randomizer_forget_voice(randomizer, activeParameters, voice);
}

