#include "Performance/Playback.h"
/* GPL-3.0-only. Offline initialization plus original firmware parameter and mixer paths. */
#define main lxr_offline_main
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "../Renderer/render.c"
#undef main
#include "Bridge.h"
#include "Preset/InitKit.h"
#ifdef FREAKIT_EURO_STANDARD
#include "Soundengine/DSPAudio/TechnoKickCore.h"
#endif
#include "ReturnMixer.h"
#include "DawOutput.h"
#include "menu/menu.h"
#include "menu/CcNr2Text.h"
#include "frontPanelParser_ui.h"
#define KIT_MORPH_PARAMETERS (LXR_KIT_MORPH_BYTES - 2)
#include <stdatomic.h>
#include <time.h>
#include "Soundengine/DSPAudio/mixer.h"
#include "Soundengine/MIDI/MidiParser.h"
#include "Soundengine/MIDI/ParameterArray.h"
#include "Soundengine/ModMatrix_Processor.h"
/* UI publishes raw firmware values; only the audio thread touches DSP state. */
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    uint32_t v_randomState;
    _Atomic int v_values[NUM_PARAMS];
    _Atomic unsigned duckRevision;
    unsigned renderedDuckRevision;
    _Atomic int v_extendedFx;
    _Atomic int v_extendedThirdFx;
    _Atomic int v_filterEnvDirty;
    _Atomic int v_matrixDirty;
    _Atomic unsigned v_request[6];
#ifdef FREAKIT_EURO_STANDARD
    _Atomic unsigned asbMidiKey[6];  // Channel and original MIDI note, plus one.
    unsigned asbGateVoice;           // Audio thread only, one-based.
#endif
    _Atomic uint64_t midiWords[(LXR_MIDI_FOOTER_SIZE + 7) / 8];
    _Atomic unsigned midiRevision;
    _Atomic uint32_t midiLearn, midiLearnEpoch;
    _Atomic uint32_t midiActivity[LXR_MIDI_VOICES];
    int v_applied[NUM_PARAMS];
    int16_t v_dac1[OUTPUT_DMA_SIZE*2];
    int16_t v_dac2[OUTPUT_DMA_SIZE*2];
    unsigned v_cursor;
    uint64_t standaloneSamples;
    _Atomic uint64_t v_measuredTicks, lastOverloadNs;
    uint64_t v_timingSum;
    unsigned v_timingBlocks;
    double v_referenceTicks;
    _Atomic unsigned kitMorphRevision;
    _Atomic uint8_t kitMorphDocument[LXR_KIT_MORPH_BYTES];
    uint8_t morphTarget[KIT_MORPH_PARAMETERS];
    unsigned renderedKitRevision, auditionRevision;
    int hasMorphTarget, baseEdited;
    unsigned renderedKitAmount;
    int legacyWasActive;
    _Atomic unsigned v_sceneGeneration;
    _Atomic unsigned v_sceneCount;
    _Atomic unsigned v_sceneDeferred;
    _Atomic unsigned v_requestedAmount;
    _Atomic uint32_t overrideGeneration, overrideWrites;
    _Atomic uint64_t overrides[END_OF_SOUND_PARAMETERS];
    uint32_t renderedOverrideGeneration, renderedOverrideWrites;
    _Atomic unsigned v_requestedMutes;
    _Atomic uint32_t v_sceneEntries[LXR_SCENE_MAX_ENTRIES];
    LxrScene v_audioScene;
    LxrScene v_stagedScene;
    LxrScene v_candidate;
    int v_switchingScene;
    unsigned v_audioGeneration;
    unsigned v_audioAmount;
    uint8_t v_supported[NUM_PARAMS];
    uint16_t refreshIDs[NUM_PARAMS];
    unsigned refreshCount;
} BridgeHostState;
LXR_HOST_STATE(BridgeHostState, Bridge, {
    .v_randomState = 1,
    .v_cursor = OUTPUT_DMA_SIZE,
    .overrideGeneration = 1,
})
uint32_t *lxr_host_random(void) { return &hostState()->v_randomState; }
#define values (hostState()->v_values)
#define extendedFx (hostState()->v_extendedFx)
#define extendedThirdFx (hostState()->v_extendedThirdFx)
#define filterEnvDirty (hostState()->v_filterEnvDirty)
#define matrixDirty (hostState()->v_matrixDirty)
#define request (hostState()->v_request)
#define applied (hostState()->v_applied)
#define dac1 (hostState()->v_dac1)
#define dac2 (hostState()->v_dac2)
#define cursor (hostState()->v_cursor)
#define measuredTicks (hostState()->v_measuredTicks)
#define timingSum (hostState()->v_timingSum)
#define timingBlocks (hostState()->v_timingBlocks)
#define referenceTicks (hostState()->v_referenceTicks)
#define sceneGeneration (hostState()->v_sceneGeneration)
#define sceneCount (hostState()->v_sceneCount)
#define sceneDeferred (hostState()->v_sceneDeferred)
#define requestedAmount (hostState()->v_requestedAmount)
#define requestedMutes (hostState()->v_requestedMutes)
#define sceneEntries (hostState()->v_sceneEntries)
#define audioScene (hostState()->v_audioScene)
#define stagedScene (hostState()->v_stagedScene)
#define candidate (hostState()->v_candidate)
#define switchingScene (hostState()->v_switchingScene)
#define audioGeneration (hostState()->v_audioGeneration)
#define audioAmount (hostState()->v_audioAmount)
#define supported (hostState()->v_supported)
#define refreshIDs (hostState()->refreshIDs)
#define refreshCount (hostState()->refreshCount)
#endif










int lxr_mac_cpu_warning(void) {
 const uint64_t last = atomic_load_explicit(&hostState()->lastOverloadNs, memory_order_relaxed);
 return last && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - last < UINT64_C(1500000000);
}
double lxr_mac_cpu_ratio(void) {
 return referenceTicks > 0 ? atomic_load(&measuredTicks) / referenceTicks : 0;
}
/* Main-thread startup only, before AVAudioEngine exists. Same DSP and host clock. */
/* One editor thread publishes targets. The audio thread keeps its own copy
   and defers a snapshot if the editor publishes again while it is reading. */






