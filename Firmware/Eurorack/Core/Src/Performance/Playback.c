#include "Performance/DuckKit.h"
#include "Performance/OutputFx.h"
/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/Playback.h"
#include "SceneMap.h"
#include "Parameters.h"
#include "frontPanelParser_ui.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/FxBus.h"
#include "Soundengine/MIDI/MidiParser.h"
#include <string.h>
#if EURORACK_MODULE && !defined(LXR_HOST_INSTANCES)
#include "Preset/ComponentBrowser.h"
#endif

enum { MIDI_COUNT = 256, MIDI_WORDS = MIDI_COUNT / 32, UPDATES_PER_BLOCK = 24 };

typedef enum { RAW, DUCK, FIXED, PERF_FX, FILTER_ENV, KICK_CLICK } SceneControl;
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
// A validated entry always uses audioMap.modules[id]. The cache and map
// are both owned by the audio thread, refreshed together on a base change.
typedef struct {
    uint16_t parameter : 10, control : 6;
    uint8_t target, from;
} ResolvedEntry;
_Static_assert(END_OF_SOUND_PARAMETERS <= 1024 && KICK_CLICK < 64 &&
               sizeof(ResolvedEntry) == 4, "Review Desktop scene cache");
#else
typedef struct {
    uint16_t parameter;
    uint8_t module, target, control, from;
} ResolvedEntry;
_Static_assert(sizeof(ResolvedEntry) == sizeof(LxrSceneEntry), "Scene storage budget");
#endif
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
#include "Preset/ComponentPreset.h"
typedef struct {
    uint8_t v_buffers[2][END_OF_SOUND_PARAMETERS];
    const uint8_t * v_overlay;
    uint8_t v_priorBase[END_OF_SOUND_PARAMETERS];
    ResolvedEntry v_resolved[LXR_SCENE_MAX_ENTRIES];
    const LxrPlayScene * v_priorScene;
    unsigned v_resolvedCount;
    unsigned v_priorAmount;
    unsigned v_deferred;
    SceneMap v_audioMap;
    uint8_t v_baseAtApply[MIDI_COUNT];
    uint32_t v_affected[MIDI_WORDS];
    unsigned v_writeBuffer;
    unsigned v_firstWord;
    uint64_t fxPreview, lastFxPreview;
    unsigned previewSequence, audioSequence, auditionRevision;
    uint8_t pendingSound[1 + sizeof(LxrComponentPreset)];
    LxrComponentPreset audioSound;
    unsigned soundSlot;
    uint32_t auditionMask[MIDI_WORDS];
} PlaybackHostState;
LXR_HOST_STATE(PlaybackHostState, Playback, {
    0
})
/* One atomic message per instance. Decode off the audio thread, then
   overlay only the type and its controls until menu tracking ends. */
_Static_assert(FX_MODULE_MAX_CONTROLS <= 6, "FX preview packet size");
int lxr_mac_preview_fx(const uint8_t *packet, unsigned size)
{
    uint64_t packed = 0;
    if (size) {
        uint8_t kit[END_OF_SOUND_PARAMETERS] = {0};
        LxrComponentPreset preset;
        if (!packet || size < 3 || !lxr_component_decode(&preset, packet + 2, size - 2)) return 0;
        const unsigned bus = packet[0], type = packet[1];
        if (!lxr_component_select_fx(kit, bus, type) ||
            !lxr_component_apply(kit, LXR_COMPONENT_FX, bus, &preset)) return 0;
        packed = (bus + 1) | (type << 8);
        const FxModule *fx = FxBus_module(type);
        for (unsigned i = 0; i < FX_MODULE_MAX_CONTROLS && fx->controls[i].id; ++i)
            packed |= (uint64_t)kit[FxKit_busId(bus, fx->controls[i].id)] << (16 + 8*i);
    }
    __atomic_store_n(&hostState()->fxPreview, packed, __ATOMIC_RELEASE);
    return 1;
}

