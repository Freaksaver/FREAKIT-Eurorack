#pragma once
#include <stdint.h>

enum TechnoKickParameter {
    TK_TUNE, TK_WAVE, TK_DEPTH, TK_SWEEP, TK_PITCH_CURVE, TK_DIRECTION,
    TK_DECAY, TK_AMP_CURVE, TK_RELEASE,
    TK_ATTACK, TK_ATTACK_TYPE, TK_ATTACK_TUNE, TK_BODY,
    TK_DRIVE, TK_DRIVE_TYPE, TK_DRIVE_MIX, TK_LOW_CUT, TK_HIGH_CUT,
    TK_LOW_CUT_POST, TK_SYMMETRIC, TK_SATURATION, TK_CLIP,
    TK_CLIP_MODE, TK_POST_COMP, TK_WET_BOOST, TK_WET_GAIN,
    TK_TRANSIENT, TK_FAT,
    TK_PARAM_COUNT,
    TK_CUTOFF = TK_PARAM_COUNT, TK_RESONANCE, TK_FILTER,
    TK_VOLUME, TK_PAN, TK_OUTPUT, TK_CONTROL_COUNT
};
/* Engine ID 6 is reserved so existing LXR1 engine IDs keep their meaning. */
enum { TK_RESERVED_ENGINE = 6, TKL_ENGINE = 8, TKC_ENGINE = 9, TKC_PARAM_COUNT = TK_TRANSIENT + 1 };

#ifdef FREAKIT_EURO_STANDARD
// ASB slot 27 was unused. Zero preserves the original octave in old kits.
// Descriptors from 100 up are display IDs only.
enum { ASB_ENGINE = 12, ASB_OCTAVE = 27, ASB_SUSTAIN = 17, ASB_SUB = 18, ASB_SUB_CENTER = 64, ASB_ATTACK_DISPLAY = 100, ASB_BEND_DISPLAY,
       ASB_TIME_DISPLAY, ASB_CURVE_DISPLAY, ASB_SUB_DISPLAY, ASB_OCTAVE_DISPLAY, ASB_SUSTAIN_DISPLAY };
static inline unsigned asb_display_index(unsigned index) {
    switch (index) {
    case ASB_SUSTAIN: return ASB_SUSTAIN_DISPLAY;
    case ASB_OCTAVE: return ASB_OCTAVE_DISPLAY;
    case TK_ATTACK: return ASB_ATTACK_DISPLAY;
    case ASB_SUB: return ASB_SUB_DISPLAY;
    case TK_DEPTH: return ASB_BEND_DISPLAY;
    case TK_SWEEP: return ASB_TIME_DISPLAY;
    case TK_PITCH_CURVE: return ASB_CURVE_DISPLAY;
    default: return index;
    }
}
#endif

enum TechnoKickWaveform { TK_SINE, TK_SAW, TK_SQUARE };
/* Old Core kits can have an unused nonzero waveform byte from Techno Kick LXR. */
enum { TKC_WAVE_SCHEMA_BYTE = 29, TKC_WAVE_SCHEMA = 0xA8 };

static inline int techno_kick_is_engine(unsigned engine) {
#ifndef LXR_NO_LEGACY_KICK
    if (engine == TKL_ENGINE) return 1;
#endif
#ifdef FREAKIT_EURO_STANDARD
    if (engine == ASB_ENGINE) return 1;
#endif
    return engine == TKC_ENGINE;
}

static inline unsigned techno_kick_parameter_count(unsigned engine) {
    return engine == TKC_ENGINE ? (unsigned)TKC_PARAM_COUNT : (unsigned)TK_PARAM_COUNT;
}

static inline int techno_kick_core_has_click_settings(unsigned index) {
    return index == TK_ATTACK_TYPE || index == TK_ATTACK_TUNE || index == TK_TRANSIENT;
}

static inline int techno_kick_has_parameter(unsigned engine, unsigned index) {
#ifndef LXR_NO_LEGACY_KICK
    if (engine == TKL_ENGINE) return index < TK_PARAM_COUNT;
#endif
#ifdef FREAKIT_EURO_STANDARD
    if (engine == ASB_ENGINE)
        return (index <= TK_ATTACK && index != TK_AMP_CURVE) || index == ASB_SUB ||
               index == ASB_SUSTAIN || index == ASB_OCTAVE;
#endif
    const unsigned core = (1u << TK_TUNE) | (1u << TK_WAVE) | (1u << TK_DEPTH) | (1u << TK_SWEEP) | (1u << TK_PITCH_CURVE)
                        | (1u << TK_DECAY) | (1u << TK_AMP_CURVE) | (1u << TK_ATTACK);
    return engine == TKC_ENGINE && index < TKC_PARAM_COUNT &&
        (((core >> index) & 1u) || techno_kick_core_has_click_settings(index));
}

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *label;
    uint8_t section, maximum, initial;
    float low, center, high;
    const char *unit;
    uint8_t minimum;
} TechnoKickControl;

#ifdef FREAKIT_EURO_STANDARD
int rack_techno_display_index(const uint8_t *kit, unsigned id);
#endif
const TechnoKickControl *techno_kick_control(unsigned index);
const char *techno_kick_option(unsigned index, unsigned value);
float techno_kick_value(unsigned index, unsigned value);
uint8_t techno_kick_edit_value(unsigned index, unsigned storedValue);
void techno_kick_prepare(double rate);
void techno_kick_reset_lxr(unsigned channel, double rate);
void techno_kick_trigger_lxr(unsigned channel, const uint8_t *bytes, double velocity);
void techno_kick_render_lxr(unsigned channel, float *samples, unsigned frames, double pitchRatio);

#ifdef __cplusplus
}
#endif
