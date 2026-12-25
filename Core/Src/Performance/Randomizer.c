/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/Randomizer.h"
#include "Parameters.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include <string.h>
#ifdef LXR_HOST_INSTANCES
#include <stdlib.h>
#endif

#ifdef FREAKIT_DESKTOP_COMPACT
// Internal Undo records only. File, batch, parameter and MIDI IDs stay intact.
typedef uint8_t Owner;
enum { SAVED_ONLY = 63 };
typedef struct {
    uint16_t previous : 6;
    uint16_t id : 10;
    uint8_t before, after;
} Edit;
_Static_assert(END_OF_SOUND_PARAMETERS <= 1024 && sizeof(Edit) == 4, "Review Desktop Undo layout");
_Static_assert(2 * LXR_RANDOM_VOICES + 1 < SAVED_ONLY, "Need space for a new roll");
#else
typedef uint32_t Owner;
#define SAVED_ONLY UINT32_MAX
typedef struct {
    uint32_t previous;
    uint16_t id;
    uint8_t before, after;
} Edit;
#endif

typedef struct {
    Owner version;
    uint8_t count, engine;
} History;

/* rack_parameter returns either a native voice ID or one of the six
   32-byte instrument slots. Sends and the following kit metadata can never
   acquire an Undo owner. Save still copies the entire kit. */
#if defined(FREAKIT_DESKTOP_COMPACT) || defined(FREAKIT_EURO_RAM) || (defined(FREAKIT_EURO_STANDARD) && defined(LXR_HOST_INSTANCES))
enum { RANDOM_PARAMETER_COUNT = PAR_FX_KIT_TAG };
#else
enum { RANDOM_PARAMETER_COUNT = END_OF_SOUND_PARAMETERS };
#endif

struct LxrRandomizer {
    uint32_t seed, version, context;
    History voice[LXR_RANDOM_VOICES], kit[LXR_RANDOM_VOICES];
    Edit voiceEdits[LXR_RANDOM_VOICES][32], kitEdits[LXR_RANDOM_VOICES][32];
    Owner owner[RANDOM_PARAMETER_COUNT];
    uint8_t saved[RANDOM_PARAMETER_COUNT], expected[RANDOM_PARAMETER_COUNT];
};

#ifdef FREAKIT_DESKTOP_COMPACT
_Static_assert(sizeof(LxrRandomizer) == 3096, "Review Desktop Undo budget");
// Only the live kit and voice histories can be undone. When the short
// sequence fills, rank their tags in the same chronological order. Retired
// owners must still protect autosave, but never match a later Undo.
static void renumber(LxrRandomizer *state)
{
    Owner rank[SAVED_ONLY + 1];
    memset(rank, SAVED_ONLY, sizeof rank);
    rank[0] = 0;
    for (unsigned v = 0; v < LXR_RANDOM_VOICES; ++v) {
        if (state->voice[v].count) rank[state->voice[v].version] = 1;
        if (state->kit[v].count) rank[state->kit[v].version] = 1;
    }
    state->version = 0;
    for (unsigned i = 1; i < SAVED_ONLY; ++i)
        if (rank[i] == 1) rank[i] = ++state->version;
    for (unsigned id = 0; id < RANDOM_PARAMETER_COUNT; ++id)
        state->owner[id] = rank[state->owner[id]];
    for (unsigned group = 0; group < 2; ++group) {
        History *history = group ? state->kit : state->voice;
        Edit (*edits)[32] = group ? state->kitEdits : state->voiceEdits;
        for (unsigned v = 0; v < LXR_RANDOM_VOICES; ++v) {
            history[v].version = history[v].count ? rank[history[v].version] : 0;
            for (unsigned i = 0; i < history[v].count; ++i)
                edits[v][i].previous = rank[edits[v][i].previous];
        }
    }
}
#endif

#ifdef LXR_HOST_INSTANCES
LxrRandomizer *lxr_randomizer_create(uint32_t seed)
{
    LxrRandomizer *state = calloc(1, sizeof(*state));
    if (state) state->seed = seed ? seed : 1;
    return state;
}