static void publishScene(const LxrScene *scene, unsigned transition)
{
    atomic_fetch_add(&sceneGeneration, 1);
    unsigned count = 0;
    for (unsigned i = 0; scene && i < scene->count && i < LXR_SCENE_MAX_ENTRIES; ++i) {
        const LxrSceneEntry *entry = &scene->entries[i];
#ifndef FREAKIT_EURO_RAM
        if (entry->mode || entry->reserved) continue;
#endif
        const uint32_t packed = entry->parameter | (uint32_t)entry->module << 16 | (uint32_t)entry->target << 24;
        atomic_store(&sceneEntries[count++], packed);
    }
    atomic_store(&sceneCount, count);
    atomic_store(&sceneDeferred, transition);
    atomic_fetch_add(&sceneGeneration, 1);
}

void lxr_mac_scene_publish(const LxrScene *scene) { publishScene(scene, 0); }
void lxr_mac_scene_select(const LxrScene *scene) { publishScene(scene, 1); }

enum { MORPH_AMOUNT_MASK = 1023, MORPH_PREVIEW = 1024, MORPH_MIDI_CC = 11 };

uint32_t lxr_mac_scene_override_generation(void)
{
    return atomic_load(&hostState()->overrideGeneration);
}

void lxr_mac_scene_clear_overrides(void)
{
    atomic_fetch_add(&hostState()->overrideGeneration, 1);
}

int lxr_mac_scene_override(unsigned id, unsigned module, unsigned value, uint32_t generation)
{
    BridgeHostState *state = hostState();
    if (id >= END_OF_SOUND_PARAMETERS || module > 127 || value > 255 ||
        generation != atomic_load(&state->overrideGeneration)) return 0;
    const uint64_t packed = ((uint64_t)generation << 16) | (module << 8) | value;
    if (atomic_exchange(&state->overrides[id], packed) != packed)
        atomic_fetch_add(&state->overrideWrites, 1);
    return generation == atomic_load(&state->overrideGeneration);
}

int lxr_mac_scene_override_value(unsigned id, unsigned module, uint32_t generation)
{
    if (id >= END_OF_SOUND_PARAMETERS) return -1;
    const uint64_t packed = atomic_load_explicit(&hostState()->overrides[id], memory_order_relaxed);
    return (packed >> 16) == generation && ((packed >> 8) & 255) == module ? (int)(packed & 255) : -1;
}

static void requestSceneAmount(unsigned permille, int fromMidi)
{
    permille = permille <= LXR_SCENE_FULL ? permille : LXR_SCENE_FULL;
    unsigned previous = atomic_load(&requestedAmount);
    do {
        if ((fromMidi && (previous & MORPH_PREVIEW)) || (previous & MORPH_AMOUNT_MASK) == permille) return;
    } while (!atomic_compare_exchange_weak(&requestedAmount, &previous, (previous & MORPH_PREVIEW) | permille));
    lxr_mac_scene_clear_overrides();
}

void lxr_mac_scene_amount(unsigned permille) { requestSceneAmount(permille, 0); }

unsigned lxr_mac_scene_requested_amount(void) { return atomic_load(&requestedAmount) & MORPH_AMOUNT_MASK; }

void lxr_mac_scene_render_amount(unsigned permille)
{
    atomic_store(&requestedAmount, permille <= LXR_SCENE_FULL ? permille : LXR_SCENE_FULL);
}

void lxr_mac_scene_preview(int enabled)
{
    if (enabled) atomic_fetch_or(&requestedAmount, MORPH_PREVIEW);
    else atomic_fetch_and(&requestedAmount, ~MORPH_PREVIEW);
}

int lxr_mac_midi_morph(unsigned status, unsigned cc, unsigned value)
{
    return (status & 0xf0u) == 0xb0u && cc == MORPH_MIDI_CC && value <= 127
        ? (int)((value * LXR_SCENE_FULL + 63) / 127) : -1;
}

unsigned lxr_mac_effective_mutes(unsigned mutes, unsigned solos)
{
    return (mutes | (solos ? ~solos : 0)) & 0x3fu;
}

void lxr_mac_mutes(unsigned mask)
{
    const unsigned previous = atomic_exchange(&requestedMutes, mask & 0x3fu);
    lxr_mac_clear_voice_activity(mask & ~previous);
}

// Scene playback owns component audition in the software host.
extern int lxr_mac_audition_masks(unsigned id);
extern unsigned lxr_mac_audition_revision(void);
#define lxr_component_browser_masks(id) lxr_mac_audition_masks(id)
#include "FirmwareKitMorph.inc"
#undef lxr_component_browser_masks

static void sendKitMorph(BridgeHostState *state, uint8_t amount)
{
    const uint8_t *preview = lxr_scene_dsp_kit(activeParameters);
    for (unsigned id = 0; id < KIT_MORPH_PARAMETERS; ++id)
        host_morph_tick(1, id, amount, lxr_mac_audition_masks(id) ? preview : activeParameters, state->morphTarget);
}

extern uint8_t *lxr_host_preset_morphValue(void);

int lxr_mac_kit_morph_global_offset(void) { return PAR_MORPH_TARGET - PAR_BEGINNING_OF_GLOBALS; }

void lxr_mac_kit_morph(const uint8_t *document)
{
    BridgeHostState *state = hostState();
    atomic_fetch_add(&state->kitMorphRevision, 1);
    for (unsigned i = 0; i < LXR_KIT_MORPH_BYTES; ++i)
        atomic_store(&state->kitMorphDocument[i], document ? document[i] : (i == 0 ? 255 : 0));
    atomic_fetch_add(&state->kitMorphRevision, 1);
}

static void receiveKitMorph(BridgeHostState *state)
{
    unsigned generation = atomic_load(&state->kitMorphRevision);
    if ((generation & 1u) || generation == state->renderedKitRevision) return;
    uint8_t document[LXR_KIT_MORPH_BYTES];
    for (unsigned i = 0; i < sizeof document; ++i)
        document[i] = atomic_load(&state->kitMorphDocument[i]);
    if (generation != atomic_load(&state->kitMorphRevision)) return;
    state->renderedKitRevision = generation;
    state->hasMorphTarget = document[0] < NUM_KIT_SLOTS;
    activeParameters[PAR_MORPH_TARGET] = state->hasMorphTarget ? document[0] : 0;
    activeParameters[PAR_MORPH] = state->hasMorphTarget ? document[1] : 0;
    *lxr_host_preset_morphValue() = activeParameters[PAR_MORPH];
    memcpy(state->morphTarget, document + 2, sizeof state->morphTarget);
    state->baseEdited = 1;
}

