#include "Performance/DuckKit.h"
/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/Runtime.h"
#include "SceneMap.h"
#include "Performance/Playback.h"
#ifdef FREAKIT_DESKTOP_SCENES
#include "KitWorkspace.h"
// The compact bank adapter is separate from the Eurorack file manager.
typedef SceneRamBank PlayBank;
#define currentBank sceneRamCurrentBank
#define commitScene sceneRamCommit
#define setEntry sceneRamSet
#else
#include "Performance/SceneStorage.h"
typedef LxrSceneBank PlayBank;
#define currentBank lxr_scene_current_bank
#define commitScene lxr_scene_commit
#define setEntry lxr_scene_set
#endif
#include "Performance/OutputFx.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/FxBus.h"
#include <string.h>
#include "Preset/PresetManager.h"
#include "IO/adcPots.h"
#include "menu/menu.h"

enum {
    CV_ZERO = LXR_SCENE_FULL * 2 / 100,
    CV_FULL = LXR_SCENE_FULL - CV_ZERO,
    CV_SPAN = CV_FULL - CV_ZERO,
    CV_HYSTERESIS = 3
};
static volatile unsigned selected, pending = LXR_SCENE_COUNT;
static volatile unsigned targetAmount, filteredAmount, returnToZero;
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
// Entering Edit discards all overrides. Audio only reads the active member
// and keeps its last complete overlay while the panel changes ownership.
static union {
    LxrPlayScene scene;
    uint16_t overrides[END_OF_SOUND_PARAMETERS];
} editMemory;
#define draft editMemory.scene
#define manualValues editMemory.overrides
#else
static LxrScene draft;
#endif
static volatile unsigned editing, mutating, bankRevision;
static unsigned savedAmount;
static unsigned internalAmount, cvArmed;
static int32_t cvFiltered;
static int cvValid, cvPickupSide;

/* The panel owns this table. The audio interrupt only reads it. The high byte
   tags the module (+1 so a zero word always means no manual value). */
#if !defined(FREAKIT_DESKTOP_SCENES) && !defined(FREAKIT_EURO_RAM)
static uint16_t manualValues[END_OF_SOUND_PARAMETERS];
#endif
static unsigned manualRevision, manualCvAnchor;
static uint8_t manualActive;

static void clearOverrides(void)
{
    if (!__atomic_exchange_n(&manualActive, 0, __ATOMIC_ACQ_REL)) return;
    __atomic_add_fetch(&manualRevision, 1, __ATOMIC_RELEASE);
    memset(manualValues, 0, sizeof(manualValues));
}

static int overrideValue(unsigned id, unsigned module, uint32_t generation)
{
    (void)generation;
    if (!__atomic_load_n(&manualActive, __ATOMIC_ACQUIRE)) return -1;
    const uint16_t value = __atomic_load_n(&manualValues[id], __ATOMIC_RELAXED);
    return (value >> 8) == module + 1 ? value & 255 : -1;
}

static int panelModule(unsigned id)
{
#ifdef FREAKIT_DESKTOP_SCENES
    return kitWorkspaceModule(activeParameters, id);
#else
    static SceneMap panelMap;
    if (id >= END_OF_SOUND_PARAMETERS) return -1;
    lxr_scene_refresh_map(&panelMap, activeParameters);
    return panelMap.modules[id];
#endif
}

static const LxrSceneEntry *findEntry(const LxrPlayScene *s, unsigned id, LxrSceneEntry *result)
{
#ifdef FREAKIT_DESKTOP_SCENES
    return sceneRamFind(s, id, result) ? result : NULL;
#else
    (void)result;
    return lxr_scene_find(s, id);
#endif
}

static const LxrSceneEntry *editableTarget(unsigned id, LxrSceneEntry *result)
{
    if (!targetAmount || returnToZero || lxr_perf_legacy_active()) return NULL;
    const PlayBank *bank = currentBank();
    const LxrSceneEntry *entry = bank ? findEntry(&bank->scenes[selected], id, result) : NULL;
    return entry && !LXR_ENTRY_MODE(entry) && !LXR_ENTRY_RESERVED(entry) && panelModule(id) == entry->module
        ? entry : NULL;
}