void lxr_randomizer_destroy(LxrRandomizer *state) { free(state); }
#else
static LxrRandomizer deviceRandomizer;
LxrRandomizer *lxr_randomizer_create(uint32_t seed)
{
    deviceRandomizer.seed = seed ? seed : 1;
    return &deviceRandomizer;
}

void lxr_randomizer_destroy(LxrRandomizer *state) { (void)state; }
#endif

void lxr_randomizer_reset(LxrRandomizer *state)
{
    memset(state->voice, 0, sizeof(state->voice));
    memset(state->kit, 0, sizeof(state->kit));
    memset(state->owner, 0, sizeof(state->owner));
    state->version = 0;
}

void lxr_randomizer_sync_context(LxrRandomizer *state, uint32_t context)
{
    if (!state || state->context == context) return;
    lxr_randomizer_reset(state);
    state->context = context;
}

void lxr_randomizer_forget_parameter(LxrRandomizer *state, unsigned id)
{
    if (id < RANDOM_PARAMETER_COUNT) state->owner[id] = 0;
}

/* Once explicitly saved, future autosaves may use the current values.
   Keep the musical Undo history and start a fresh persistence baseline. */
void lxr_randomizer_commit(LxrRandomizer *state)
{
    for (unsigned id = 0; id < RANDOM_PARAMETER_COUNT; ++id)
        if (state->owner[id]) state->saved[id] = state->expected[id];
}

static unsigned draw(LxrRandomizer *state, unsigned range)
{
    uint32_t word = state->seed;
    word ^= word << 13;
    word ^= word >> 17;
    word ^= word << 5;
    state->seed = word;
    return word % range;
}

#define RULE(key, lo, hi, sensitivity, flags) {key, lo, hi, sensitivity, flags}
#define T LXR_RANDOM_TIMING
#define P LXR_RANDOM_PITCH
#define C LXR_RANDOM_COLOR
#define D LXR_RANDOM_DISCRETE