static void refreshScene(void)
{
    unsigned generation = atomic_load(&sceneGeneration);
    int changed = 0;
    if (!(generation & 1u) && generation != audioGeneration) {
        unsigned count = atomic_load(&sceneCount);
        const unsigned transition = atomic_load(&sceneDeferred);
        for (unsigned i = 0; i < count; ++i) {
            uint32_t packed = atomic_load(&sceneEntries[i]);
            candidate.entries[i] = (LxrSceneEntry){.parameter = packed & 0xffff, .module = (packed >> 16) & 255, .target = packed >> 24};
        }
        if (generation == atomic_load(&sceneGeneration)) {
            candidate.count = count;
            switchingScene = transition;
            LxrScene *destination = switchingScene ? &stagedScene : &audioScene;
            memcpy(destination->entries, candidate.entries, count * sizeof(candidate.entries[0]));
            destination->count = count;
            audioGeneration = generation;
            changed = !switchingScene;
        }
    }
    if (switchingScene && !audioAmount && lxr_scene_dsp_kit(activeParameters) == activeParameters) {
        audioScene = stagedScene;
        switchingScene = 0;
        changed = 1;
    }
    BridgeHostState *state = hostState();
    receiveKitMorph(state);
    const unsigned kitAmount = state->hasMorphTarget ? *lxr_host_preset_morphValue() : 0;
    const int legacy = kitAmount || activeParameters[PAR_MORPH];
    const unsigned target = switchingScene || legacy ? 0 : lxr_mac_scene_requested_amount();
    if (legacy && !state->legacyWasActive) lxr_scene_clear_playback();
    audioAmount = legacy ? 0 : lxr_scene_smooth(audioAmount, target);
    const uint32_t overrideEpoch = atomic_load(&state->overrideGeneration);
    const uint32_t writes = atomic_load(&state->overrideWrites);
    const int overridesChanged = overrideEpoch != state->renderedOverrideGeneration ||
                                 writes != state->renderedOverrideWrites;
    // Restore legacy CC values before handing control back to the scene overlay.
    if (!legacy && state->renderedKitAmount) {
        sendKitMorph(state, 0);
        changed = 1;
    }
    lxr_scene_prepare_with_overrides(activeParameters, &audioScene, audioAmount, changed, overridesChanged,
                                     lxr_mac_scene_override_value, overrideEpoch);
    unsigned audition = lxr_mac_audition_revision();
    if (legacy && (kitAmount != state->renderedKitAmount || state->baseEdited || audition != state->auditionRevision)) {
        sendKitMorph(state, kitAmount);
    }
    state->auditionRevision = audition;
    state->legacyWasActive = legacy;
    state->renderedKitAmount = kitAmount;
    state->baseEdited = 0;
    state->renderedOverrideGeneration = overrideEpoch;
    state->renderedOverrideWrites = writes;
    /* One hosted hi-hat button controls both hardware articulations. */
    const unsigned mutes = atomic_load(&requestedMutes);
    mixer_muteMask = (uint8_t)(mutes | ((mutes & (1u << MIXER_HAT_CHANNEL)) ? MIXER_OPEN_HAT_BIT : 0));
}

void lxr_mac_cpu_reference(void) {
 lxr_mac_init();
 float samples[OUTPUT_DMA_SIZE * 4];
 timingSum = 0; timingBlocks = 0;
 for (unsigned b = 0; b < 512; b++) {
  if (b % 16 == 0) for (int ch = 0; ch < 6; ch++) lxr_mac_trigger(ch, 0, 127);
  lxr_mac_render_jacks(samples, OUTPUT_DMA_SIZE);
 }
 referenceTicks = atomic_load(&measuredTicks);
 lxr_mac_init();
 timingSum = 0; timingBlocks = 0;
 atomic_store(&measuredTicks, 0);
}