static uint8_t effectiveEditValue(const LxrSceneEntry *entry)
{
    const unsigned id = entry->parameter;
    const int manual = overrideValue(id, entry->module, 0);
    if (manual >= 0) return (uint8_t)manual;

    const uint8_t *live = editing ? activeParameters : lxr_scene_dsp_kit(activeParameters);
    if (MasterFxKit_is_fixed(id)) return MasterFxKit_fixed_get(live, id);
    if (duck_depth_parameter(id)) return duck_kit_depth(live, id - PAR_DUCK_DEPTH);
    if (FilterEnvKit_control(id)) return FilterEnvKit_get(live, id);
    if (PerformanceFxKit_control(id)) return PerformanceFxKit_get(live, id);
    const int techno = rack_techno_parameter_index(live, id);
    return techno >= 0 ? rack_techno_edit_value(live, id, techno) : live[id];
}

static int draftValue(unsigned id, int module)
{
    if (module < 0) return -1;
    LxrSceneEntry decoded;
    const LxrSceneEntry *item = findEntry(&draft, id, &decoded);
    if (item && item->module == module) return item->target;
    const LxrSceneEntry base = {.parameter=id, .module=module};
    return effectiveEditValue(&base);
}

int lxr_perf_edit_value(unsigned id)
{
    if (editing) return draftValue(id, panelModule(id));
    LxrSceneEntry decoded;
    const LxrSceneEntry *entry = editableTarget(id, &decoded);
    return entry ? effectiveEditValue(entry) : -1;
}

int lxr_perf_override_parameter(unsigned id, uint8_t value)
{
    if (editing) {
        const int module = panelModule(id);
        const int before = draftValue(id, module);
        if (before < 0 || before == value) return 0;
        lxr_perf_mutating(1);
        int changed = setEntry(&draft, id, module, value);
        lxr_perf_mutating(0);
        return changed;
    }
    LxrSceneEntry decoded;
    const LxrSceneEntry *entry = editableTarget(id, &decoded);
    if (!entry) return -1;
    if (effectiveEditValue(entry) == value) return 0;
    if (cvValid && !__atomic_load_n(&manualActive, __ATOMIC_RELAXED))
        manualCvAnchor = (unsigned)(cvFiltered + 128) / 256;
    __atomic_store_n(&manualValues[id], ((entry->module + 1u) << 8) | value, __ATOMIC_RELAXED);
    __atomic_store_n(&manualActive, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&manualRevision, 1, __ATOMIC_RELEASE);
    return 1;
}

/* While the panel moves sorted entries, audio keeps its last prepared kit. */
void lxr_perf_mutating(int busy)
{
    if (!busy) ++bankRevision;
    __atomic_store_n(&mutating, busy, __ATOMIC_SEQ_CST);
}

int lxr_perf_editing(void) { return editing; }
const LxrPlayScene *lxr_perf_draft(void) {
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
    if (!editing) return NULL;
#endif
    return &draft;
}

int lxr_perf_begin_edit(unsigned index)
{
    if (editing || index >= LXR_SCENE_COUNT || lxr_perf_legacy_active()) return 0;
#if !defined(FREAKIT_DESKTOP_SCENES) && !defined(FREAKIT_EURO_RAM)
    draft = currentBank()->scenes[index];
#endif
    lxr_perf_mutating(1);
    savedAmount = targetAmount;
    clearOverrides();
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
    draft = currentBank()->scenes[index];
#endif
    selected = index;
    pending = LXR_SCENE_COUNT;
    returnToZero = 0;
    editing = 1;
    targetAmount = filteredAmount = LXR_SCENE_FULL;
    lxr_perf_mutating(0);
    return 1;
}