/* Native rack keys are independent of their physical channel and storage ID. */
static const LxrRandomizerRule nativeRules[] = {
    RULE(0, 28, 86, 66, P), RULE(1, 49, 79, 45, P),
    RULE(2, 0, 4, 55, P | D), RULE(3, 37, 91, 60, P),
    RULE(4, 0, 32, 63, T), RULE(5, 15, 98, 91, T), RULE(6, 12, 114, 68, T),
    RULE(7, 7, 84, 80, T), RULE(8, 18, 106, 57, T), RULE(9, 3, 69, 74, C),
    RULE(11, 0, 76, 80, C), RULE(12, 11, 86, 75, C), RULE(13, 0, 4, 48, C | D),
    RULE(14, 0, 1, 45, C | D), RULE(16, 0, 52, 73, C), RULE(17, 24, 104, 57, C),
    RULE(18, 28, 114, 81, C), RULE(19, 0, 50, 65, C), RULE(20, 0, 2, 36, C | D),
    RULE(21, 0, 34, 55, C), RULE(25, 0, 46, 52, C), RULE(27, 21, 91, 72, C),
    RULE(28, 9, 94, 65, C), RULE(29, 11, 89, 84, C),
    RULE(30, 30, 109, 76, P), RULE(31, 30, 109, 76, P),
    RULE(32, 12, 97, 63, C), RULE(33, 12, 97, 63, C),
    RULE(34, 0, 4, 48, P | D), RULE(35, 0, 4, 48, P | D),
    RULE(36, 7, 67, 87, T), RULE(37, 21, 103, 87, T)
};
static const LxrRandomizerRule technoRules[] = {
    RULE(TK_TUNE, 28, 92, 63, P), RULE(TK_WAVE, 0, 2, 44, P | D),
    RULE(TK_DEPTH, 25, 101, 82, P), RULE(TK_SWEEP, 15, 96, 93, T),
    RULE(TK_PITCH_CURVE, 14, 106, 62, T), RULE(TK_DECAY, 20, 101, 87, T),
    RULE(TK_AMP_CURVE, 18, 106, 65, T), RULE(TK_RELEASE, 11, 69, 57, T),
    RULE(TK_ATTACK, 4, 65, 75, C), RULE(TK_BODY, 38, 91, 58, C),
    RULE(TK_DRIVE, 6, 51, 56, C), RULE(TK_HIGH_CUT, 50, 112, 59, C),
    RULE(TK_CUTOFF, 32, 115, 77, C), RULE(TK_RESONANCE, 0, 50, 56, C)
};
static const LxrRandomizerRule clapRules[] = {
    RULE(ACP_SNARE_MIX, 0, 100, 75, C), RULE(ACP_CLAP_PITCH, 25, 75, 67, P),
    RULE(ACP_BODY_PITCH, 5, 65, 69, P), RULE(ACP_NOISE_PITCH, 30, 70, 65, P),
    RULE(ACP_DECAY_TIME, 6, 75, 84, T), RULE(ACP_GATE_TIME, 20, 85, 48, T),
    RULE(ACP_GATE_AMOUNT, 0, 60, 35, C), RULE(ACP_CLAP_SPACING, 10, 85, 73, T),
    RULE(ACP_ACCENT, 0, 100, 65, C), RULE(ACP_CLAP_ROOM, 10, 85, 63, C),
    RULE(ACP_SNARE_BODY, 20, 100, 64, C), RULE(ACP_HEAD_SHAPE, 5, 95, 55, C),
    RULE(ACP_WIRES, 15, 85, 72, C), RULE(ACP_CLAP_TONE, 10, 95, 75, C),
    RULE(ACP_SNARE_TONE, 10, 95, 75, C), RULE(ACP_SNARE_SNAP, 10, 95, 70, C)
};
static const LxrRandomizerRule hatRules[] = {
    RULE(MH_BODY, 29, 96, 71, C), RULE(MH_TONE, 35, 112, 90, C),
    RULE(MH_TAIL, 18, 100, 91, T), RULE(MH_PITCH, 40, 100, 76, P),
    RULE(MH_LOW, 0, 49, 60, C), RULE(MH_LOW_CUT, 20, 87, 47, C),
    RULE(MH_SOURCE, 0, 2, 45, C | D),
    RULE(MH_CUTOFF, 38, 118, 72, C), RULE(MH_RESONANCE, 0, 46, 55, C)
};
#undef RULE

__attribute__((weak))
const LxrRandomizerRule *lxr_randomizer_module_rules(const char *engineId, unsigned *count)
{
    (void)engineId;
    *count = 0;
    return NULL;
}

__attribute__((weak))
int lxr_randomizer_module_index(const char *engineId, uint16_t stableId)
{
    (void)engineId;
    (void)stableId;
    return -1;
}

enum { BUILTIN_RULES, NATIVE_RULES, MODULE_RULES };

static const LxrRandomizerRule *rulesFor(unsigned engine, unsigned *count, int *native)
{
    const RackInstrument *instrument = rack_instrument(engine);
    *native = 0;
    if (!instrument) { *count = 0; return NULL; }
    const LxrRandomizerRule *module = lxr_randomizer_module_rules(instrument->id, count);
    if (module) { *native = MODULE_RULES; return module; }
    if (techno_kick_is_engine(engine)) {
        *count = sizeof(technoRules) / sizeof(*technoRules);
        return technoRules;
    }
    if (engine == ACP_ENGINE) {
        *count = sizeof(clapRules) / sizeof(*clapRules);
        return clapRules;
    }
    if (engine == MH_ENGINE) {
        *count = sizeof(hatRules) / sizeof(*hatRules);
        return hatRules;
    }
    if (engine < 6) {
        *native = NATIVE_RULES;
        *count = sizeof(nativeRules) / sizeof(*nativeRules);
        return nativeRules;
    }
    *count = 0;
    return NULL;
}