static void refresh(void);
int lxr_stock_init_size(void) { return INIT_KIT_SIZE; }
const uint8_t *lxr_stock_init_kit(void) { return initKit; }
int lxr_mac_stock_count(void){return PAR_RACK_TAG;}
unsigned lxr_mac_kit_storage_size(const uint8_t *kit) { return FxKit_size(kit); }
void lxr_mac_validate_kit(uint8_t *kit, unsigned count) { FxKit_clearInvalid(kit, count); }
int lxr_mac_has_dual_fx(const uint8_t *kit) { return FxKit_hasExtension(kit); }
int lxr_mac_has_cutoff_offset(const uint8_t *kit) { return CutoffOffsetKit_has(kit); }
int lxr_mac_cutoff_offset_parameter(int channel) {
 return channel >= 0 && channel < 6 ? PAR_CUTOFF_OFFSET_VALUES + channel : -1;
}
int lxr_mac_filter_env_parameter(int channel, int field) {
 return channel >= 0 && channel < 6 && field >= 0 && field < 3 ? PAR_FILTER_ENV_VALUES + 3 * channel + field : -1;
}
int lxr_mac_is_filter_env(int id) { return id >= 0 && FilterEnvKit_control(id); }
int lxr_mac_filter_env_offset(int id) { return lxr_mac_is_filter_env(id) && FilterEnvKit_max(id) == 200 ? -100 : 0; }
void lxr_mac_set_kit_filter_env(uint8_t *kit, unsigned id, uint8_t value) { FilterEnvKit_set(kit, id, value); }
int lxr_mac_performance_fx_parameter(int index) {
 return index >= 0 && index < 4 ? PAR_PERF_FX_DJF + index : -1;
}
int lxr_mac_master_fx_parameter(int slot) {
 return slot >= 0 && slot < LXR_MASTER_SLOTS ? PAR_MASTER_FX_VALUE + slot : -1;
}
void lxr_mac_set_kit_master_fx_type(uint8_t *kit, unsigned slot, unsigned type) {
 if (slot >= LXR_MASTER_SLOTS || MasterFxKit_type(kit, slot) == type) return;
 if (type == LXR_MASTER_SAMPLE_RATE_REDUCER) {
  /* Initialize MFX1 with the existing migration, then reserve this slot for the global control. */
  MasterFxKit_set_type(kit, slot, LXR_MASTER_OFF);
  kit[PAR_MASTER_FX_TYPE + slot] = LXR_MASTER_SAMPLE_RATE_REDUCER;
  kit[PAR_MASTER_FX_VALUE + slot] = 0;
 } else {
  MasterFxKit_set_type(kit, slot, type);
 }
}
void lxr_mac_strip_desktop_master_fx(uint8_t *kit, unsigned count) {
 if (count < PAR_DUCK_TAG || !MasterFxKit_has(kit)) return;
 for (unsigned slot = 0; slot < LXR_MASTER_SLOTS; ++slot)
  if (MasterFxKit_type(kit, slot) == LXR_MASTER_SAMPLE_RATE_REDUCER)
   MasterFxKit_set_type(kit, slot, LXR_MASTER_OFF);
}
int lxr_mac_is_performance_fx(int id) { return id >= 0 && PerformanceFxKit_control(id); }
int lxr_mac_has_performance_fx(const uint8_t *kit) { return PerformanceFxKit_has(kit); }
void lxr_mac_set_kit_performance_fx(uint8_t *kit, unsigned id, uint8_t value) { PerformanceFxKit_set(kit, id, value); }
int lxr_mac_kit_return_offset(const uint8_t *kit) {
 if (FxKit_size(kit) == END_OF_SOUND_PARAMETERS || MasterFxKit_has(kit) || PerformanceFxKit_has(kit) || CutoffOffsetKit_has(kit) || FxKit_hasDirect(kit) || kit[PAR_MATRIX_TAG] == 'M') return 8 + FxKit_size(kit);
 return 8 + (FilterEnvKit_has(kit) ? PAR_MATRIX_TAG : PAR_FILTER_ENV_TAG);
}
int lxr_mac_matrix_parameter(int slot) {
 return slot >= 0 && slot < NUM_MOD_SLOTS ? PAR_MATRIX_VALUES + slot : -1;
}
int lxr_mac_matrix_slot(int id) {
 return id >= PAR_MATRIX_VALUES && id < PAR_FX_DIRECT_TAG ? id - PAR_MATRIX_VALUES : -1;
}
int lxr_mac_matrix_code(const uint8_t *kit, int slot) { return Matrix_code(kit, slot); }
void lxr_mac_set_kit_matrix(uint8_t *kit, int slot, unsigned code) { Matrix_set(kit, slot, code); }
void lxr_mac_fill_fx_defaults(uint8_t *kit) {
 for (unsigned id = PAR_SEND_A; id < END_OF_SOUND_PARAMETERS; ++id)
  if (FxKit_control(id)) kit[id] = FxKit_get(kit, id);
}
int lxr_mac_set_direct_output(uint8_t *kit, int id, uint8_t value) {
 if (id < 0 || !FxKit_selectsDirect(id, value)) return 0;
 FxKit_markDirectOutput(kit, id, value);
 kit[id] = value;
 return 1;
}
int lxr_mac_is_fx_control(int id) { return id >= 0 && FxKit_control(id); }
void lxr_mac_set_kit_fx(uint8_t *kit, unsigned id, uint8_t value) { FxKit_set(kit, id, value); }
int lxr_mac_rack_parameter(unsigned channel,unsigned engine,unsigned index){
 return rack_parameter(channel,engine,index);
}
int lxr_mac_rack_engine(const uint8_t *kit,unsigned channel){return rack_engine(kit,channel);}
void lxr_mac_assign(uint8_t *kit,unsigned channel,unsigned engine){
 rack_assign(kit, channel, engine);
}
double lxr_mac_sample_rate(void){return REAL_FS;}
static void apply(int id,int value) {
 activeParameters[id]=value;
 if(id>=PAR_CV_DEST_1 && id<=PAR_CV_DEST_18)return;
 if(id>=256)return;
 MidiMsg msg={0}; msg.status=id<128?MIDI_CC:CC_2;
 msg.data1=id<128?id+1:id-128;msg.data2=value;
 midiParser_ccHandler(msg,0,0,0);
}
int lxr_mac_default(int id){
 if (lxr_mac_is_filter_env(id)) return FilterEnvKit_default(id);
 if (lxr_mac_is_performance_fx(id)) return PerformanceFxKit_default(id);
 return lxr_mac_is_fx_control(id) ? FxKit_default(id) : (id >= 0 && id < NUM_PARAMS ? p(id) : 0);
}
int lxr_mac_kit_count(void){return END_OF_SOUND_PARAMETERS;}
int lxr_mac_get(int id){return id>=0&&id<END_OF_SOUND_PARAMETERS?atomic_load(&values[id]):0;}
static int kitValue(const uint8_t *kit, int id) {
 if (FilterEnvKit_control(id)) return FilterEnvKit_get(kit, id);
 if (PerformanceFxKit_control(id)) return PerformanceFxKit_get(kit, id);
 return FxKit_control(id) ? FxKit_get(kit, id) : kit[id];
}
int lxr_mac_duck_depth_parameter(int target) {
 return target >= 0 && target < DUCK_TARGET_COUNT ? PAR_DUCK_DEPTH + target : -1;
}
void lxr_mac_publish_duck(const uint8_t *kit) {
 BridgeHostState *state = hostState();
 atomic_fetch_add(&state->duckRevision, 1);
 for (int id = PAR_DUCK_TAG; id < END_OF_SOUND_PARAMETERS; ++id)
  atomic_store_explicit(&values[id], kit[id], memory_order_relaxed);
 atomic_fetch_add_explicit(&state->duckRevision, 1, memory_order_release);
}
static void refreshDuck(void) {
 BridgeHostState *state = hostState();
 const unsigned revision = atomic_load_explicit(&state->duckRevision, memory_order_acquire);
 if ((revision & 1u) || state->renderedDuckRevision == revision) return;
 uint8_t bytes[END_OF_SOUND_PARAMETERS - PAR_DUCK_TAG];
 for (unsigned i = 0; i < sizeof(bytes); ++i)
  bytes[i] = atomic_load_explicit(&values[PAR_DUCK_TAG + i], memory_order_relaxed);
 atomic_thread_fence(memory_order_acquire);
 if (revision == atomic_load_explicit(&state->duckRevision, memory_order_relaxed)) {
  memcpy(activeParameters + PAR_DUCK_TAG, bytes, sizeof(bytes));
  state->renderedDuckRevision = revision;
 }
}
void lxr_mac_publish_master_fx(const uint8_t *kit) {
 for (int id = PAR_MASTER_FX_TYPE; id < PAR_DUCK_TAG; ++id)
  atomic_store_explicit(&values[id], kit[id], memory_order_relaxed);
 atomic_store_explicit(&values[PAR_MASTER_FX_TAG], MasterFxKit_has(kit) ? 'M' : 0, memory_order_release);
}
/* Publish raw control changes between callbacks; keep playing voice and FX state. */
void lxr_mac_publish_kit(const uint8_t *parameters) {
 if (!rack_kit_allowed(parameters, END_OF_SOUND_PARAMETERS)) return;
 for (int id = 0; id < PAR_MASTER_FX_TAG; id++)
  atomic_store(&values[id], kitValue(parameters, id));
 lxr_mac_publish_master_fx(parameters);
 lxr_mac_publish_duck(parameters);
 atomic_store_explicit(&filterEnvDirty, 1, memory_order_release);
 atomic_store_explicit(&matrixDirty, 1, memory_order_release);
 atomic_store(&extendedThirdFx, FxKit_hasThird(parameters));
 atomic_store(&extendedFx, FxKit_hasExtension(parameters));
}
static int liveMaximum(int id)
{
    const int bus = FxKit_stereoBus(id);
    if (bus >= 0 && atomic_load(&values[FxKit_busId(bus, PAR_FX_TYPE)]) == FX_DELAY)
        return DELAY_STEREO_MAX_MS;
    return lxr_mac_max(id);
}
/* Called only with AVAudioEngine stopped. Raw kit bytes are never normalized. */
void lxr_mac_load(const uint8_t *parameters){
 if (!rack_kit_allowed(parameters, END_OF_SOUND_PARAMETERS)) return;
#ifdef FREAKIT_EURO_STANDARD
 hostState()->asbGateVoice = 0;
 lxr_mac_release_midi_keys();
#endif
 duck_reset();
 LxrReturn_reset();
 LxrDaw_resetPerformanceFx();
 atomic_store(&hostState()->lastOverloadNs, 0);
 lxr_scene_clear_playback();
 lxr_mac_scene_render_amount(0);
 lxr_mac_scene_publish(NULL);
 audioAmount = 0;
 switchingScene = 0;
 mixer_muteMask = 0;
 mixer_hatOpen = 0;
 hostState()->renderedKitAmount = hostState()->renderedKitRevision = 0;
 hostState()->legacyWasActive = hostState()->hasMorphTarget = 0;
 *lxr_host_preset_morphValue() = 0;
 memset(activeParameters,0,sizeof(activeParameters));memset(cvModulators,0,sizeof(cvModulators));
 defaults();mixer_init();parameterArray_init();CV_Init();
 extern void lxr_host_enable_jacks(void);
 lxr_host_enable_jacks();
 atomic_store(&extendedThirdFx, FxKit_hasThird(parameters));
 atomic_store(&extendedFx, FxKit_hasExtension(parameters));
 for(int id=0;id<NUM_PARAMS;id++){
  int raw=id<END_OF_SOUND_PARAMETERS?kitValue(parameters,id):0;
  atomic_store(&values[id],raw);activeParameters[id]=raw;applied[id]=-1;
 }
 atomic_store(&filterEnvDirty, 0);
 atomic_store(&matrixDirty, 0);
 memset(supported,0,sizeof(supported));
 refreshCount = 0;
 for(int v=0;v<6;v++){
  atomic_store(&request[v],0);
  const int count = lxr_mac_count(v);
  for(int i=0;i<count;i++) {
   const int id = lxr_mac_parameter(v,i);
   supported[id] = 1;
   if(id<PAR_CV_DEST_1||id>PAR_CV_DEST_18)refreshIDs[refreshCount++] = id;
  }
  for(int field=0;field<LXR_LFO_CONTROL_COUNT;field++)
   supported[lxr_mac_lfo_parameter(v,field)]=1;
 }
 for(int lfo=0;lfo<6;lfo++)for(int field=0;field<LXR_LFO_CONTROL_COUNT;field++)
  refreshIDs[refreshCount++] = lxr_mac_lfo_parameter(lfo,field);
 for(int i=0;i<lxr_mac_master_count();i++){
  const int id = lxr_mac_master_parameter(i);
  supported[id] = 1;
  if (!FxKit_control(id)) refreshIDs[refreshCount++] = id;
 }
 for(int id=PAR_CV_DEST_1;id<=PAR_CV_DEST_18;id++) refreshIDs[refreshCount++] = id;
 /* Use the firmware's base/FX dispatch order on kit load. CV fields above
    byte range are applied separately, rather than truncating their indices. */
 for(int i=0;i<PAR_RACK_TAG;i++){
  int id=parameterOrder[i];
  if(id<PAR_CV_DEST_1&&supported[id]&&applied[id]<0){
   int raw=atomic_load(&values[id]);int preview=raw>liveMaximum(id)?liveMaximum(id):raw;
   apply(id,preview);applied[id]=raw;
  }
 }
 refresh();cursor=OUTPUT_DMA_SIZE;
 memset(dac1,0,sizeof(dac1));memset(dac2,0,sizeof(dac2));
}
void lxr_mac_init(void){uint8_t parameters[END_OF_SOUND_PARAMETERS];for(int i=0;i<END_OF_SOUND_PARAMETERS;i++)parameters[i]=lxr_mac_default(i);lxr_mac_load(parameters);}
int lxr_mac_direct_a_parameter(void) { return PAR_FX_DIRECT_A_MASK; }
void lxr_mac_set_legacy_output(int id, int value) {
 if (id >= PAR_AUDIO_OUT1 && id <= PAR_AUDIO_OUT6 && value >= 0 && value <= MIXER_ROUTING_FX_BUS)
  atomic_store_explicit(&values[id], value, memory_order_release);
}
void lxr_mac_set(int id,int value){
 if (id < 0 || id >= NUM_PARAMS || value < 0 || value > liveMaximum(id)) return;
 /* Rack assignments are published as complete kits, never as individual bytes. */
 if (id >= PAR_RACK_ENGINE && id < PAR_RACK_ENGINE + 6) return;
 if ((id == PAR_FX_TYPE || id == PAR_FX_B_TYPE || id == PAR_FX_C_TYPE) &&
     (value == FX_DELAY || value == FX_REVERB)) {
  for (int bus = 0; bus < 3; ++bus) {
   int other = FxKit_busId(bus, PAR_FX_TYPE);
   if (other != id && atomic_load(&values[other]) == value) return;
  }
 }
 if (FxKit_enablesParallelA(id, value)) atomic_store(&values[PAR_FX_A_PARALLEL], 1);
 atomic_store_explicit(&values[id], value, memory_order_release);
 if (duck_depth_parameter(id))
  atomic_fetch_add_explicit(&hostState()->duckRevision, 2, memory_order_release);
 if (PerformanceFxKit_control(id))
  atomic_store_explicit(&values[PAR_PERF_FX_TAG], 'P', memory_order_release);
 if (lxr_mac_matrix_slot(id) >= 0) {
  atomic_store(&values[PAR_MATRIX_TAG], 'M');
  atomic_store_explicit(&matrixDirty, 1, memory_order_release);
 } else if (id >= PAR_CV_DEST_1 && id <= PAR_CV_DEST_18) {
  atomic_store(&values[PAR_MATRIX_VALUES + id - PAR_CV_DEST_1], MATRIX_LEGACY);
  atomic_store_explicit(&matrixDirty, 1, memory_order_release);
 }
 if (FilterEnvKit_control(id)) {
  if (id >= PAR_CUTOFF_OFFSET_VALUES) atomic_store(&values[PAR_CUTOFF_OFFSET_TAG], 'C');
  else atomic_store(&values[PAR_FILTER_ENV_TAG], 'F');
  atomic_store_explicit(&filterEnvDirty, 1, memory_order_release);
 }
 if (id >= PAR_RACK_VALUES && id < PAR_FX_KIT_TAG) {
  const unsigned offset = id - PAR_RACK_VALUES;
  if (offset % 32 == TK_WAVE && atomic_load(&values[PAR_RACK_ENGINE + offset / 32]) == TKC_ENGINE + 1)
   atomic_store(&values[id - TK_WAVE + TKC_WAVE_SCHEMA_BYTE], TKC_WAVE_SCHEMA);
 }
 if (FxKit_selectsDirect(id, value) && value == MIXER_ROUTING_FX_BUS)
  atomic_fetch_or_explicit(&values[PAR_FX_DIRECT_A_MASK], 1u << (id - PAR_AUDIO_OUT1), memory_order_release);
 if (FxKit_directControl(id) || FxKit_selectsDirect(id, value)) {
  atomic_store_explicit(&values[PAR_FX_DIRECT_TAG], 'F', memory_order_release);
 } else if (FxKit_control(id)) {
  if (id >= PAR_SEND_C) atomic_store_explicit(&extendedThirdFx, 1, memory_order_release);
  atomic_store_explicit(&extendedFx, 1, memory_order_release);
 }
}
enum { LXR_HIT_METER = 0x1000u };