/* Only the menu publishes. The audio thread keeps its last complete selection
   when a menu change overlaps a render block. Disk access stays in Swift. */
int lxr_mac_preview_sound(const uint8_t *packet, unsigned size)
{
    uint8_t selection[1 + sizeof(LxrComponentPreset)] = {0};
    if (size) {
        LxrComponentPreset preset;
        if (!packet || size < 2 || packet[0] >= 6 ||
            !lxr_component_decode(&preset, packet + 1, size - 1)) return 0;
        selection[0] = packet[0] + 1;
        memcpy(selection + 1, &preset, sizeof preset);
    }
    PlaybackHostState *state = hostState();
    __atomic_add_fetch(&state->previewSequence, 1, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < sizeof selection; ++i)
        __atomic_store_n(&state->pendingSound[i], selection[i], __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&state->previewSequence, 1, __ATOMIC_SEQ_CST);
    return 1;
}

static int receiveSoundPreview(PlaybackHostState *state)
{
    unsigned sequence = __atomic_load_n(&state->previewSequence, __ATOMIC_SEQ_CST);
    if ((sequence & 1u) || state->audioSequence == sequence) return 0;
    uint8_t selection[sizeof state->pendingSound];
    for (unsigned i = 0; i < sizeof selection; ++i)
        selection[i] = __atomic_load_n(&state->pendingSound[i], __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&state->previewSequence, __ATOMIC_SEQ_CST) != sequence) return 0;
    state->soundSlot = selection[0];
    memcpy(&state->audioSound, selection + 1, sizeof state->audioSound);
    state->audioSequence = sequence;
    return 1;
}

// Both lookups run on the audio thread, after the preview has been applied.
unsigned lxr_mac_audition_revision(void) { return hostState()->auditionRevision; }
int lxr_mac_audition_masks(unsigned id)
{
    return id < MIDI_COUNT && (hostState()->auditionMask[id / 32] & (1u << (id % 32)));
}

#define buffers (hostState()->v_buffers)
#define overlay (hostState()->v_overlay)
#define priorBase (hostState()->v_priorBase)
#define resolved (hostState()->v_resolved)
#define priorScene (hostState()->v_priorScene)
#define resolvedCount (hostState()->v_resolvedCount)
#define priorAmount (hostState()->v_priorAmount)
#define deferred (hostState()->v_deferred)
#define audioMap (hostState()->v_audioMap)
#define baseAtApply (hostState()->v_baseAtApply)
#define affected (hostState()->v_affected)
#define writeBuffer (hostState()->v_writeBuffer)
#define firstWord (hostState()->v_firstWord)
#else
static uint8_t buffers[2][END_OF_SOUND_PARAMETERS];
static const uint8_t *overlay;
static uint8_t priorBase[END_OF_SOUND_PARAMETERS];
static ResolvedEntry resolved[LXR_SCENE_MAX_ENTRIES];
static const LxrPlayScene *priorScene;
static unsigned resolvedCount, priorAmount, deferred;
static SceneMap audioMap __attribute__((section(".dtcmz")));
static uint8_t baseAtApply[MIDI_COUNT];
static uint32_t affected[MIDI_WORDS];
static unsigned writeBuffer, firstWord;
#endif


const uint8_t *lxr_scene_dsp_kit(const uint8_t *base)
{
    const uint8_t *live = __atomic_load_n(&overlay, __ATOMIC_ACQUIRE);
    return live ? live : base;
}

void lxr_scene_clear_playback(void)
{
    __atomic_store_n(&overlay, NULL, __ATOMIC_RELEASE);
    memset(affected, 0, sizeof(affected));
    audioMap.valid = 0;
    priorScene = NULL;
    resolvedCount = priorAmount = deferred = 0;
}