static int parameterFor(const uint8_t *kit, unsigned voice, unsigned engine,
                        const LxrRandomizerRule *rule, int source, int *rackIndex)
{
    int index = rule->stableId;
    if (source == NATIVE_RULES) index = rack_native_control_index(engine, rule->stableId);
    if (source == MODULE_RULES) index = lxr_randomizer_module_index(rack_instrument(engine)->id, rule->stableId);
    if (index < 0 || !rack_randomizer_control_allowed(engine, index)) return -1;
    if (engine == ACP_ENGINE && index < ACP_COUNT && !rack_acp_control_active(kit, voice, index)) return -1;
    int id = rack_parameter(voice, engine, index);
    if (id <= 0 || id >= RANDOM_PARAMETER_COUNT) return -1;
    if ((id >= PAR_VOL1 && id <= PAR_VOL6) ||
        (id >= PAR_PAN1 && id <= PAR_PAN6) ||
        (id >= PAR_AUDIO_OUT1 && id <= PAR_AUDIO_OUT6)) return -1;
    if (engine == TKC_ENGINE && index == TK_WAVE &&
        kit[PAR_RACK_VALUES + voice * 32 + TKC_WAVE_SCHEMA_BYTE] != TKC_WAVE_SCHEMA)
        return -1; /* Preserve legacy Core encoding. */
    if (rackIndex) *rackIndex = index;
    return id;
}

static int ruleEnabled(const LxrRandomizerRule *rule, unsigned categories)
{
    return (rule->flags & categories) && !(rule->flags & LXR_RANDOM_LOCKED) &&
           rule->sensitivity && rule->sensitivity <= 100;
}

static int controlRange(unsigned engine, int index, const LxrRandomizerRule *rule,
                        unsigned *lo, unsigned *hi)
{
    *lo = rule->minimum;
    *hi = rule->maximum;
    if (techno_kick_is_engine(engine) && index < TK_PARAM_COUNT) {
        #ifdef FREAKIT_EURO_STANDARD
        if (engine == ASB_ENGINE) index = asb_display_index(index);
#endif
        const TechnoKickControl *control = techno_kick_control(index);
        if (*lo < control->minimum) *lo = control->minimum;
        if (*hi > control->maximum) *hi = control->maximum;
    } else if (engine == MH_ENGINE && index < MH_PARAM_COUNT) {
        const unsigned max = modular_hat_control(index)->maximum;
        if (*hi > max) *hi = max;
    }
    return *lo < *hi;
}

static uint8_t nextValue(LxrRandomizer *state, unsigned from, const LxrRandomizerRule *rule,
                         unsigned amount, unsigned type, unsigned lo, unsigned hi)
{
    if (lo >= hi) return from;
    if (rule->flags & D) {
        if (draw(state, 10000) >= amount * rule->sensitivity) return from;
        unsigned to = lo + draw(state, hi - lo + 1);
        return to == from ? (to == hi ? lo : to + 1) : to;
    }
    if (type == LXR_RANDOM_FULL && amount == 100) return lo + draw(state, hi - lo + 1);
    /* Variation uses a bounded offset from the current patch. Other modes
       interpolate toward a new in-range destination with per-control strength. */
    const int strength = (int)(amount * rule->sensitivity);
    if (type == LXR_RANDOM_VARIATION) {
        int base = from < lo ? (int)lo : from > hi ? (int)hi : (int)from;
        const int radius = ((int)(hi - lo) * strength + 24999) / 25000;
        const int low = base - radius > (int)lo ? base - radius : (int)lo;
        const int high = base + radius < (int)hi ? base + radius : (int)hi;
        const int to = low + (int)draw(state, high - low + 1);
        const int delta = to - (int)from;
        return base == (int)from ? to : (int)from + delta * (int)amount / 100;
    }
    const int to = (int)lo + (int)draw(state, hi - lo + 1);
    const int delta = to - (int)from;
    return (int)from + delta * (type == LXR_RANDOM_FULL ? (int)amount * 100 : strength) / 10000;
}