void lxr_mac_activity_transport(int playing)
{
    if (!LxrDaw_activityTransport(playing)) return;
    /* A queued pre-stop note can still play without rearming its LED. */
    for (unsigned voice = 0; voice < 6; ++voice)
        atomic_fetch_and_explicit(&request[voice], ~LXR_HIT_METER, memory_order_relaxed);
}

static void enqueueHit(unsigned voice, unsigned open, unsigned velocity, unsigned pitch, unsigned chromatic, unsigned fromMidi)
{
    const unsigned hit = LXR_HIT_METER | 0x100u | (open ? 0x200u : 0) | (chromatic ? 0x400u : 0) | (fromMidi ? 0x800u : 0) |
                        ((pitch & 127u) << 16) | (velocity & 127u);
    const unsigned trigger = voice == 5 && open ? 6 : voice;
    duck_trigger(trigger);
    if (voice == 5 && !open) {
        unsigned pending = atomic_load_explicit(&request[voice], memory_order_relaxed);
        while (!(pending & 0x200u) && !atomic_compare_exchange_weak_explicit(
            &request[voice], &pending, hit, memory_order_release, memory_order_relaxed)) {}
    } else {
        atomic_store_explicit(&request[voice], hit, memory_order_release);
    }
}

void lxr_mac_trigger(int voice, int openHat, int velocity)
{
    if (voice >= 0 && voice < 6) enqueueHit(voice, openHat, velocity, 60, 0, 0);
}