static uint8_t targetValue(unsigned id, unsigned target, const uint8_t *base)
{
    if (duck_depth_parameter(id) || MasterFxKit_is_fixed(id)) return target <= 100 ? target : 100;
    if (PerformanceFxKit_control(id)) {
        const unsigned max = PerformanceFxKit_max(id);
        return target <= max ? target : max;
    }
    unsigned max = FilterEnvKit_control(id) ? FilterEnvKit_max(id) : 127;
    if (id >= PAR_MASTER_FX_VALUE && id < PAR_DUCK_TAG) max = LXR_MASTER_AMOUNT_MAX;
    if ((id >= PAR_CV_MOD_AMT_1 && id <= PAR_CV_MOD_AMT_18) || id == PAR_FX_DRY_WET ||
        id == PAR_FX_B_MIX || id == PAR_FX_C_MIX ||
        id == PAR_FX_A_RETURN || id == PAR_FX_B_RETURN || id == PAR_FX_C_RETURN ||
        (id >= PAR_SEND_A && id < PAR_FX_A_RETURN) || (id >= PAR_SEND_C && id < PAR_FX_C_TYPE))
        max = 100;
#ifdef FREAKIT_EURO_STANDARD
    const int tech = rack_techno_display_index(base, id);
#else
    const int tech = rack_techno_parameter_index(base, id);
#endif
    if (tech >= 0) max = techno_kick_control(tech)->maximum;
    return target <= max ? target : max;
}

/* Store the normalized start and setter alongside each resolved target.
   The serialized entry stays unchanged, including mode and reserved bytes. */
static ResolvedEntry resolveEntry(const uint8_t *base, const LxrSceneEntry *entry)
{
    const unsigned id = entry->parameter;
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
    ResolvedEntry out = {.parameter = id, .target = targetValue(id, entry->target, base),
                         .control = RAW, .from = base[id]};
#else
    ResolvedEntry out = {id, entry->module, targetValue(id, entry->target, base), RAW, base[id]};
#endif
    if (duck_depth_parameter(id)) {
        out.control = DUCK;
        out.from = duck_kit_depth(base, id - PAR_DUCK_DEPTH);
    } else if (MasterFxKit_is_fixed(id)) {
        out.control = FIXED;
        out.from = MasterFxKit_fixed_get(base, id);
    } else if (PerformanceFxKit_control(id)) {
        out.control = PERF_FX;
        out.from = PerformanceFxKit_get(base, id);
    } else if (FilterEnvKit_control(id)) {
        out.control = FILTER_ENV;
        out.from = FilterEnvKit_get(base, id);
    } else {
        const int techno = rack_techno_parameter_index(base, id);
        if (techno >= 0 && techno_kick_core_has_click_settings(techno) &&
            rack_engine(base, (id - PAR_RACK_VALUES) / 32) == TKC_ENGINE) {
            out.control = KICK_CLICK;
            out.from = rack_techno_edit_value(base, id, techno);
        }
    }
    return out;
}

static void updateMidi(unsigned id, uint8_t value)
{
    MidiMsg msg = {0};
    msg.status = id < 128 ? MIDI_CC : CC_2;
    msg.data1 = id < 128 ? id + 1 : id - 128;
    msg.data2 = value;
    midiParser_ccHandler(msg, 1, 0, 0);
}

void lxr_scene_prepare(const uint8_t *base, const LxrPlayScene *scene, unsigned amount, int changed)
{
    lxr_scene_prepare_with_overrides(base, scene, amount, changed, 0, NULL, 0);
}