static void append(LxrRandomizerBatch *batch, unsigned id, uint8_t value)
{
    batch->changes[batch->count++] = (LxrRandomizerChange){id, value};
}

unsigned lxr_randomizer_categories(unsigned type, unsigned locks)
{
    static const uint8_t categories[] = {T | P | C, T | P | C, T, P, C};
    return type < LXR_RANDOM_TYPE_COUNT ? categories[type] & ~locks : 0;
}

int lxr_randomizer_roll(LxrRandomizer *state, const uint8_t *kit, unsigned target, unsigned amount,
                       unsigned type, unsigned locks, LxrRandomizerBatch *batch)
{
    batch->count = 0;
    if (!amount || amount > 100 || target > LXR_RANDOM_KIT || type >= LXR_RANDOM_TYPE_COUNT) return 0;
    const unsigned start = target == LXR_RANDOM_KIT ? 0 : target;
    const unsigned end = target == LXR_RANDOM_KIT ? LXR_RANDOM_VOICES : target + 1;
#ifdef FREAKIT_DESKTOP_COMPACT
    if (state->version == SAVED_ONLY - 1) renumber(state);
#endif
    const uint32_t version = ++state->version;
    const unsigned categories = lxr_randomizer_categories(type, locks);

    for (unsigned voice = start; voice < end; ++voice) {
        const unsigned engine = rack_engine(kit, voice);
        unsigned count;
        int native;
        const LxrRandomizerRule *rules = rulesFor(engine, &count, &native);
        Edit edits[32];
        unsigned changed = 0;
        for (unsigned i = 0; i < count && changed < 32; ++i) {
            const LxrRandomizerRule *rule = &rules[i];
            if (!ruleEnabled(rule, categories)) continue;
            int index;
            const int id = parameterFor(kit, voice, engine, rule, native, &index);
            if (id < 0 || state->owner[id] == version) continue;
            unsigned lo, hi;
            if (!controlRange(engine, index, rule, &lo, &hi)) continue;
            const uint8_t before = kit[id];
            const uint8_t after = nextValue(state, before, rule, amount, type, lo, hi);
            if (after == before) continue;
            uint32_t previous = state->owner[id];
            if (!previous || state->expected[id] != before) {
                previous = 0;
                state->saved[id] = before;
            }
            state->owner[id] = version;
            state->expected[id] = after;
            edits[changed++] = (Edit){previous, id, before, after};
            append(batch, id, after);
        }
        if (changed) {
            History *history = target == LXR_RANDOM_KIT ? &state->kit[voice] : &state->voice[voice];
            Edit *storage = target == LXR_RANDOM_KIT ? state->kitEdits[voice] : state->voiceEdits[voice];
            *history = (History){version, changed, engine};
            memcpy(storage, edits, changed * sizeof(*edits));
        }
    }
    /* A whole-kit operation replaces its prior per-voice records only when
       at least one voice changed (including records for unchanged voices). */
    if (target == LXR_RANDOM_KIT && batch->count)
        for (unsigned voice = 0; voice < LXR_RANDOM_VOICES; ++voice)
            if (state->kit[voice].version != version) state->kit[voice].count = 0;
    return batch->count != 0;
}

static int canUndo(const LxrRandomizer *state, const uint8_t *kit, const History *history, const Edit *edit)
{
    return state->owner[edit->id] == history->version && kit[edit->id] == edit->after;
}

static int available(const LxrRandomizer *state, const uint8_t *kit, unsigned engine,
                     const History *history, const Edit *edits)
{
    if (history->engine == engine)
        for (unsigned i = 0; i < history->count; ++i)
            if (canUndo(state, kit, history, &edits[i])) return 1;
    return 0;
}

/* A newer per-voice roll owns the audible value. Rebase that roll's
   predecessor so undoing it later cannot resurrect a canceled kit roll. */