#ifdef FREAKIT_EURO_STANDARD
void lxr_mac_release_midi_keys(void)
{
    for (unsigned v = 0; v < 6; ++v) atomic_store(&hostState()->asbMidiKey[v], 0);
}
#endif

void lxr_mac_midi_event(const LxrMidiConfig *config, unsigned status, unsigned note, unsigned velocity)
{
#ifdef FREAKIT_EURO_STANDARD
    unsigned key = 1u + ((status & 15u) << 7) + note;
    if ((status & 0xf0u) == 0x80u || ((status & 0xf0u) == 0x90u && !velocity)) {
        for (unsigned v = 0; v < 6; ++v) {
            unsigned expected = key;
            atomic_compare_exchange_strong(&hostState()->asbMidiKey[v], &expected, 0);
        }
        return;
    }
    if ((status & 0xf0u) == 0xb0u && (note == 120 || note == 123)) {
        for (unsigned v = 0; v < 6; ++v) {
            unsigned expected = atomic_load(&hostState()->asbMidiKey[v]);
            if (expected && ((expected-1u) >> 7) == (status & 15u))
                atomic_compare_exchange_strong(&hostState()->asbMidiKey[v], &expected, 0);
        }
        return;
    }
#endif
    if ((status & 0xf0u) != 0x90u || !velocity || velocity > 127 || note > 127) return;
    BridgeHostState *state = hostState();
    uint32_t armed = atomic_load_explicit(&state->midiLearn, memory_order_relaxed);
    if (armed & 0x40000000u) {
        const uint32_t event = 0x80000000u | ((status & 15u) << 7) | note;
        atomic_compare_exchange_strong_explicit(&state->midiLearn, &armed, event,
                                                memory_order_relaxed, memory_order_relaxed);
    }
    LxrMidiHit hits[LXR_MIDI_VOICES];
    const unsigned count = lxr_midi_route(config, status, note, velocity, hits);
    for (unsigned i = 0; i < count; ++i) {
        const LxrMidiHit hit = hits[i];
#ifdef FREAKIT_EURO_STANDARD
        atomic_store(&state->asbMidiKey[hit.voice], hit.chromatic ? key : 0);
#endif
        enqueueHit(hit.voice, hit.open, hit.velocity, hit.pitch, hit.chromatic, 1);
    }
}

void lxr_mac_midi_monitor(uint32_t *output)
{
    BridgeHostState *state = hostState();
    output[0] = atomic_load_explicit(&state->midiLearn, memory_order_relaxed);
    for (unsigned i = 0; i < LXR_MIDI_VOICES; ++i)
        output[i+1] = atomic_load_explicit(&state->midiActivity[i], memory_order_relaxed);
}

void lxr_mac_arm_midi_learn(int armed)
{
    BridgeHostState *state = hostState();
    const uint32_t epoch = atomic_fetch_add_explicit(&state->midiLearnEpoch, 1, memory_order_relaxed);
    const uint32_t token = 0x40000000u | ((epoch << 11) & 0x3ffff800u);
    atomic_store_explicit(&state->midiLearn, armed ? token : 0u, memory_order_relaxed);
}