void lxr_scene_prepare_with_overrides(const uint8_t *base, const LxrPlayScene *scene, unsigned amount, int changed,
                                     int overridesChanged, LxrSceneOverrideLookup lookup, uint32_t generation)
{
#if EURORACK_MODULE && !defined(LXR_HOST_INSTANCES)
    static uint32_t previousPreview;
    const uint32_t preview = lxr_component_browser_revision();
    overridesChanged |= preview != previousPreview;
    previousPreview = preview;
#endif
    int audition = 0;
#ifdef LXR_HOST_INSTANCES
    const uint64_t packet = __atomic_load_n(&hostState()->fxPreview, __ATOMIC_ACQUIRE);
    int previewChanged = receiveSoundPreview(hostState());
    previewChanged |= packet != hostState()->lastFxPreview;
    audition = packet != 0 || hostState()->soundSlot != 0;
    if (previewChanged) {
        ++hostState()->auditionRevision;
        memset(hostState()->auditionMask, 0, sizeof hostState()->auditionMask);
    }
    overridesChanged |= previewChanged;
    hostState()->lastFxPreview = packet;
#endif
    const uint8_t *prior = lxr_scene_dsp_kit(base);
    if ((!amount || !scene || !scene->count) && !audition && prior == base) return;
    const int baseChanged = !priorScene || memcmp(priorBase, base, END_OF_SOUND_PARAMETERS);
    if (!changed && !deferred && amount == priorAmount && scene == priorScene &&
        !overridesChanged && !baseChanged) return;

    uint8_t *next = buffers[writeBuffer];
    memcpy(next, base, END_OF_SOUND_PARAMETERS);
    uint32_t needed[MIDI_WORDS] = {0};

    if (amount && scene && scene->count) {
        ResolvedEntry *entries = resolved;
        unsigned count = resolvedCount;
        if (baseChanged || changed || scene != priorScene || !priorAmount) {
            SceneMap *map = &audioMap;
            if (baseChanged || !map->valid) lxr_scene_refresh_map(map, base);
            unsigned used = 0;
#ifdef FREAKIT_DESKTOP_SCENES
            unsigned cursor = 0;
            LxrSceneEntry decoded;
#endif
            for (unsigned i = 0; i < scene->count; ++i) {
#ifdef FREAKIT_DESKTOP_SCENES
                if (!sceneRamNext(scene, &cursor, i, &decoded)) break;
                const LxrSceneEntry *item = &decoded;
#else
                const LxrSceneEntry *item = &scene->entries[i];
#endif
                if (!lxr_scene_entry_valid(item, map->modules)) continue;
                ResolvedEntry *out = &entries[used];
                if (baseChanged || !priorAmount || used >= count ||
                    out->parameter != item->parameter
#if !defined(FREAKIT_DESKTOP_SCENES) && !defined(FREAKIT_EURO_RAM)
                    || out->module != item->module
#endif
                    ) {
                    *out = resolveEntry(base, item);
                } else if (out->target != item->target) {
                    out->target = targetValue(item->parameter, item->target, base);
                }
                ++used;
            }
            resolvedCount = count = used;
        }

        for (unsigned i = 0; i < count; ++i) {
            const ResolvedEntry *entry = &entries[i];
            const unsigned id = entry->parameter;
#if EURORACK_MODULE && !defined(LXR_HOST_INSTANCES)
            if (lxr_component_browser_masks(id)) continue;
#endif
#if defined(FREAKIT_DESKTOP_SCENES) || defined(FREAKIT_EURO_RAM)
            const int manual = lookup ? lookup(id, audioMap.modules[id], generation) : -1;
#else
            const int manual = lookup ? lookup(id, entry->module, generation) : -1;
#endif
            const uint8_t value = manual >= 0 ? targetValue(id, (uint8_t)manual, base) :
                amount == LXR_SCENE_FULL ? entry->target :
                lxr_scene_interpolate(entry->from, entry->target, amount);
            switch (entry->control) {
                case DUCK: duck_kit_set_depth(next, id - PAR_DUCK_DEPTH, value); break;
                case FIXED: MasterFxKit_fixed_set(next, id, value); break;
                case PERF_FX: PerformanceFxKit_set(next, id, value); break;
                case FILTER_ENV: FilterEnvKit_set(next, id, value); break;
                case KICK_CLICK:
                    rack_upgrade_techno_core(next, (id - PAR_RACK_VALUES) / 32);
                    next[id] = value;
                    break;
                default: next[id] = value; break;
            }
            if (id < MIDI_COUNT && next[id] != base[id]) needed[id / 32] |= 1u << (id % 32);
            if (id >= PAR_SEND_A && id < PAR_SEND_A + 6 && (next[id] || prior[PAR_FX_A_PARALLEL]))
                next[PAR_FX_A_PARALLEL] = 1;
        }
    } else {
        /* No resolved entries are valid if the base changes during an
           empty scene, a return to zero or an FX audition. */
        resolvedCount = 0;
        if (baseChanged) audioMap.valid = 0;
    }

#ifdef LXR_HOST_INSTANCES
    const unsigned bus = (packet & 255) - 1, type = (packet >> 8) & 255;
    uint32_t *mask = hostState()->auditionMask;
    memset(mask, 0, sizeof hostState()->auditionMask);
    if (hostState()->soundSlot) {
        const unsigned slot = hostState()->soundSlot - 1;
        if (lxr_component_apply(next, LXR_COMPONENT_SOUND, slot, &hostState()->audioSound)) {
            uint16_t ids[LXR_COMPONENT_MAX_CONTROLS];
            unsigned count = lxr_component_controls(next, LXR_COMPONENT_SOUND, slot, ids);
            if (!hostState()->audioSound.hasEdit) count -= LXR_COMPONENT_EDIT_SIZE;
            for (unsigned i = 0; i < count; ++i)
                if (ids[i] < MIDI_COUNT) mask[ids[i]/32] |= 1u << (ids[i]%32);
        }
    }
    if (packet && lxr_component_select_fx(next, bus, type)) {
        const FxModule *fx = FxBus_module(type);
        unsigned id = FxKit_busId(bus, PAR_FX_TYPE);
        if (id < MIDI_COUNT) mask[id / 32] |= 1u << (id % 32);
        for (unsigned i = 0; i < FX_MODULE_MAX_CONTROLS && fx->controls[i].id; ++i) {
            id = FxKit_busId(bus, fx->controls[i].id);
            next[id] = (uint8_t)(packet >> (16 + 8*i));
            if (id < MIDI_COUNT) mask[id / 32] |= 1u << (id % 32);
        }
    }
    for (unsigned i = 0; i < MIDI_WORDS; ++i) needed[i] |= mask[i];
#endif
    /* Bound setter traffic per audio block. Keep deferred parameters at their
       previous effective value until the existing DSP setter has run. */
    unsigned remaining = UPDATES_PER_BLOCK;
    unsigned pending = 0;
    for (unsigned step = 0; step < MIDI_WORDS; ++step) {
        const unsigned word = (firstWord + step) % MIDI_WORDS;
        for (uint32_t bits = affected[word] | needed[word]; bits; bits &= bits - 1) {
            const unsigned bit = __builtin_ctz(bits);
            const unsigned id = word * 32 + bit;
            if (next[id] != prior[id] || (baseAtApply[id] != base[id] && next[id] != base[id])) {
                if (!remaining) {
                    next[id] = prior[id];
                    needed[word] |= 1u << bit;
                    ++pending;
                    continue;
                }
                updateMidi(id, next[id]);
                --remaining;
            }
            baseAtApply[id] = base[id];
        }
        affected[word] = needed[word];
    }

    firstWord = (firstWord + 1) % MIDI_WORDS;
    deferred = pending;
    if (amount || audition) {
        if (baseChanged) memcpy(priorBase, base, END_OF_SOUND_PARAMETERS);
        priorScene = scene;
    } else {
        priorScene = NULL;
    }
    priorAmount = amount;

    if (amount || pending || audition) {
        __atomic_store_n(&overlay, next, __ATOMIC_RELEASE);
        writeBuffer ^= 1;
    } else {
        __atomic_store_n(&overlay, NULL, __ATOMIC_RELEASE);
    }
}