static int voicePredecessor(const LxrRandomizer *state, const uint8_t *kit, unsigned voice,
                            const Edit *kitEdit)
{
    const History *history = &state->voice[voice];
    if (history->engine != state->kit[voice].engine) return -1;
    for (unsigned i = 0; i < history->count; ++i) {
        const Edit *entry = &state->voiceEdits[voice][i];
        if (entry->id == kitEdit->id && entry->previous == state->kit[voice].version &&
            canUndo(state, kit, history, entry)) return i;
    }
    return -1;
}

static int undoTargets(LxrRandomizer *state, const uint8_t *kit, unsigned target,
                       int kitRoll, LxrRandomizerBatch *batch)
{
    batch->count = 0;
    if (target > LXR_RANDOM_KIT) return 0;
    int rebased = 0;
    const unsigned start = target == LXR_RANDOM_KIT ? 0 : target;
    const unsigned end = target == LXR_RANDOM_KIT ? LXR_RANDOM_VOICES : target + 1;
    for (unsigned voice = start; voice < end; ++voice) {
        const unsigned engine = rack_engine(kit, voice);
        const int kitAvailable = available(state, kit, engine, &state->kit[voice], state->kitEdits[voice]);
        const int voiceAvailable = available(state, kit, engine, &state->voice[voice], state->voiceEdits[voice]);
        const int useKit = target == LXR_RANDOM_KIT ? kitRoll :
                           (kitAvailable && (!voiceAvailable || state->kit[voice].version > state->voice[voice].version));
        History *history = useKit ? &state->kit[voice] : &state->voice[voice];
        const Edit *edits = useKit ? state->kitEdits[voice] : state->voiceEdits[voice];
        if (history->engine != engine || (!useKit && !voiceAvailable)) continue;
        for (unsigned i = 0; i < history->count; ++i) {
            const Edit *edit = &edits[i];
            if (!canUndo(state, kit, history, edit)) {
                if (useKit) {
                    const int index = voicePredecessor(state, kit, voice, edit);
                    if (index >= 0) {
                        Edit *newer = &state->voiceEdits[voice][index];
                        newer->before = edit->before;
                        newer->previous = edit->previous;
                        rebased = 1;
                    }
                }
                continue;
            }
            /* Keep the persistence baseline even when Undo crosses an explicit save. */
            state->owner[edit->id] = edit->previous ? edit->previous :
                                    state->saved[edit->id] != edit->before ? SAVED_ONLY : 0;
            state->expected[edit->id] = edit->before;
            append(batch, edit->id, edit->before);
        }
        history->count = 0;
    }
    return batch->count != 0 || rebased;
}

int lxr_randomizer_undo(LxrRandomizer *state, const uint8_t *kit, unsigned target, LxrRandomizerBatch *batch)
{
    return undoTargets(state, kit, target, 1, batch);
}

/* Undo one independent roll per voice in a single bounded audio batch. */
int lxr_randomizer_undo_voices(LxrRandomizer *state, const uint8_t *kit, LxrRandomizerBatch *batch)
{
    return undoTargets(state, kit, LXR_RANDOM_KIT, 0, batch);
}

unsigned lxr_randomizer_undo_mask(const LxrRandomizer *state, const uint8_t *kit)
{
    unsigned mask = 0;
    for (unsigned voice = 0; voice < LXR_RANDOM_VOICES; ++voice) {
        const unsigned engine = rack_engine(kit, voice);
        if (available(state, kit, engine, &state->kit[voice], state->kitEdits[voice]))
            mask |= (1u << LXR_RANDOM_KIT) | (1u << voice);
        if (available(state, kit, engine, &state->voice[voice], state->voiceEdits[voice]))
            mask |= 1u << voice;
        if (!(mask & (1u << LXR_RANDOM_KIT)) && state->kit[voice].engine == engine)
            for (unsigned i = 0; i < state->kit[voice].count; ++i) {
                if (voicePredecessor(state, kit, voice, &state->kitEdits[voice][i]) >= 0) {
                    mask |= 1u << LXR_RANDOM_KIT;
                    break;
                }
            }
    }
    return mask;
}