void lxr_mac_publish_midi(const LxrMidiConfig *config)
{
    BridgeHostState *state = hostState();
    uint64_t encoded[(LXR_MIDI_FOOTER_SIZE + 7) / 8] = {0};
#ifdef FREAKIT_EURO_STANDARD
    lxr_mac_release_midi_keys();
#endif
    lxr_midi_kit_encode(config, (uint8_t *)encoded);
    atomic_fetch_add(&state->midiRevision, 1);
    for (unsigned i = 0; i < sizeof(encoded) / sizeof(*encoded); ++i)
        atomic_store(&state->midiWords[i], encoded[i]);
    atomic_fetch_add(&state->midiRevision, 1);
}

void lxr_mac_input_midi(unsigned status, unsigned note, unsigned velocity)
{
    const int morph = lxr_mac_midi_morph(status, note, velocity);
    if (morph >= 0) {
        requestSceneAmount((unsigned)morph, 1);
        return;
    }
    BridgeHostState *state = hostState();
    uint64_t encoded[(LXR_MIDI_FOOTER_SIZE + 7) / 8];
    const unsigned revision = atomic_load(&state->midiRevision);
    if (revision & 1u) return;
    for (unsigned i = 0; i < sizeof(encoded) / sizeof(*encoded); ++i)
        encoded[i] = atomic_load(&state->midiWords[i]);
    if (revision != atomic_load(&state->midiRevision)) return;
    LxrMidiConfig config = lxr_midi_defaults();
    if (revision && !lxr_midi_kit_decode((const uint8_t *)encoded, LXR_MIDI_FOOTER_SIZE, &config)) return;
    lxr_mac_midi_event(&config, status, note, velocity);
}

static void refreshOne(int id){
 int raw=atomic_load_explicit(&values[id],memory_order_acquire);
 if(raw!=applied[id]){if(id<KIT_MORPH_PARAMETERS)hostState()->baseEdited=1;int preview=raw;if(preview>liveMaximum(id))preview=liveMaximum(id);apply(id,preview);applied[id]=raw;}
}
static void refresh(void){
 for(int id=PAR_RACK_ENGINE;id<PAR_FX_KIT_TAG;id++) activeParameters[id]=atomic_load(&values[id]);
 if (atomic_load_explicit(&extendedFx, memory_order_acquire)) {
  memcpy(activeParameters + PAR_RACK_TAG, "LXR1", 4);
  memcpy(activeParameters + PAR_FX_KIT_TAG, "FX01", 4);
  for (int id = PAR_SEND_A; id < PAR_FX_C_TAG; ++id)
   activeParameters[id] = atomic_load(&values[id]);
  if (atomic_load_explicit(&extendedThirdFx, memory_order_acquire)) {
   memcpy(activeParameters + PAR_FX_C_TAG, "FXC1", 4);
   for (int id = PAR_SEND_C; id < PAR_FILTER_ENV_TAG; ++id)
    activeParameters[id] = atomic_load(&values[id]);
  } else {
   memset(activeParameters + PAR_FX_C_TAG, 0, 4);
  }
 } else {
  for (int id = PAR_RACK_TAG; id < PAR_RACK_ENGINE; ++id)
   activeParameters[id] = atomic_load(&values[id]);
  memset(activeParameters + PAR_FX_KIT_TAG, 0, 4);
 }
 if (atomic_load_explicit(&filterEnvDirty, memory_order_acquire) &&
     atomic_exchange_explicit(&filterEnvDirty, 0, memory_order_acquire)) {
  if (atomic_load(&values[PAR_FILTER_ENV_TAG]) == 'F')
   memcpy(activeParameters + PAR_FILTER_ENV_TAG, "FAD1", 4);
  else
   memset(activeParameters + PAR_FILTER_ENV_TAG, 0, 4);
  for (int id = PAR_FILTER_ENV_VALUES; id < PAR_MATRIX_TAG; ++id)
   activeParameters[id] = atomic_load(&values[id]);
  if (atomic_load(&values[PAR_CUTOFF_OFFSET_TAG]) == 'C')
   memcpy(activeParameters + PAR_CUTOFF_OFFSET_TAG, "COF1", 4);
  else
   memset(activeParameters + PAR_CUTOFF_OFFSET_TAG, 0, 4);
  for (int id = PAR_CUTOFF_OFFSET_VALUES; id < PAR_PERF_FX_TAG; ++id)
   activeParameters[id] = atomic_load(&values[id]);
 }
 if (atomic_load_explicit(&matrixDirty, memory_order_acquire) &&
     atomic_exchange_explicit(&matrixDirty, 0, memory_order_acquire)) {
  if (atomic_load(&values[PAR_MATRIX_TAG]) == 'M')
   memcpy(activeParameters + PAR_MATRIX_TAG, "MOD1", 4);
  else
   memset(activeParameters + PAR_MATRIX_TAG, 0, 4);
  for (int id = PAR_MATRIX_VALUES; id < PAR_FX_DIRECT_TAG; ++id)
   activeParameters[id] = atomic_load(&values[id]);
 }
 if (atomic_load_explicit(&values[PAR_FX_DIRECT_TAG], memory_order_acquire) == 'F') {
  memcpy(activeParameters + PAR_FX_DIRECT_TAG, "FXD1", 4);
  for (int id = PAR_FX_B_MIX; id < PAR_CUTOFF_OFFSET_TAG; ++id)
   activeParameters[id] = atomic_load(&values[id]);
 } else {
  activeParameters[PAR_FX_DIRECT_TAG] = 0;
 }
 if (atomic_load_explicit(&values[PAR_PERF_FX_TAG], memory_order_acquire) == 'P') {
  memcpy(activeParameters + PAR_PERF_FX_TAG, "PFX1", 4);
  for (int id = PAR_PERF_FX_DJF; id <= PAR_PERF_FX_CRS; ++id)
   activeParameters[id] = atomic_load_explicit(&values[id], memory_order_relaxed);
 } else {
  activeParameters[PAR_PERF_FX_TAG] = 0;
 }
 if (atomic_load_explicit(&values[PAR_MASTER_FX_TAG], memory_order_acquire) == 'M') {
  memcpy(activeParameters + PAR_MASTER_FX_TAG, "MFX1", 4);
  for (int id = PAR_MASTER_FX_TYPE; id < PAR_DUCK_TAG; ++id)
   activeParameters[id] = atomic_load_explicit(&values[id], memory_order_relaxed);
 } else {
  activeParameters[PAR_MASTER_FX_TAG] = 0;
 }

 refreshDuck();
 /* Base sound and FX first; destinations last so modulation backups are valid. */
 for(unsigned i=0;i<refreshCount;i++)refreshOne(refreshIDs[i]);
}
static void playHit(unsigned voice, unsigned hit)
{
 if (!hit || ((hit & 0x400u) && !lxr_midi_chromatic_supported(rack_engine(activeParameters, voice)))) return;
 extern void lxr_host_accent(unsigned, unsigned);
 if (hit & 0x800u)
  atomic_fetch_add_explicit(&hostState()->midiActivity[voice], 1, memory_order_relaxed);
 if (mixer_muteMask & (1u << voice)) return;
 lxr_host_accent(voice, hit & 127u);
#ifdef FREAKIT_EURO_STANDARD
 if (rack_engine(activeParameters, voice) == ASB_ENGINE)
     hostState()->asbGateVoice = (hit & 0x400u) ? voice + 1u : 0;
#endif
 rack_trigger(voice, (hit & 0x200u) != 0, hit & 127u, (hit >> 16) & 127u);
 if (hit & LXR_HIT_METER) LxrDaw_activityTrigger(voice);
}

