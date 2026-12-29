#ifndef LXR_MAC_BRIDGE_H
#define LXR_MAC_BRIDGE_H
#include <stdint.h>
int lxr_stock_init_size(void);
uint8_t getModTargetGapIndex(uint8_t target);
uint8_t getModTargetIdxFromGapIdx(uint8_t voice, uint8_t gap);
const uint8_t *lxr_stock_init_kit(void);
#include "Soundengine/DSPAudio/AvSample.h"
void av_sample_host_refresh(const uint8_t *kit);
#include "MidiRouting.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include "Performance/Scenes.h"
void MasterFxKit_materialize(uint8_t *kit);
float Delay_panelMs(unsigned ping, unsigned time, unsigned range);
unsigned Delay_panelPosition(unsigned ping, unsigned time, unsigned range);
unsigned FxKit_typeMask(const uint8_t *kit, unsigned id);
unsigned FxKit_outputMask(const uint8_t *kit, unsigned id);
int FxKit_delayBus(const uint8_t *kit, unsigned id);
int FxKit_stockStereo(const uint8_t *kit, unsigned count);
const char *FxKit_initEmpty(uint8_t *kit);
void FxKit_initDefaults(uint8_t *kit);
int FxKit_assign(uint8_t *kit, unsigned id, unsigned type);
#include "Performance/DuckKit.h"
#include "Performance/Ducking.h"
int lxr_mac_duck_depth_parameter(int target);
void lxr_mac_publish_duck(const uint8_t *kit);
#include "Performance/OutputFx.h"
#include "Performance/Randomizer.h"
#include "Preset/ComponentPreset.h"
#include "Preset/SdName.h"
void lxr_mac_scene_publish(const LxrScene *scene);
void lxr_mac_scene_select(const LxrScene *scene);
// One target slot, one performance amount and the legacy DSP parameters.
enum { LXR_KIT_MORPH_BYTES = 258 };
int lxr_mac_kit_morph_global_offset(void);
int lxr_mac_preview_sound(const uint8_t *packet, unsigned size);
void lxr_mac_kit_morph(const uint8_t *document);
void lxr_mac_scene_amount(unsigned permille);
unsigned lxr_mac_scene_requested_amount(void);
void lxr_mac_scene_render_amount(unsigned permille);
void lxr_mac_scene_preview(int enabled);
int lxr_mac_midi_morph(unsigned status, unsigned cc, unsigned value);
uint32_t lxr_mac_scene_override_generation(void);
void lxr_mac_scene_clear_overrides(void);
int lxr_mac_scene_override(unsigned id, unsigned module, unsigned value, uint32_t generation);
int lxr_mac_scene_override_value(unsigned id, unsigned module, uint32_t generation);
unsigned lxr_mac_effective_mutes(unsigned mutes, unsigned solos);
void lxr_mac_mutes(unsigned mask);
typedef struct LxrMacInstance LxrMacInstance;
LxrMacInstance *lxr_mac_instance_create(void);
void lxr_mac_instance_destroy(LxrMacInstance *instance);
/* Bind only for a synchronous call. One audio consumer owns an instance. */
LxrMacInstance *lxr_mac_instance_bind(LxrMacInstance *instance);
void lxr_mac_init(void);
void lxr_mac_cpu_reference(void);
double lxr_mac_cpu_ratio(void);
int lxr_mac_cpu_warning(void);
double lxr_mac_sample_rate(void);
int lxr_mac_stock_count(void);
int lxr_mac_cutoff_offset_parameter(int channel);
int lxr_mac_filter_env_parameter(int channel, int field);
int lxr_mac_is_filter_env(int id);
int lxr_mac_filter_env_offset(int id);
void lxr_mac_set_kit_filter_env(uint8_t *kit, unsigned id, uint8_t value);
int lxr_mac_kit_return_offset(const uint8_t *kit);
int lxr_mac_performance_fx_parameter(int index);
int lxr_mac_master_fx_parameter(int slot);
/* Desktop slot marker. The amount belongs to the existing global Sample Rate parameter. */
enum { LXR_MASTER_SAMPLE_RATE_REDUCER = 5 };
void lxr_mac_set_kit_master_fx_type(uint8_t *kit, unsigned slot, unsigned type);
void lxr_mac_strip_desktop_master_fx(uint8_t *kit, unsigned count);
int lxr_mac_is_performance_fx(int id);
int lxr_mac_has_performance_fx(const uint8_t *kit);
void lxr_mac_set_kit_performance_fx(uint8_t *kit, unsigned id, uint8_t value);
int lxr_mac_matrix_parameter(int slot);
int lxr_mac_matrix_slot(int id);
int lxr_mac_matrix_code(const uint8_t *kit, int slot);
void lxr_mac_set_kit_matrix(uint8_t *kit, int slot, unsigned code);
enum { LXR_RETURN_PAN_CENTER = 63, LXR_RETURN_CONTROLS = 12 };
#define LXR_RETURN_KIT_TAG "FXR1"
void lxr_mac_publish_fx_returns(const uint8_t *values);
void lxr_mac_fx_audition(unsigned mutes, unsigned solos, unsigned voiceSolos);
int lxr_mac_output_parameter(int channel);
int lxr_mac_is_direct_output(int value, int bus);
int lxr_mac_direct_a_parameter(void);
void lxr_mac_set_legacy_output(int id, int value);
int lxr_mac_set_direct_output(uint8_t *kit, int id, uint8_t value);
int lxr_mac_send_parameter(int bus, int channel);
int lxr_mac_fx_control_id(int bus, int type, int index);
const char *lxr_mac_fx_control_label(int type, int index);
const char *lxr_mac_fx_module_id(int type);
int lxr_mac_fx_module_version(int type);
typedef enum {
    LXR_FX_TYPE, LXR_FX_OUTPUT, LXR_FX_RETURN, LXR_FX_MIX, LXR_FX_BYPASS
} LxrFxControl;
int lxr_mac_fx_header(int bus, LxrFxControl control);
unsigned lxr_mac_kit_storage_size(const uint8_t *kit);
void lxr_mac_validate_kit(uint8_t *kit, unsigned count);
int lxr_mac_has_dual_fx(const uint8_t *kit);
int lxr_mac_has_cutoff_offset(const uint8_t *kit);
void lxr_mac_fill_fx_defaults(uint8_t *kit);
int lxr_mac_is_fx_control(int parameter);
void lxr_mac_set_kit_fx(uint8_t *kit, unsigned parameter, uint8_t value);
int lxr_mac_rack_parameter(unsigned channel,unsigned engine,unsigned index);
int lxr_mac_rack_engine(const uint8_t *kit,unsigned channel);
void lxr_mac_assign(uint8_t *kit,unsigned channel,unsigned engine);
/* Interleaved L1/R1/L2/R2. Shares the single audio consumer with stereo render. */
void lxr_mac_render_jacks(float *output,unsigned count);
int lxr_mac_kit_count(void);
int lxr_mac_globals_count(void);
void lxr_mac_globals_defaults(uint8_t *output);
void lxr_mac_globals_load(const uint8_t *input,int count);
int lxr_mac_get(int parameter);
void lxr_mac_publish_kit(const uint8_t *parameters);
void lxr_mac_publish_master_fx(const uint8_t *kit);
void lxr_mac_load(const uint8_t *parameters);
int lxr_mac_master_count(void);
int lxr_mac_master_parameter(int index);
const char *lxr_mac_master_label(int index);
int lxr_mac_count(int voice);
int lxr_mac_parameter(int voice,int index);
const char *lxr_mac_label(int voice,int index);
int lxr_mac_section(int voice,int index);
typedef enum {
    LXR_LFO_FREQUENCY, LXR_LFO_WAVEFORM, LXR_LFO_PHASE_OFFSET, LXR_LFO_RETRIGGER,
    LXR_LFO_CONTROL_COUNT
} LxrLFOControl;
int lxr_mac_lfo_parameter(int lfo, LxrLFOControl control);
const char *lxr_mac_lfo_label(LxrLFOControl control);
typedef enum { LXR_SCENE_LFO_AMOUNT, LXR_SCENE_VELOCITY_AMOUNT } LxrSceneAmountControl;
int lxr_mac_scene_amount_parameter(int channel, LxrSceneAmountControl control);
int lxr_mac_max(int parameter);
const char *lxr_mac_option(int parameter,int value);
int lxr_mac_default(int parameter);
int lxr_mac_destination(int value);
int lxr_mac_destination_index(int raw);
int lxr_mac_preview_fx(const uint8_t *packet, unsigned size);
void lxr_mac_set(int parameter,int value);
/* Seven words: captured Note On (valid bit, zero-based channel, note), then one trigger counter per voice. */
enum { LXR_MIDI_MONITOR_WORDS = 1 + LXR_MIDI_VOICES };
void lxr_mac_midi_monitor(uint32_t *output);
void lxr_mac_arm_midi_learn(int armed);
void lxr_mac_midi_event(const LxrMidiConfig *config, unsigned status, unsigned note, unsigned velocity);
#ifdef FREAKIT_EURO_STANDARD
void lxr_mac_release_midi_keys(void);
#endif
void lxr_mac_publish_midi(const LxrMidiConfig *config);
void lxr_mac_input_midi(unsigned status, unsigned note, unsigned velocity);
void lxr_mac_trigger(int voice,int openHat,int velocity);
void lxr_mac_render(float *left,float *right,unsigned count);
typedef unsigned (*LxrMacTriggerClock)(void *context, uint64_t sample);
void lxr_mac_render_clocked(float *left, float *right, unsigned count, LxrMacTriggerClock clock, void *context);
enum { LXR_DAW_BUSES = 10 };
/* One four-bit destination per voice or FX return. Zero keeps the source in Main. */
void lxr_mac_daw_routing(uint64_t routes, int hardware, unsigned active);
unsigned lxr_mac_render_daw_frame(float *frame);
float lxr_mac_voice_activity(unsigned voice);
void lxr_mac_clear_voice_activity(unsigned mask);
void lxr_mac_reset_voice_activity(void);
void lxr_mac_activity_transport(int playing);
#endif