void lxr_perf_remove(unsigned i)
{
    if (!editing) return;
    lxr_perf_mutating(1);
#ifdef FREAKIT_DESKTOP_SCENES
    sceneRamRemove(&draft, i);
#else
    if (i == LXR_SCENE_MAX_ENTRIES) memset(&draft, 0, sizeof draft);
    else if (i < draft.count) {
        --draft.count;
        memmove(&draft.entries[i], &draft.entries[i+1], (draft.count-i)*sizeof draft.entries[0]);
    }
#endif
    lxr_perf_mutating(0);
}

void lxr_perf_end_edit(int commit)
{
    if (!editing) return;
    if (commit) commitScene(selected, &draft);
    lxr_perf_mutating(1);
    targetAmount = filteredAmount = savedAmount;
    cvValid = cvArmed = cvPickupSide = 0;
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
    memset(manualValues, 0, sizeof manualValues);
#endif
    editing = 0;
    lxr_perf_mutating(0);
}

static void setTargetAmount(unsigned amount)
{
    if (targetAmount == amount) return;
    clearOverrides();
    targetAmount = amount;
}

unsigned lxr_perf_active(void) { return selected; }
unsigned lxr_perf_pending(void) { return pending; }
unsigned lxr_perf_amount(void) { return filteredAmount; }
unsigned lxr_perf_internal_amount(void) { return internalAmount; }
unsigned lxr_perf_source(void)
{
    unsigned source = activeParameters[PAR_PERF_SOURCE];
    return source <= 5 ? source : 0;
}
unsigned lxr_perf_range(void) { return activeParameters[PAR_PERF_RANGE] == 1; }
unsigned lxr_perf_invert(void) { return activeParameters[PAR_PERF_INVERT] == 1; }
unsigned lxr_perf_button_mode(void) { return activeParameters[PAR_PERF_BUTTON_MODE] == 1; }

void lxr_perf_reset(void)
{
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
    // Keep an outer storage transaction locked if reset occurs mid-edit.
    const unsigned busy = __atomic_exchange_n(&mutating, 1, __ATOMIC_SEQ_CST);
    if (editing) memset(manualValues, 0, sizeof manualValues);
#endif
    editing = 0;
    ++bankRevision;
    clearOverrides();
    targetAmount = filteredAmount = internalAmount = returnToZero = 0;
    selected = 0;
    pending = LXR_SCENE_COUNT;
    cvValid = cvArmed = cvPickupSide = 0;
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
    __atomic_store_n(&mutating, busy, __ATOMIC_RELEASE);
#endif
}

void lxr_perf_select(unsigned scene)
{
    if (editing) return;
    if (scene >= LXR_SCENE_COUNT) return;
    if (scene == selected) {
        pending = LXR_SCENE_COUNT;
        returnToZero = 0;
        return;
    }
    if (pending != scene) clearOverrides();
    if (!filteredAmount && !targetAmount && lxr_scene_dsp_kit(activeParameters) == activeParameters) {
        selected = scene;
        pending = LXR_SCENE_COUNT;
        returnToZero = 0;
    } else {
        pending = scene;
        if (!lxr_perf_source()) {
            returnToZero = 1;
            internalAmount = 0;
            setTargetAmount(0);
        }
    }
}

void lxr_perf_set_amount(unsigned amount)
{
    if (editing) return;
    if (lxr_perf_source()) return;
    internalAmount = amount > LXR_SCENE_FULL ? LXR_SCENE_FULL : amount;
    setTargetAmount(internalAmount);
}

void lxr_perf_configure(unsigned source, unsigned range, unsigned invert, unsigned mode)
{
    if (editing) return;
    const unsigned oldScene = selected;
    if (source != lxr_perf_source() || range != lxr_perf_range() || invert != lxr_perf_invert()) {
        lxr_perf_reset();
        selected = oldScene;
    }
    activeParameters[PAR_PERF_SOURCE] = source <= 5 ? source : 0;
    activeParameters[PAR_PERF_RANGE] = range == 1;
    activeParameters[PAR_PERF_INVERT] = invert == 1;
    activeParameters[PAR_PERF_BUTTON_MODE] = mode == 1;
}