static void block(unsigned scheduled){
 refresh();
 uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
 refreshScene();
 unsigned openHat = scheduled & (1u << 6);
 for(unsigned voice=0;voice<6;voice++) {
  unsigned hit = atomic_exchange_explicit(&request[voice], 0, memory_order_acquire);
  if (voice == 5) {
   if (openHat) continue;
   openHat = hit & 0x200u;
  }
  playHit(voice, hit);
 }

 /* Match the panel trigger queue: 1–6 address the rack slots in order,
    and trigger 7 uses the same slot as trigger 6 with the open flag. */
 for(unsigned bits = scheduled & 127u; bits; bits &= bits - 1) {
  const unsigned trigger = __builtin_ctz(bits);
  duck_trigger(trigger);
  if (trigger == 5 && openHat) continue;
  playHit(trigger < 6 ? trigger : 5, LXR_HIT_METER | (trigger == 6 ? 0x200u : 0) | (60u << 16) | 127u);
 }
 mixer_calcNextSampleBlock(dac1,dac2);
#ifdef FREAKIT_EURO_STANDARD
 // Trigger setup happens inside the mixer. Latch or release that note at the
 // block boundary, including a Note On and Note Off received in one block.
 if (hostState()->asbGateVoice) {
     unsigned v = hostState()->asbGateVoice - 1u;
     simple_bass_gate(v, 1);
     if (!atomic_load(&hostState()->asbMidiKey[v])) {
         simple_bass_gate(v, 0);
         hostState()->asbGateVoice = 0;
     }
 }
#endif
 LxrDaw_renderSt1(dac2);
 const uint64_t end = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
 const uint64_t elapsed = end - start;
 if (elapsed >= (uint64_t)(1000000000.0 * OUTPUT_DMA_SIZE / REAL_FS))
  atomic_store_explicit(&hostState()->lastOverloadNs, end, memory_order_relaxed);
 timingSum += elapsed;
 if (++timingBlocks == 128) {
  atomic_store(&measuredTicks, timingSum / timingBlocks);
  timingSum = 0; timingBlocks = 0;
 }
}
void lxr_mac_render(float *left,float *right,unsigned count){
 lxr_mac_render_clocked(left, right, count, NULL, NULL);
}

void lxr_mac_render_clocked(float *left, float *right, unsigned count, LxrMacTriggerClock clock, void *context){
 BridgeHostState *state = hostState();
 const uint64_t origin = state->standaloneSamples;
 const float *effects = LxrDaw_currentSt1();
 for(unsigned i=0;i<count;i++){
  if (cursor == OUTPUT_DMA_SIZE) {
   block(clock ? clock(context, origin + i) : 0);
   cursor = 0;
   effects = LxrDaw_currentSt1();
  }
  float pairs[4] = { dac2[cursor*2]/32768.f, dac2[cursor*2+1]/32768.f,
                     dac1[cursor*2]/32768.f, dac1[cursor*2+1]/32768.f };
  if (effects) memcpy(pairs, effects + cursor*2, 2*sizeof(float));
  left[i]=.5f*(pairs[0]+pairs[2]);
  right[i]=.5f*(pairs[1]+pairs[3]);
  cursor++;
 }
 if (clock) state->standaloneSamples = origin + count;
}

void lxr_mac_render_jacks(float *output,unsigned count){
 const float *effects = LxrDaw_currentSt1();
 for(unsigned i=0;i<count;i++){
  if (cursor == OUTPUT_DMA_SIZE) { block(0); cursor = 0; effects = LxrDaw_currentSt1(); }
  /* Firmware routes St1 into its second DMA argument, St2 into the first. */
  output[i*4]=dac2[cursor*2]/32768.f;
  output[i*4+1]=dac2[cursor*2+1]/32768.f;
  output[i*4+2]=dac1[cursor*2]/32768.f;
  output[i*4+3]=dac1[cursor*2+1]/32768.f;
  if (effects) memcpy(&output[i*4], effects + cursor*2, 2*sizeof(float));
  cursor++;
 }
}

unsigned lxr_mac_render_daw_frame(float *frame){
 if (cursor == OUTPUT_DMA_SIZE) { block(0); cursor = 0; }
 return LxrDaw_readFrame(frame, dac2, dac1, cursor++);
}

#include "FirmwareGlobals.inc"
int lxr_mac_globals_count(void){return NUM_PARAMS-PAR_BEGINNING_OF_GLOBALS;}
void lxr_mac_globals_defaults(uint8_t *output){
 uint8_t globals[NUM_PARAMS]={0};native_default_globals(globals);
 memcpy(output,globals+PAR_BEGINNING_OF_GLOBALS,NUM_PARAMS-PAR_BEGINNING_OF_GLOBALS);
}

/* The host calls this with the audio engine stopped, just after a kit load. */
void lxr_mac_globals_load(const uint8_t *input,int count){
 int n=NUM_PARAMS-PAR_BEGINNING_OF_GLOBALS;if(count<n)n=count;
 if(n>0)memcpy(activeParameters+PAR_BEGINNING_OF_GLOBALS,input,n);
}