static int revertVoice(LxrRandomizer *state, const uint8_t *kit, const uint8_t *reference,
                       unsigned voice, LxrRandomizerBatch *batch)
{
    const unsigned engine = rack_engine(kit, voice);
    if (engine != rack_engine(reference, voice)) return 0;
    unsigned count;
    int source;
    const LxrRandomizerRule *rules = rulesFor(engine, &count, &source);
    unsigned changed = 0;
    for (unsigned i = 0; i < count && changed < 32; ++i) {
        const LxrRandomizerRule *rule = &rules[i];
        if (!ruleEnabled(rule, T | P | C)) continue;
        int index;
        const int id = parameterFor(kit, voice, engine, rule, source, &index);
        if (id < 0 || kit[id] == reference[id]) continue;
        unsigned lo, hi;
        if (!controlRange(engine, index, rule, &lo, &hi) ||
            parameterFor(reference, voice, engine, rule, source, NULL) != id) continue;
        if (!batch) return 1;

        /* Keep the pre-audition value for autosave, including any manual edit
           that preceded the roll or the revert. */
        if (!state->owner[id] || state->expected[id] != kit[id]) state->saved[id] = kit[id];
        state->owner[id] = state->saved[id] == reference[id] ? 0 : SAVED_ONLY;
        state->expected[id] = reference[id];
        append(batch, id, reference[id]);
        ++changed;
    }
    if (changed) state->voice[voice].count = state->kit[voice].count = 0;
    return changed != 0;
}

int lxr_randomizer_revert(LxrRandomizer *state, const uint8_t *kit, const uint8_t *reference,
                         unsigned target, LxrRandomizerBatch *batch)
{
    batch->count = 0;
    if (!reference || target > LXR_RANDOM_KIT) return 0;
    const unsigned start = target == LXR_RANDOM_KIT ? 0 : target;
    const unsigned end = target == LXR_RANDOM_KIT ? LXR_RANDOM_VOICES : target + 1;
    for (unsigned voice = start; voice < end; ++voice)
        revertVoice(state, kit, reference, voice, batch);
    return batch->count != 0;
}

unsigned lxr_randomizer_revert_mask(const uint8_t *kit, const uint8_t *reference)
{
    if (!reference) return 0;
    unsigned mask = 0;
    for (unsigned voice = 0; voice < LXR_RANDOM_VOICES; ++voice)
        if (revertVoice(NULL, kit, reference, voice, NULL)) mask |= 1u << voice;
    return mask ? mask | (1u << LXR_RANDOM_KIT) : 0;
}

void lxr_randomizer_forget_voice(LxrRandomizer *state, const uint8_t *kit, unsigned voice)
{
    if (voice >= LXR_RANDOM_VOICES) return;
    const unsigned engine = rack_engine(kit, voice);
    unsigned count;
    int native;
    const LxrRandomizerRule *rules = rulesFor(engine, &count, &native);
    for (unsigned i = 0; i < count; ++i) {
        int index;
        const int id = parameterFor(kit, voice, engine, &rules[i], native, &index);
        if (id >= 0) state->owner[id] = 0;
    }
    state->voice[voice].count = state->kit[voice].count = 0;
}

void lxr_randomizer_save_view(const LxrRandomizer *state, const uint8_t *kit, uint8_t *out)
{
    for (unsigned id = 0; id < RANDOM_PARAMETER_COUNT; ++id)
        out[id] = state && state->owner[id] && kit[id] == state->expected[id] ? state->saved[id] : kit[id];
    if ((int)RANDOM_PARAMETER_COUNT < (int)END_OF_SOUND_PARAMETERS && out != kit)
        memmove(out + RANDOM_PARAMETER_COUNT, kit + RANDOM_PARAMETER_COUNT,
                END_OF_SOUND_PARAMETERS - RANDOM_PARAMETER_COUNT);
}