void lxr_perf_update_cv(float normalized)
{
    if (editing) return;
    if (!lxr_perf_source()) return;
    const unsigned input = lxr_scene_cv(normalized, lxr_perf_range(), lxr_perf_invert());
    if (!cvValid) {
        cvFiltered = (int32_t)input * 256;
        cvValid = 1;
    }
    cvFiltered += ((int32_t)input * 256 - cvFiltered) / 16;
    const unsigned rounded = (cvFiltered + 128) / 256;
    /* The accepted Morph can lag the filtered reading by up to one noise band.
       Protect a manual edit against jitter around the CV present when it began. */
    if (__atomic_load_n(&manualActive, __ATOMIC_ACQUIRE) &&
        rounded <= manualCvAnchor + CV_HYSTERESIS && manualCvAnchor <= rounded + CV_HYSTERESIS) return;
    /* Boot waits for zero. On return from editing, catch the restored value
       from either side without jumping to the current external voltage. */
    if (!cvArmed && targetAmount) {
        const unsigned pickup = CV_ZERO + (targetAmount * CV_SPAN + LXR_SCENE_FULL/2) / LXR_SCENE_FULL;
        const int side = rounded + CV_HYSTERESIS < pickup ? -1 :
                         rounded > pickup + CV_HYSTERESIS ? 1 : 0;
        if (side && !(targetAmount == LXR_SCENE_FULL && rounded >= CV_FULL) &&
            (!cvPickupSide || side == cvPickupSide)) {
            cvPickupSide = side;
            return;
        }
        cvArmed = 1;
    }
    if (rounded <= CV_ZERO) {
        cvArmed = 1;
        setTargetAmount(0);
        if (pending < LXR_SCENE_COUNT) returnToZero = 1;
    } else if (cvArmed) {
        if (rounded >= CV_FULL) {
            setTargetAmount(LXR_SCENE_FULL);
        } else {
            const unsigned amount = ((rounded - CV_ZERO) * LXR_SCENE_FULL + CV_SPAN / 2) / CV_SPAN;
            const unsigned prior = targetAmount;
            if (amount > prior + CV_HYSTERESIS || prior > amount + CV_HYSTERESIS)
                setTargetAmount(amount);
        }
    }
}

void lxr_perf_tick(void)
{
    const unsigned source = lxr_perf_source();
    if (source) lxr_perf_update_cv(adc_getCvValue(source - 1));
}

unsigned lxr_perf_legacy_active(void)
{
    return activeParameters[PAR_MORPH] || preset_morphValue;
}

void lxr_perf_prepare_audio(void)
{
    if (__atomic_load_n(&mutating, __ATOMIC_ACQUIRE)) return;
    static unsigned previousBank;
    static unsigned previouslySelected = LXR_SCENE_COUNT, previousManualRevision;
    if (lxr_perf_legacy_active()) {
        if (lxr_scene_dsp_kit(activeParameters) != activeParameters) {
            lxr_scene_clear_playback();
            preset_morph(preset_morphValue, 1);
        }
        filteredAmount = 0;
        return;
    }
    if ((!targetAmount || returnToZero) && !filteredAmount && pending < LXR_SCENE_COUNT &&
        lxr_scene_dsp_kit(activeParameters) == activeParameters) {
        selected = pending;
        pending = LXR_SCENE_COUNT;
        returnToZero = 0;
    }

    const unsigned requested = returnToZero ? 0 : targetAmount;
    filteredAmount = lxr_scene_smooth(filteredAmount, requested);

    const PlayBank *bank = currentBank();
    const unsigned revision = __atomic_load_n(&manualRevision, __ATOMIC_ACQUIRE);
    lxr_scene_prepare_with_overrides(activeParameters, editing ? &draft : bank ? &bank->scenes[selected] : NULL,
                                     filteredAmount, previouslySelected != selected || previousBank != bankRevision,
                                     revision != previousManualRevision,
                                     __atomic_load_n(&manualActive, __ATOMIC_ACQUIRE) ? overrideValue : NULL, 0);
    previousBank = bankRevision;
    previouslySelected = selected;
    previousManualRevision = revision;
}
