#include "Performance/Playback.h"
/* GPL-3.0-only. Custom Eurorack channel engine dispatch. */
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/AvSample.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include "Soundengine/DSPAudio/RackInstances.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/DSPAudio/TechnoKickCore.h"
#include "Soundengine/MIDI/MidiNoteNumbers.h"
#include "Soundengine/MIDI/MidiParser.h"
#include <math.h>
#include "Soundengine/MIDI/valueShaper.h"
#include "menu/menu.h"
#include "menu/CcNr2Text.h"
#include <string.h>
#include "Preset/InitKit.h"
#include "Soundengine/FxBus.h"
#include "Soundengine/DSPAudio/mixer.h"
#if LXR_CPU_PROFILE && FREAKIT_SAFE == 3
#include "Soundengine/Soundengine.h"
#endif

typedef union { DrumVoice drum; SnareVoice snare; CymbalVoice cymbal; HiHatVoice hat;
    struct { ResonantFilter filter; AcpStorage synth; } clap;
} VoiceState;
/* The firmware matrix and MIDI parser address physical channels. Bind their
   converted control values to each instance without sharing oscillator phases,
   envelope progression, filter integrators or sample cursors. */
typedef struct {
    OscInfo *osc;
    ResonantFilter *filter;
    uint8_t *filterType, *pan, *volumeMod;
    float *volume, *pwm;
    SlopeEg2 *amp;
    Distortion *drive;
    TransientGenerator *transient;
} ChannelControls;

#define CONTROLS(v) { &(v).osc, &(v).filter, &(v).filterType, &(v).pan, &(v).volumeMod, \
    &(v).vol, &(v).pwm, &(v).oscVolEg, &(v).distortion, &(v).transGen }

typedef struct {
    float level, step;
    uint16_t remaining, decay;
} FilterEnvelope;

typedef struct {
    VoiceState state;
    ChannelControls controls;
    uint16_t ids[32];
    uint8_t selection;
    uint8_t technoNote;
    uint8_t previous[32];
    uint32_t coreTrigger;
} RackSlot;

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    RackSlot v_slots[6];
    ChannelControls v_physical[6];
    FilterEnvelope v_envelopes[6];
    uint8_t v_envelopesConfigured;
    unsigned v_filterHits;
} RackHostState;
LXR_HOST_STATE(RackHostState, Rack, {0})
#define slots (hostState()->v_slots)
#define physical (hostState()->v_physical)
#define envelopes (hostState()->v_envelopes)
#define envelopesConfigured (hostState()->v_envelopesConfigured)
#define filterHits (hostState()->v_filterHits)
#else
static RackSlot slots[6];
static FilterEnvelope envelopes[6];
static uint8_t envelopesConfigured;
static unsigned filterHits;
static const ChannelControls physical[6] = {
    CONTROLS(voiceArray[0]), CONTROLS(voiceArray[1]), CONTROLS(voiceArray[2]),
    CONTROLS(snareVoice), CONTROLS(cymbalVoice), CONTROLS(hatVoice)
};
#endif

void rack_reset(void) {
#ifdef LXR_HOST_INSTANCES
    const ChannelControls channels[6] = {
        CONTROLS(voiceArray[0]), CONTROLS(voiceArray[1]), CONTROLS(voiceArray[2]),
        CONTROLS(snareVoice), CONTROLS(cymbalVoice), CONTROLS(hatVoice)
    };
    memcpy(physical, channels, sizeof(channels));
#endif
    memset(slots, 0, sizeof(slots));
    memset(envelopes, 0, sizeof(envelopes));
    envelopesConfigured = 0;
    filterHits = 0;
#ifndef LXR_NO_LEGACY_KICK
    techno_kick_prepare(REAL_FS);
#endif
}

static const RackInstrument instruments[] = {
    [0] = {"lxr.instrument.bd", "BD", "BD"},
    [1] = {"lxr.instrument.drum2", "Drum 2", "Dr2"},
    [2] = {"lxr.instrument.drum3", "Drum 3", "Dr3"},
    [3] = {"lxr.instrument.snare", "Snare", "Snr"},
    [4] = {"lxr.instrument.cymbal", "Cymbal", "Cym"},
    [5] = {"lxr.instrument.hihat", "Hi-Hat", "Hat"},
    [MH_ENGINE] = {"lxr.instrument.modular-hihat", "AV Hi-Hat", "AHH"},
#ifndef LXR_NO_LEGACY_KICK
    [TKL_ENGINE] = {"lxr.instrument.techno-kick-lxr", "TECHNO KICK LXR", "N/A"},
#endif
#ifdef FREAKIT_EURO_STANDARD
    [TKC_ENGINE] = {"lxr.instrument.techno-kick-core", "AV Kick", "AKK"},
#else
    [TKC_ENGINE] = {"lxr.instrument.techno-kick-core", "AV Kick", "ATK"},
#endif
    [ACP_ENGINE] = {"lxr.instrument.av-clap-snare", "AV Clap&Snare", "ACP"},
#ifdef FREAKIT_EURO_STANDARD
    [ASB_ENGINE] = {"lxr.instrument.av-simple-bass", "AV Simple Bass", "ASB"},
#endif
    [ASP_ENGINE] = {"lxr.instrument.av-sample", "AV Sample", "ASP"},
};

const RackInstrument *rack_instrument(unsigned engine) {
    if (engine >= sizeof(instruments) / sizeof(*instruments) || !instruments[engine].id) return NULL;
    return &instruments[engine];
}

uint8_t rack_engine(const uint8_t *kit, unsigned channel) {
    if (channel >= 6 || memcmp(kit + PAR_RACK_TAG, "LXR1", 4)) return channel;
    unsigned id = kit[PAR_RACK_ENGINE + channel];
#ifdef LXR_NO_LEGACY_KICK
    // Keep retired assignments identifiable until the user chooses a replacement.
    if (id == TKL_ENGINE + 1) return TKL_ENGINE;
#endif
    return id && rack_instrument(id - 1) ? id - 1 : channel;
}

int rack_flexible_layout(void)
{
#ifdef FREAKIT_OPT2
    return 1;
#else
    return 0;
#endif
}

unsigned rack_choice(const uint8_t *kit, unsigned channel)
{
    const unsigned engine = rack_engine(kit, channel);
#ifdef FREAKIT_SAFE5
    if ((rack_flexible_layout() || channel == 3) && engine == ACP_ENGINE &&
        kit[PAR_RACK_VALUES + 32*channel + ACP_SNARE_MIX] == 0) return RACK_CHOICE_CLAP4;
#endif
    return engine;
}

/* Only the panel moves. ACP IDs and synthesis sections still identify the
   preset keys and which layer owns a control. Shared timing uses AEG 1/3/4. */
int rack_acp_panel_position(unsigned index)
{
#ifdef FREAKIT_EURO_STANDARD
    static const int8_t position[ACP_COUNT] = {
        [ACP_SNARE_MIX] = -1,
        [ACP_CLAP_PITCH] = 0, [ACP_CLAP_SPACING] = 1, [ACP_ACCENT] = 2, [ACP_CLAP_TONE] = 3,
        [ACP_SNARE_BODY] = 0, [ACP_BODY_PITCH] = 1, [ACP_HEAD_SHAPE] = 2,
        [ACP_DECAY_TIME] = 4, [ACP_CLAP_ROOM] = 5, [ACP_GATE_TIME] = 6, [ACP_GATE_AMOUNT] = 7,
        [ACP_NOISE_PITCH] = 8, [ACP_WIRES] = 9, [ACP_SNARE_SNAP] = 10, [ACP_SNARE_TONE] = 11
    };
    if (index < ACP_COUNT) return position[index];
#else
    (void)index;
#endif
    return -1;
}

/* Keep the complete shared preset on disk, including the inactive layer.
   The split instruments expose shared timing plus their own synthesis. */
int rack_acp_control_active(const uint8_t *kit, unsigned channel, unsigned index)
{
    if (channel >= 6 || index >= ACP_COUNT) return 0;
#ifdef FREAKIT_SAFE
    if (index == ACP_SNARE_MIX) return 0;
#endif
#ifdef FREAKIT_EURO_STANDARD
    const unsigned section = acp_control(index)->section;
    if (!section) return 1;
    const int clap = kit[PAR_RACK_VALUES + channel * 32 + ACP_SNARE_MIX] == 0;
    return clap ? section == 1 : section >= 2;
#else
    (void)kit;
    return 1;
#endif
}

static const uint8_t controlCount[6] = {27, 27, 27, 26, 27, 27};
static const uint8_t controlKey[6][32] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26},
    {0, 1, 27, 28, 2, 3, 4, 5, 29, 6, 7, 8, 9, 10, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26},
    {0, 1, 2, 3, 4, 5, 29, 6, 10, 30, 31, 32, 33, 34, 35, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26},
    {0, 1, 2, 3, 4, 36, 6, 10, 30, 31, 32, 33, 34, 35, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 37},
};
static const uint16_t nativeID[6][38] = {
    {
        [0] = PAR_COARSE1,
        [1] = PAR_FINE1,
        [2] = PAR_OSC_WAVE_DRUM1,
        [3] = PAR_PWM_1,
        [4] = PAR_VELOA1,
        [5] = PAR_VELOD1,
        [6] = PAR_VOL_SLOPE1,
        [7] = PAR_MOD_EG1,
        [8] = PAR_PITCH_SLOPE1,
        [9] = PAR_MODAMNT1,
        [10] = PAR_VOLUME_MOD_ON_OFF1,
        [11] = PAR_FMAMNT1,
        [12] = PAR_FM_FREQ1,
        [13] = PAR_MOD_WAVE_DRUM1,
        [14] = PAR_MIX_MOD_1,
        [15] = PAR_TRANS1_WAVE,
        [16] = PAR_TRANS1_VOL,
        [17] = PAR_TRANS1_FREQ,
        [18] = PAR_FILTER_FREQ_1,
        [19] = PAR_RESO_1,
        [20] = PAR_FILTER_TYPE_1,
        [21] = PAR_FILTER_DRIVE_1,
        [22] = PAR_VOL1,
        [23] = PAR_PAN1,
        [24] = PAR_VOICE_DECIMATION1,
        [25] = PAR_DRIVE1,
        [26] = PAR_AUDIO_OUT1,
    },
    {
        [0] = PAR_COARSE2,
        [1] = PAR_FINE2,
        [2] = PAR_OSC_WAVE_DRUM2,
        [3] = PAR_PWM_2,
        [4] = PAR_VELOA2,
        [5] = PAR_VELOD2,
        [6] = PAR_VOL_SLOPE2,
        [7] = PAR_MOD_EG2,
        [8] = PAR_PITCH_SLOPE2,
        [9] = PAR_MODAMNT2,
        [10] = PAR_VOLUME_MOD_ON_OFF2,
        [11] = PAR_FMAMNT2,
        [12] = PAR_FM_FREQ2,
        [13] = PAR_MOD_WAVE_DRUM2,
        [14] = PAR_MIX_MOD_2,
        [15] = PAR_TRANS2_WAVE,
        [16] = PAR_TRANS2_VOL,
        [17] = PAR_TRANS2_FREQ,
        [18] = PAR_FILTER_FREQ_2,
        [19] = PAR_RESO_2,
        [20] = PAR_FILTER_TYPE_2,
        [21] = PAR_FILTER_DRIVE_2,
        [22] = PAR_VOL2,
        [23] = PAR_PAN2,
        [24] = PAR_VOICE_DECIMATION2,
        [25] = PAR_DRIVE2,
        [26] = PAR_AUDIO_OUT2,
    },
    {
        [0] = PAR_COARSE3,
        [1] = PAR_FINE3,
        [2] = PAR_OSC_WAVE_DRUM3,
        [3] = PAR_PWM_3,
        [4] = PAR_VELOA3,
        [5] = PAR_VELOD3,
        [6] = PAR_VOL_SLOPE3,
        [7] = PAR_MOD_EG3,
        [8] = PAR_PITCH_SLOPE3,
        [9] = PAR_MODAMNT3,
        [10] = PAR_VOLUME_MOD_ON_OFF3,
        [11] = PAR_FMAMNT3,
        [12] = PAR_FM_FREQ3,
        [13] = PAR_MOD_WAVE_DRUM3,
        [14] = PAR_MIX_MOD_3,
        [15] = PAR_TRANS3_WAVE,
        [16] = PAR_TRANS3_VOL,
        [17] = PAR_TRANS3_FREQ,
        [18] = PAR_FILTER_FREQ_3,
        [19] = PAR_RESO_3,
        [20] = PAR_FILTER_TYPE_3,
        [21] = PAR_FILTER_DRIVE_3,
        [22] = PAR_VOL3,
        [23] = PAR_PAN3,
        [24] = PAR_VOICE_DECIMATION3,
        [25] = PAR_DRIVE3,
        [26] = PAR_AUDIO_OUT3,
    },
    {
        [0] = PAR_COARSE4,
        [1] = PAR_FINE4,
        [27] = PAR_NOISE_FREQ1,
        [28] = PAR_MIX1,
        [2] = PAR_OSC_WAVE_SNARE,
        [3] = PAR_PWM_4,
        [4] = PAR_VELOA4,
        [5] = PAR_VELOD4,
        [29] = PAR_REPEAT4,
        [6] = PAR_VOL_SLOPE4,
        [7] = PAR_MOD_EG4,
        [8] = PAR_PITCH_SLOPE4,
        [9] = PAR_MODAMNT4,
        [10] = PAR_VOLUME_MOD_ON_OFF4,
        [15] = PAR_TRANS4_WAVE,
        [16] = PAR_TRANS4_VOL,
        [17] = PAR_TRANS4_FREQ,
        [18] = PAR_FILTER_FREQ_4,
        [19] = PAR_RESO_4,
        [20] = PAR_FILTER_TYPE_4,
        [21] = PAR_FILTER_DRIVE_4,
        [22] = PAR_VOL4,
        [23] = PAR_PAN4,
        [24] = PAR_VOICE_DECIMATION4,
        [25] = PAR_SNARE_DISTORTION,
        [26] = PAR_AUDIO_OUT4,
    },
    {
        [0] = PAR_COARSE5,
        [1] = PAR_FINE5,
        [2] = PAR_WAVE1_CYM,
        [3] = PAR_PWM_5,
        [4] = PAR_VELOA5,
        [5] = PAR_VELOD5,
        [29] = PAR_REPEAT5,
        [6] = PAR_VOL_SLOPE5,
        [10] = PAR_VOLUME_MOD_ON_OFF5,
        [30] = PAR_MOD_OSC_F1_CYM,
        [31] = PAR_MOD_OSC_F2_CYM,
        [32] = PAR_MOD_OSC_GAIN1_CYM,
        [33] = PAR_MOD_OSC_GAIN2_CYM,
        [34] = PAR_WAVE2_CYM,
        [35] = PAR_WAVE3_CYM,
        [15] = PAR_TRANS5_WAVE,
        [16] = PAR_TRANS5_VOL,
        [17] = PAR_TRANS5_FREQ,
        [18] = PAR_FILTER_FREQ_5,
        [19] = PAR_RESO_5,
        [20] = PAR_FILTER_TYPE_5,
        [21] = PAR_FILTER_DRIVE_5,
        [22] = PAR_VOL5,
        [23] = PAR_PAN5,
        [24] = PAR_VOICE_DECIMATION5,
        [25] = PAR_CYMBAL_DISTORTION,
        [26] = PAR_AUDIO_OUT5,
    },
    {
        [0] = PAR_COARSE6,
        [1] = PAR_FINE6,
        [2] = PAR_WAVE1_HH,
        [3] = PAR_PWM_6,
        [4] = PAR_VELOA6,
        [36] = PAR_VELOD6_CLOSED,
        [6] = PAR_VOL_SLOPE6,
        [10] = PAR_VOLUME_MOD_ON_OFF6,
        [30] = PAR_MOD_OSC_F1,
        [31] = PAR_MOD_OSC_F2,
        [32] = PAR_MOD_OSC_GAIN1,
        [33] = PAR_MOD_OSC_GAIN2,
        [34] = PAR_WAVE2_HH,
        [35] = PAR_WAVE3_HH,
        [15] = PAR_TRANS6_WAVE,
        [16] = PAR_TRANS6_VOL,
        [17] = PAR_TRANS6_FREQ,
        [18] = PAR_FILTER_FREQ_6,
        [19] = PAR_RESO_6,
        [20] = PAR_FILTER_TYPE_6,
        [21] = PAR_FILTER_DRIVE_6,
        [22] = PAR_VOL6,
        [23] = PAR_PAN6,
        [24] = PAR_VOICE_DECIMATION6,
        [25] = PAR_HAT_DISTORTION,
        [26] = PAR_AUDIO_OUT6,
        [37] = PAR_VELOD6_OPEN,
    },
};

/* LXR1 byte 30 was unused by all engines. Zero keeps existing custom kits dry. */
enum { RACK_MIXER_DRIVE_BYTE = 30 };
_Static_assert((int)TK_PARAM_COUNT <= (int)TKC_WAVE_SCHEMA_BYTE &&
               (int)MH_PARAM_COUNT <= (int)TKC_WAVE_SCHEMA_BYTE &&
               (int)TKC_WAVE_SCHEMA_BYTE < (int)RACK_MIXER_DRIVE_BYTE &&
               (int)RACK_MIXER_DRIVE_BYTE < (int)MH_OPEN_DECAY && MH_OPEN_DECAY < 32,
               "Waveform marker and Mixer Drive must not overlap instrument parameters");

int rack_mixer_drive_parameter(unsigned channel, unsigned engine) {
    if (channel >= 6) return -1;
    switch (engine) {
#ifdef FREAKIT_EURO_STANDARD
    case ASB_ENGINE:
#endif
    case TKC_ENGINE: case MH_ENGINE: case ASP_ENGINE: case ACP_ENGINE: break;
    default: return -1;
    }
    return PAR_RACK_VALUES + channel * 32 + RACK_MIXER_DRIVE_BYTE;
}

int rack_native_control_key(unsigned engine, unsigned index)
{
    return engine < 6 && index < controlCount[engine] ? controlKey[engine][index] : -1;
}

int rack_native_control_index(unsigned engine, unsigned key)
{
    if (engine < 6)
        for (unsigned index = 0; index < controlCount[engine]; ++index)
            if (controlKey[engine][index] == key) return index;
    return -1;
}

int rack_randomizer_control_allowed(unsigned engine, unsigned index)
{
#ifdef FREAKIT_SAFE
    if (engine == ACP_ENGINE && index == ACP_SNARE_MIX) return 0;
    if (engine < 6 && index < controlCount[engine] && controlKey[engine][index] == 20) return 0;
#endif
    if (engine < 6) {
        if (index >= controlCount[engine]) return 0;
        const unsigned key = controlKey[engine][index];
        return key != 10 && key != 22 && key != 23 && key != 26;
    }
    if (techno_kick_is_engine(engine)) return index < TK_VOLUME;
    if (engine == MH_ENGINE) return index < MH_VOLUME;
    if (engine == ASP_ENGINE) return 0;
    return 1;
}

int rack_template_parameter(unsigned engine,unsigned index) {
    if (engine >= 6 || index >= controlCount[engine]) return -1;
    return nativeID[engine][controlKey[engine][index]];
}

int rack_parameter(unsigned channel, unsigned engine, unsigned index) {
    if (channel < 6 && (techno_kick_is_engine(engine) || engine == MH_ENGINE || engine == ASP_ENGINE || engine == ACP_ENGINE)) {
        const unsigned count = techno_kick_is_engine(engine) ? TK_PARAM_COUNT : engine == MH_ENGINE ? MH_PARAM_COUNT : engine == ACP_ENGINE ? ACP_COUNT : ASP_CONTROLS;
#ifdef FREAKIT_EURO_STANDARD
        if (engine == MH_ENGINE && (index == MH_CLOSED_VOL || index == MH_OPEN_VOL))
            return PAR_RACK_VALUES + channel * 32 + index;
#endif
        if (engine == MH_ENGINE && index == MH_OPEN_DECAY) return PAR_RACK_VALUES + channel * 32 + index;
        if (index < count) {
            if (techno_kick_is_engine(engine) && !techno_kick_has_parameter(engine, index)) return -1;
            return PAR_RACK_VALUES + channel * 32 + index;
        }
        static const uint8_t channelKeys[] = {18, 19, 20, 22, 23, 26};
        if (index - count < sizeof(channelKeys)) return nativeID[channel][channelKeys[index - count]];
        return -1;
    }
    if (channel >= 6 || engine >= 6 || index >= controlCount[engine]) return -1;
    int id = nativeID[channel][controlKey[engine][index]];
    return id ? id : PAR_RACK_VALUES + channel * 32 + index;
}

/* Voicing for a newly assigned AV Kick. Keep the parameter curves
   and the values loaded from existing kits unchanged. */
static uint8_t rack_techno_default(unsigned engine, unsigned index)
{
#ifdef FREAKIT_EURO_STANDARD
    if (engine == ASB_ENGINE) {
        switch (index) {
        case TK_WAVE: return TK_SAW;
        case TK_TUNE: return 69;
        case TK_DEPTH: return 0;
        case ASB_SUB: return ASB_SUB_CENTER;
        case ASB_SUSTAIN: return techno_kick_control(ASB_SUSTAIN_DISPLAY)->initial;
        case TK_SWEEP: return techno_kick_control(ASB_TIME_DISPLAY)->initial;
        case TK_ATTACK: return 8;
        case TK_DECAY: return 80;
        case TK_RELEASE: return 8;
        }
    }
#endif
    if (engine == TKC_ENGINE) {
        if (index == TK_DECAY) return 40;
        if (index == TK_AMP_CURVE) return 109;
    }
    return techno_kick_control(index)->initial;
}

int rack_parameter_default(const uint8_t *kit, unsigned id)
{
    if (id == PAR_NONE || id >= END_OF_SOUND_PARAMETERS) return -1;
    if ((id >= PAR_CV_DEST_1 && id <= PAR_CV_DEST_18) ||
        (id >= PAR_MATRIX_VALUES && id < PAR_MATRIX_VALUES + NUM_MOD_SLOTS)) return MATRIX_OFF;
    const int algorithmDefault = FxKit_algorithmDefault(kit, id);
    if (algorithmDefault >= 0) return algorithmDefault;
    if (PerformanceFxKit_control(id)) return PerformanceFxKit_default(id);
    if (FilterEnvKit_control(id)) return FilterEnvKit_default(id);
    if (FxKit_control(id)) return FxKit_default(id);
    const int techno = rack_techno_parameter_index(kit, id);
    if (techno >= 0) return rack_techno_default(rack_engine(kit, (id - PAR_RACK_VALUES) / 32), techno);
    if (id >= PAR_RACK_VALUES && id < PAR_FX_KIT_TAG) {
        const unsigned offset = id - PAR_RACK_VALUES;
        const unsigned engine = rack_engine(kit, offset / 32);
        const unsigned index = offset % 32;
        if (engine == ACP_ENGINE && index < ACP_COUNT) return acp_control(index)->initial;
        if (engine == ASP_ENGINE && index < ASP_CONTROLS) return av_sample_default(index);
        if (engine == MH_ENGINE) {
            const ModularHatControl *control = modular_hat_control(index);
            if (control) return control->initial;
        }
        if (id == (unsigned)rack_mixer_drive_parameter(offset / 32, engine)) return 0;
        const int original = rack_template_parameter(engine, index);
        return original > 0 && original + 8 < INIT_KIT_SIZE ? initKit[original + 8] : -1;
    }
    if (id >= PAR_RACK_ENGINE && id < PAR_RACK_ENGINE + 6) return 0;
    for (unsigned channel = 0; channel < 6; ++channel) {
        const unsigned engine = rack_engine(kit, channel);
        if (engine == channel) continue;
        if (techno_kick_is_engine(engine) || engine == MH_ENGINE || engine == ASP_ENGINE || engine == ACP_ENGINE) {
            if (id == nativeID[channel][20]) return FILTER_OFF - 1;
            continue;
        }
        if (engine >= 6) continue;
        for (unsigned index = 0; index < controlCount[engine]; ++index) {
            const unsigned key = controlKey[engine][index];
            if (key == 22 || key == 23 || key == 24 || key == 26 || nativeID[channel][key] != id) continue;
            const unsigned original = nativeID[engine][key];
            if (original && original + 8 < INIT_KIT_SIZE) return initKit[original + 8];
        }
    }
    return id + 8 < INIT_KIT_SIZE ? initKit[id + 8] : id < PAR_RACK_TAG ? 0 : -1;
}

MatrixTarget Matrix_target(unsigned channel, unsigned engine, unsigned code)
{
    const MatrixTarget unavailable = {PAR_NONE, NULL, 0, 0};
    if (channel >= 6 || !rack_instrument(engine)) return unavailable;
    switch (code) {
        case MATRIX_OFF: return (MatrixTarget){PAR_NONE, "Off", 0, 0};
        case MATRIX_VOLUME: return (MatrixTarget){nativeID[channel][22], "Volume", 0, 127};
        case MATRIX_PAN: return (MatrixTarget){nativeID[channel][23], "Pan", 0, 127};
        case MATRIX_RATE: return (MatrixTarget){nativeID[channel][24], "Sample rate", 0, 127};
        case MATRIX_DRIVE: {
            const int id = engine < 6 ? nativeID[channel][25] : rack_mixer_drive_parameter(channel, engine);
            return id < 0 ? unavailable : (MatrixTarget){id, "Mixer Drive", 0, 127};
        }
        case MATRIX_CUTOFF_OFFSET: return (MatrixTarget){PAR_CUTOFF_OFFSET_VALUES + channel, "Cutoff Offset", 0, 200};
        case MATRIX_ENV_ATTACK: return (MatrixTarget){PAR_FILTER_ENV_VALUES + 3 * channel, "Env Attack", 0, 127};
        case MATRIX_ENV_DECAY: return (MatrixTarget){PAR_FILTER_ENV_VALUES + 3 * channel + 1, "Env Decay", 0, 127};
        case MATRIX_ENV_AMOUNT: return (MatrixTarget){PAR_FILTER_ENV_VALUES + 3 * channel + 2, "Env Amount", 0, 200};
        case MATRIX_SEND_A: return (MatrixTarget){PAR_SEND_A + channel, "Send A", 0, 100};
        case MATRIX_SEND_B: return (MatrixTarget){PAR_SEND_B + channel, "Send B", 0, 100};
#ifdef FREAKIT_SAFE
        case MATRIX_SEND_C: return unavailable;
#else
        case MATRIX_SEND_C: return (MatrixTarget){PAR_SEND_C + channel, "Send C", 0, 100};
#endif
        case MATRIX_PITCH_CV: return (MatrixTarget){PAR_CV_1VOCT_1 + channel, "1V/Oct", 0, 127};
    }
    static const char *const labels[38] = {
        [0] = "Pitch", [1] = "Fine tune", [3] = "Pulse width", [4] = "Attack", [5] = "Decay",
        [6] = "Amp slope", [7] = "Pitch decay", [8] = "Pitch slope", [9] = "Pitch amount",
        [11] = "FM amount", [12] = "FM pitch", [16] = "Transient level", [17] = "Transient pitch",
        [18] = "Cutoff", [19] = "Resonance", [21] = "Filter Drive",
        [27] = "Noise pitch", [28] = "Noise mix", [29] = "Repeat", [30] = "Mod 1 pitch",
        [31] = "Mod 2 pitch", [32] = "Mod 1 gain", [33] = "Mod 2 gain",
        [36] = "Closed decay", [37] = "Open decay",
    };
    if (code >= MATRIX_NATIVE && code < MATRIX_NATIVE + sizeof(labels) / sizeof(*labels)) {
        const unsigned key = code - MATRIX_NATIVE;
        const char *label = labels[key];
        if (!label) return unavailable;
        if (engine < 6) {
            for (unsigned index = 0; index < controlCount[engine]; ++index)
                if (controlKey[engine][index] == key)
                    return (MatrixTarget){rack_parameter(channel, engine, index), label, 0, 127};
        } else if (key == 18 || key == 19) {
            return (MatrixTarget){nativeID[channel][key], label, 0, 127};
        }
    } else if (code >= MATRIX_TECHNO && code < MATRIX_TECHNO + TK_PARAM_COUNT) {
        const unsigned index = code - MATRIX_TECHNO;
        if (techno_kick_has_parameter(engine, index)) {
            unsigned display = index;
#ifdef FREAKIT_EURO_STANDARD
            if (engine == ASB_ENGINE) display = asb_display_index(index);
#endif
            if (techno_kick_option(display, 0)) return unavailable;
            const TechnoKickControl *control = techno_kick_control(display);
            return (MatrixTarget){rack_parameter(channel, engine, index), control->label,
                                  control->minimum, control->maximum};
        }
    } else if (engine == ACP_ENGINE && code >= MATRIX_CLAP && code < MATRIX_LIMIT) {
        const unsigned index = code - MATRIX_CLAP;
#ifdef FREAKIT_SAFE
        if (index == ACP_SNARE_MIX) return unavailable;
#endif
        return (MatrixTarget){rack_parameter(channel, engine, index), acp_control(index)->label, 0, 100};
    } else if (engine == MH_ENGINE && code >= MATRIX_HAT && code < MATRIX_HAT + MH_PARAM_COUNT) {
        const unsigned index = code - MATRIX_HAT;
        if (index != MH_SOURCE) {
            const ModularHatControl *control = modular_hat_control(index);
            return (MatrixTarget){rack_parameter(channel, engine, index), control->label, 0, control->maximum};
        }
    }
    return unavailable;
}

MatrixTarget Matrix_kit_target(const uint8_t *kit, unsigned channel, unsigned code)
{
    const unsigned engine = rack_engine(kit, channel);
    if (engine == ACP_ENGINE && code >= MATRIX_CLAP && code < MATRIX_LIMIT &&
        !rack_acp_control_active(kit, channel, code - MATRIX_CLAP))
        return (MatrixTarget){PAR_NONE, NULL, 0, 0};
    return Matrix_target(channel, engine, code);
}

unsigned Matrix_code(const uint8_t *kit, unsigned slot)
{
    if (slot >= NUM_MOD_SLOTS) return MATRIX_OFF;
    const unsigned channel = slot / 3;
    const unsigned engine = rack_engine(kit, channel);
    const unsigned code = kit[PAR_MATRIX_TAG] == 'M' ? kit[PAR_MATRIX_VALUES + slot] : MATRIX_LEGACY;
    if (code != MATRIX_LEGACY) return Matrix_kit_target(kit, channel, code).label ? code : MATRIX_OFF;

    const unsigned legacy = kit[PAR_CV_DEST_1 + slot];
    if (!legacy || legacy >= getNumModTargets()) return MATRIX_OFF;
    const unsigned id = modTargets[legacy].param;
    if (id == PAR_NONE) return MATRIX_OFF;
    for (unsigned i = MATRIX_VOLUME; i < MATRIX_LIMIT; ++i)
        if ((unsigned)Matrix_target(channel, engine, i).id == id) return i;
    return MATRIX_OFF;
}

void Matrix_set(uint8_t *kit, unsigned slot, unsigned code)
{
    if (slot >= NUM_MOD_SLOTS) return;
    const unsigned channel = slot / 3;
    if (!Matrix_kit_target(kit, channel, code).label) code = MATRIX_OFF;
    if (kit[PAR_MATRIX_TAG] != 'M') {
        memset(kit + PAR_MATRIX_VALUES, 0, NUM_MOD_SLOTS);
        memcpy(kit + PAR_MATRIX_TAG, "MOD1", 4);
    }
    kit[PAR_MATRIX_VALUES + slot] = code;
}

int rack_techno_parameter_index(const uint8_t *kit, unsigned id) {
    if (id < PAR_RACK_VALUES || id >= PAR_FX_KIT_TAG) return -1;
    unsigned offset = id - PAR_RACK_VALUES;
    unsigned index = offset % 32;
    unsigned engine = rack_engine(kit, offset / 32);
    if (!techno_kick_has_parameter(engine, index)) return -1;
    return index;
}

#ifdef FREAKIT_EURO_STANDARD
int rack_techno_display_index(const uint8_t *kit, unsigned id) {
    int index = rack_techno_parameter_index(kit, id);
    if (index >= 0 && rack_engine(kit, (id - PAR_RACK_VALUES)/32) == ASB_ENGINE)
        return (int)asb_display_index((unsigned)index);
    return index;
}
#endif

enum { TKC_SCHEMA_BYTE = 31, TKC_CLICK_SCHEMA = 0xA7 };

uint8_t rack_techno_edit_value(const uint8_t *kit, unsigned id, unsigned index) {
    unsigned channel = (id - PAR_RACK_VALUES) / 32;
    const int wave = index == TK_WAVE;
    if ((wave || techno_kick_core_has_click_settings(index)) && rack_engine(kit, channel) == TKC_ENGINE) {
        const uint8_t *slot = kit + PAR_RACK_VALUES + channel * 32;
        const unsigned byte = wave ? TKC_WAVE_SCHEMA_BYTE : TKC_SCHEMA_BYTE;
        const unsigned expected = wave ? TKC_WAVE_SCHEMA : TKC_CLICK_SCHEMA;
        if (__atomic_load_n(slot + byte, __ATOMIC_ACQUIRE) != expected)
            return techno_kick_control(index)->initial;
    }
#ifdef FREAKIT_EURO_STANDARD
    if (rack_engine(kit, channel) == ASB_ENGINE) index = asb_display_index(index);
#endif
    return techno_kick_edit_value(index, __atomic_load_n(kit + id, __ATOMIC_RELAXED));
}

int rack_upgrade_techno_core(uint8_t *kit, unsigned channel) {
    if (rack_engine(kit, channel) != TKC_ENGINE) return 0;
    uint8_t *slot = kit + PAR_RACK_VALUES + channel * 32;
    int upgraded = 0;
    if (__atomic_load_n(slot + TKC_SCHEMA_BYTE, __ATOMIC_RELAXED) != TKC_CLICK_SCHEMA) {
        const unsigned added[] = {TK_ATTACK_TYPE, TK_ATTACK_TUNE, TK_TRANSIENT};
        for (unsigned i = 0; i < sizeof(added) / sizeof(added[0]); ++i)
            __atomic_store_n(slot + added[i], techno_kick_control(added[i])->initial, __ATOMIC_RELAXED);
        __atomic_store_n(slot + TKC_SCHEMA_BYTE, TKC_CLICK_SCHEMA, __ATOMIC_RELEASE);
        upgraded = 1;
    }
    if (__atomic_load_n(slot + TKC_WAVE_SCHEMA_BYTE, __ATOMIC_RELAXED) != TKC_WAVE_SCHEMA) {
        __atomic_store_n(slot + TK_WAVE, TK_SINE, __ATOMIC_RELAXED);
        __atomic_store_n(slot + TKC_WAVE_SCHEMA_BYTE, TKC_WAVE_SCHEMA, __ATOMIC_RELEASE);
        upgraded = 1;
    }
    return upgraded;
}

int rack_adjust_techno_parameter(uint8_t *kit, unsigned id, int delta) {
    int index = rack_techno_parameter_index(kit, id);
    if (index < 0) return -1;
    if (!delta) return 0;
#ifdef FREAKIT_EURO_STANDARD
    const TechnoKickControl *control = techno_kick_control(rack_techno_display_index(kit, id));
#else
    const TechnoKickControl *control = techno_kick_control(index);
#endif
    uint8_t stored = __atomic_load_n(kit + id, __ATOMIC_RELAXED);
    int value = rack_techno_edit_value(kit, id, index);
    const int old = value;
    if (delta > control->maximum - value) value = control->maximum;
    else if (delta < control->minimum - value) value = control->minimum;
    else value += delta;
    const unsigned channel = (id - PAR_RACK_VALUES) / 32;
    const int coreWave = index == TK_WAVE && rack_engine(kit, channel) == TKC_ENGINE;
    if (value == old && (stored == old || coreWave || techno_kick_core_has_click_settings(index))) return 0;
    if (coreWave || techno_kick_core_has_click_settings(index))
        rack_upgrade_techno_core(kit, channel);
    __atomic_store_n(kit + id, (uint8_t)value, __ATOMIC_RELAXED);
    return 1;
}

/* Read each byte once so comparison, caching and decoding see the same edit. */
static void readTechnoParameters(const uint8_t *kit, unsigned channel, uint8_t *snapshot, unsigned count) {
    const uint8_t *settings = kit + PAR_RACK_VALUES + channel * 32;
    const int core = count == TKC_PARAM_COUNT;
    const int legacyClick = core && __atomic_load_n(settings + TKC_SCHEMA_BYTE, __ATOMIC_ACQUIRE) != TKC_CLICK_SCHEMA;
    const int legacyWave = core && __atomic_load_n(settings + TKC_WAVE_SCHEMA_BYTE, __ATOMIC_ACQUIRE) != TKC_WAVE_SCHEMA;
    for (unsigned i = 0; i < count; ++i)
        snapshot[i] = ((legacyClick && techno_kick_core_has_click_settings(i)) || (legacyWave && i == TK_WAVE))
            ? techno_kick_control(i)->initial : __atomic_load_n(settings + i, __ATOMIC_RELAXED);
}

int rack_safe_profile(void)
{
#ifdef FREAKIT_SAFE
    return FREAKIT_SAFE;
#else
    return 0;
#endif
}

int rack_returns_allowed(const uint8_t *strips)
{
    if (!rack_safe_profile() || !strips) return 1;
    for (unsigned bus = 0; bus < 3; ++bus)
        for (unsigned j = 1; j < 4; ++j)
            if (strips[4 * bus + j]) return 0;
    return 1;
}

#ifdef FREAKIT_SAFE
#include "Performance/OutputFx.h"
#include "Performance/DuckKit.h"

/* Clap and Snare share an ID. Only the two endpoints are valid. */
static unsigned safeMix(const uint8_t *kit, unsigned channel)
{
#ifdef FREAKIT_SAFE5
    if (rack_flexible_layout())
        return kit[PAR_RACK_VALUES + 32*channel + ACP_SNARE_MIX] == 100 ? 100 : 0;
    if (rack_choice(kit, channel) == RACK_CHOICE_CLAP4) return 0;
#else
    (void)kit;
#endif
    return channel == 3 ? 100 : 0;
}

#ifndef FREAKIT_LAYOUT_TEST
static int nativeLayout(const uint8_t *kit)
{
    for (unsigned i = 0; i < 6; ++i)
        if (rack_engine(kit, i) != i) return 0;
    return 1;
}

#endif
#if FREAKIT_SAFE == 1
static unsigned filterCount(const uint8_t *kit, unsigned except)
{
    unsigned n = 0;
    for (unsigned i = 0; i < 6; ++i)
        if (i != except && kit[PAR_FILTER_TYPE_1+i] != FILTER_OFF-1) ++n;
    return n;
}

#endif
#ifdef FREAKIT_OPT2
/* Evaluate the candidate without mutating the active kit. The same test
   validates saved kits (replace == 6) and individual menu changes. */
static int layoutAllowed(const uint8_t *kit, unsigned replace, unsigned choice)
{
#ifdef FREAKIT_EURO_STANDARD
    unsigned basses = 0;
#endif
    unsigned stock = 0, kicks = 0, hats = 0, samples = 0, claps = 0, snares = 0;
    for (unsigned ch = 0; ch < 6; ++ch) {
        const unsigned id = ch == replace ? choice : rack_choice(kit, ch);
        if (id < 6) {
            static const uint8_t positions[6] = { 7, 7, 7, 0x1e, 0x38, 0x20 };
            if (!(positions[id] & (1u << ch)) || (stock & (1u << id))) return 0;
            stock |= 1u << id;
#ifdef FREAKIT_EURO_STANDARD
        } else if (id == ASB_ENGINE) {
            if (ch > 4 || ++basses > 1) return 0;
#endif
        } else if (id == TKC_ENGINE) {
            if (ch > 2 || (kicks && ch != 1)) return 0;
            ++kicks;
        } else if (id == MH_ENGINE) {
            if (++hats > 2) return 0;
        } else if (ch == 5) return 0;
        else if (id == ASP_ENGINE) ++samples;
        else if (id == ACP_ENGINE) ++snares;
        else if (id == RACK_CHOICE_CLAP4) ++claps;
        else return 0;
    }
    if (samples > 1 || snares > 1 || claps + snares > 2) return 0;

    /* Start with the SAFE5 instrument sets. In the original ordering
       hats occupy 6 then 5, Cymbal needs 5, and either Snare or a second
       Clap requires 4. Sample and a single Clap can fill vacancies on 4
       and 5. Everything else fits on 1–3. */
    const unsigned hatSlots = hats + !!(stock & (1u << 5));
    const unsigned lastTwo = hatSlots + !!(stock & (1u << 4));
    const unsigned fourth = !!(stock & (1u << 3)) + snares + (claps == 2);
    if (!hatSlots || lastTwo > 2) return 0;
#ifdef FREAKIT_EURO_STANDARD
    /* Snr and ASN used to compete for voice 4. With separate voices they
       can fill both positions. The per-engine and ACP limits above apply. */
    if ((stock & (1u << 3)) && snares) return 1;
#endif
    if (fourth > 1) return 0;
    const unsigned vacancies = (1u - fourth) + (2u - lastTwo);
    #ifdef FREAKIT_EURO_STANDARD
    return vacancies <= samples + (claps == 1) + basses;
#else
    return vacancies <= samples + (claps == 1);
#endif
}
#else
static int safeGroup(const uint8_t *kit, unsigned ch, unsigned id)
{
    switch (ch) {
#ifdef FREAKIT_LAYOUT_TEST
    case 0: case 1: case 2:
        (void)kit;
        return id < 3 || id == TKC_ENGINE || id == ACP_ENGINE || id == ASP_ENGINE;
#else
    case 0: return id == 0 || id == TKC_ENGINE;
    case 1: return id == 1 || id == 2;
    case 2: return id == ACP_ENGINE || id == ASP_ENGINE || (id == 2 && nativeLayout(kit));
#endif
#ifdef FREAKIT_SAFE5
    case 3: return id == 3 || id == ACP_ENGINE || id == ASP_ENGINE;
#else
    case 3: return id == 3 || id == ACP_ENGINE;
#endif
    case 4: return id == 4 || id == ACP_ENGINE || id == ASP_ENGINE ||
                   (FREAKIT_SAFE >= 3 && id == MH_ENGINE);
    case 5: return id == 5 || id == MH_ENGINE;
    default: return 0;
    }
}
#endif
#endif

int rack_value_allowed(const uint8_t *kit, unsigned id, unsigned value)
{
#ifdef FREAKIT_SAFE
#if FREAKIT_SAFE == 1
    if (id >= PAR_FILTER_TYPE_1 && id <= PAR_FILTER_TYPE_6)
        return value == FILTER_OFF-1 || filterCount(kit, id-PAR_FILTER_TYPE_1) < 4 || nativeLayout(kit);
#endif
    if (id >= PAR_RACK_VALUES && id < PAR_FX_KIT_TAG) {
        unsigned offset = id - PAR_RACK_VALUES, ch = offset / 32;
        if (offset % 32 == ACP_SNARE_MIX && rack_engine(kit, ch) == ACP_ENGINE)
            return value == safeMix(kit, ch);
    }
    if (id == PAR_DUCK_MASTER_DEPTH) return value <= (FREAKIT_SAFE >= 3 ? 100u : 0u);
    if (id == PAR_FX_C_TYPE ||
        (id >= PAR_SEND_C && id < PAR_FX_C_TYPE)) return !value;
    if (id == PAR_FX_B_TYPE || id == PAR_FX_TYPE)
        return value <= FX_REVERB && (FxKit_typeMask(kit,id) & (1u << value)) != 0;
#else
    (void)kit; (void)id; (void)value;
#endif
    return 1;
}

#ifndef FREAKIT_OPT2
static int roomForEngine(const uint8_t *kit, unsigned channel, unsigned engine)
{
#ifdef FREAKIT_SAFE
    if (!safeGroup(kit, channel, engine)) return 0;
    for (unsigned i = 0; i < 6; ++i) {
        if (i == channel || rack_engine(kit, i) != engine) continue;
        if (FREAKIT_SAFE >= 3 && engine == MH_ENGINE) continue;
#if FREAKIT_LAYOUT_TEST == 2
        if (engine == TKC_ENGINE && channel < 2 && i < 2) continue;
#endif
        if (engine != ACP_ENGINE) return 0;
#ifdef FREAKIT_SAFE5
        /* The two independent ACP slots on 3 and 4 can both play Clap. */
        if (channel == 2 && i == 3) continue;
#endif
        if (channel != 3 && safeMix(kit, i) == 0) return 0;
    }
#else
    unsigned copies = 0;
    for (unsigned i = 0; i < 6; ++i)
        if (i != channel && rack_engine(kit, i) == engine && ++copies >= RACK_ENGINE_LIMIT)
            return 0;
#endif
    return 1;
}

#endif

int rack_can_assign(const uint8_t *kit, unsigned channel, unsigned engine)
{
#ifdef FREAKIT_OPT2
    return kit && channel < 6 && layoutAllowed(kit, channel, engine);
#else
#if defined(FREAKIT_SAFE) && !defined(FREAKIT_LAYOUT_TEST)
    if (kit && channel < 6 && engine != rack_engine(kit, channel)) {
        /* Native kits retain their original third drum until it is replaced. */
        if (channel != 2 && rack_engine(kit, 2) == 2) return 0;
#if FREAKIT_SAFE == 1
        if (filterCount(kit, channel) > 4) return 0;
        if (kit[PAR_FX_TYPE] != FX_OFF && kit[PAR_FX_TYPE] != FX_DELAY) return 0;
#endif
    }
#endif
#ifdef FREAKIT_SAFE5
    if (engine == RACK_CHOICE_CLAP4) {
        if (!kit || channel != 3) return 0;
        for (unsigned i = 0; i < 6; ++i)
            if (i != channel && i != 2 && rack_engine(kit, i) == ACP_ENGINE) return 0;
        return 1;
    }
#endif
    return kit && channel < 6 && rack_instrument(engine) && roomForEngine(kit, channel, engine);
#endif
}

/* Check the serialized prefix before changing the current kit or its scenes.
   Short factory kits have six different native voices and just one FX bus. */
int rack_kit_allowed(const uint8_t *kit, unsigned count)
{
    if (!kit) return 0;
    if (count < PAR_FX_KIT_TAG) return 1;
#ifdef FREAKIT_SAFE
#if FREAKIT_SAFE >= 2
    for (unsigned i = 0; i < 6; ++i)
        if (kit[PAR_AUDIO_OUT1+i] > MIXER_ROUTING_FX_B) return 0;
    if (kit[PAR_FX_TYPE] > FX_REVERB ||
        (count >= PAR_FX_C_TAG && FxKit_hasExtension(kit) && kit[PAR_FX_B_TYPE] > FX_REVERB)) return 0;
#else
    const int native = nativeLayout(kit);
    if (native && kit[PAR_FX_TYPE] > FX_DELAY) return 0;
    for (unsigned i = 0; i < 6; ++i)
        if (kit[PAR_AUDIO_OUT1+i] > (native ? 6 : 7)) return 0;
    if (!native && (filterCount(kit, 6) > 4 ||
        (kit[PAR_FX_TYPE] != FX_OFF && kit[PAR_FX_TYPE] != FX_DELAY))) return 0;
    if (count >= PAR_FX_C_TAG && FxKit_hasExtension(kit) && kit[PAR_FX_B_TYPE] &&
        (native || kit[PAR_FX_B_TYPE] != FX_REVERB)) return 0;
#endif
    if (count >= PAR_FILTER_ENV_TAG && FxKit_hasThird(kit)) {
        if (kit[PAR_FX_C_TYPE]) return 0;
        for (unsigned i = 0; i < 6; ++i) if (kit[PAR_SEND_C+i]) return 0;
    }
    if (count >= PAR_DUCK_TAG && MasterFxKit_has(kit)) {
        for (unsigned i = 0; i < LXR_MASTER_SLOTS; ++i) {
            unsigned type = MasterFxKit_type(kit, i);
            if (type && type != LXR_MASTER_DJ_FILTER && type != LXR_MASTER_CRUSH) return 0;
            if (MasterFxKit_duplicate(kit, i)) return 0;
        }
    }
    if (count >= END_OF_SOUND_PARAMETERS && !rack_value_allowed(kit, PAR_DUCK_MASTER_DEPTH,
            duck_kit_master_depth(kit))) return 0;
    for (unsigned i = 0; i < 6; ++i)
        if (rack_engine(kit, i) == ACP_ENGINE &&
            kit[PAR_RACK_VALUES+32*i+ACP_SNARE_MIX] != safeMix(kit, i)) return 0;
#endif
#ifdef FREAKIT_OPT2
    if (!layoutAllowed(kit, 6, 0)) return 0;
#else
    for (unsigned i = 0; i < 6; ++i)
        if (!roomForEngine(kit, i, rack_engine(kit, i))) return 0;
#endif
    return FxKit_typesAllowed(kit, count);
}

void rack_assign(uint8_t *kit,unsigned channel,unsigned engine) {
    if (!rack_can_assign(kit, channel, engine)) return;
#ifdef FREAKIT_SAFE5
    const int clap4 = engine == RACK_CHOICE_CLAP4;
    if (clap4) engine = ACP_ENGINE;
    if ((rack_flexible_layout() || channel == 3) && engine == ACP_ENGINE && rack_engine(kit, channel) == ACP_ENGINE) {
        kit[PAR_RACK_VALUES + 32*channel + ACP_SNARE_MIX] = clap4 ? 0 : 100;
        return;
    }
#endif
    unsigned previousEngine = rack_engine(kit, channel);
    if (memcmp(kit + PAR_RACK_TAG, "LXR1", 4)) {
        memset(kit + PAR_RACK_TAG, 0, PAR_FX_KIT_TAG - PAR_RACK_TAG);
        memcpy(kit + PAR_RACK_TAG, "LXR1", 4);
    }
    if (techno_kick_is_engine(engine)) {
        uint8_t *slot = kit + PAR_RACK_VALUES + channel * 32;
        if (previousEngine == TKC_ENGINE) rack_upgrade_techno_core(kit, channel);
#ifdef FREAKIT_EURO_STANDARD
        // Never reinterpret click amount as attack time, or vice versa.
        if (engine == ASB_ENGINE || previousEngine == ASB_ENGINE) memset(slot, 0, 32);
        else
#endif
        if (previousEngine != engine && techno_kick_is_engine(previousEngine)) {
            if (engine == TKC_ENGINE) {
                kit[nativeID[channel][24]] = 127;
                slot[TKC_SCHEMA_BYTE] = TKC_CLICK_SCHEMA;
                slot[TKC_WAVE_SCHEMA_BYTE] = TKC_WAVE_SCHEMA;
            }
            for (unsigned i = 0; i < techno_kick_parameter_count(engine); ++i)
                if (techno_kick_has_parameter(engine, i) && !techno_kick_has_parameter(previousEngine, i))
                    kit[rack_parameter(channel, engine, i)] = techno_kick_control(i)->initial;
            kit[PAR_RACK_ENGINE + channel] = engine + 1;
            return;
        }
        for (unsigned i = 0; i < techno_kick_parameter_count(engine); ++i)
            if (techno_kick_has_parameter(engine, i))
                kit[rack_parameter(channel, engine, i)] = rack_techno_default(engine, i);
        if (engine == TKC_ENGINE) {
            slot[TKC_SCHEMA_BYTE] = TKC_CLICK_SCHEMA;
            slot[TKC_WAVE_SCHEMA_BYTE] = TKC_WAVE_SCHEMA;
        }
        // Native modulation destinations use semitone/fine offsets around MIDI 60.
        kit[nativeID[channel][0]] = 60;
        kit[nativeID[channel][1]] = 64;
        kit[nativeID[channel][20]] = FILTER_OFF - 1;
        kit[nativeID[channel][24]] = 127;
        kit[PAR_RACK_ENGINE + channel] = engine + 1;
        return;
    }
    if (engine == ASP_ENGINE || engine == ACP_ENGINE) {
        uint8_t *slot = kit + PAR_RACK_VALUES + channel * 32;
        memset(slot, 0, 32);
        if (engine == ACP_ENGINE) {
            for (unsigned i = 0; i < ACP_COUNT; ++i) slot[i] = acp_control(i)->initial;
#ifdef FREAKIT_SAFE
            slot[ACP_SNARE_MIX] = (rack_flexible_layout() || channel == 3) ? 100 : 0;
#ifdef FREAKIT_SAFE5
            if (clap4) slot[ACP_SNARE_MIX] = 0;
#endif
#endif
        } else {
            for (unsigned i = 0; i < ASP_CONTROLS; ++i) slot[i] = av_sample_default(i);
        }
        kit[nativeID[channel][20]] = FILTER_OFF - 1;
        kit[PAR_RACK_ENGINE + channel] = engine + 1;
        return;
    }
    if (engine == MH_ENGINE) {
        for (unsigned i = 0; i < MH_PARAM_COUNT; ++i)
            kit[rack_parameter(channel, engine, i)] = modular_hat_control(i)->initial;
        kit[rack_parameter(channel, engine, MH_OPEN_DECAY)] = modular_hat_control(MH_OPEN_DECAY)->initial;
        kit[PAR_RACK_VALUES + channel * 32 + MH_EQ_BYTE] = MH_EQ_CONTINUOUS;
#ifdef FREAKIT_EURO_STANDARD
        kit[PAR_RACK_VALUES + channel * 32 + MH_LEVEL_TAG_BYTE] = MH_LEVEL_TAG;
        kit[PAR_RACK_VALUES + channel * 32 + MH_OPEN_VOL] = 100;
        kit[PAR_RACK_VALUES + channel * 32 + MH_CLOSED_VOL] = 100;
#endif
        kit[nativeID[channel][20]] = FILTER_OFF - 1;
        kit[PAR_RACK_ENGINE + channel] = engine + 1;
        return;
    }
    for (unsigned i = 0; i < controlCount[engine]; i++) {
        unsigned key = controlKey[engine][i];
        int source = nativeID[engine][key];
        if ((source >= PAR_VOL1 && source <= PAR_VOL6) ||
            (source >= PAR_PAN1 && source <= PAR_PAN6) ||
            (source >= PAR_VOICE_DECIMATION1 && source <= PAR_VOICE_DECIMATION6) ||
            (source >= PAR_AUDIO_OUT1 && source <= PAR_AUDIO_OUT6)) continue;
        kit[rack_parameter(channel,engine,i)] = source+8 < INIT_KIT_SIZE ? initKit[source+8] : 0;
    }
#if FREAKIT_SAFE == 1
    if (filterCount(kit, channel) >= 4) kit[PAR_FILTER_TYPE_1+channel] = FILTER_OFF-1;
#endif
    kit[PAR_RACK_ENGINE + channel] = engine + 1;
}

/* Only engine-specific fields need decoding here. All shared parameters come
   from the normal Eurorack MIDI, CV and modulation path in syncChannel. */
static void configureInstance(VoiceState *v, unsigned engine, const uint8_t *data) {
    if (engine < 3) {
        v->drum.modOsc.waveform = data[13] < NUM_OSC_WAVEFORMS ? data[13] : SINE;
        v->drum.modOsc.midiFreq = (data[12] << 8) | 64;
        v->drum.fmModAmount = data[11] / 127.f;
        v->drum.mixOscs = data[14];
        osc_recalcFreq(&v->drum.modOsc);
    }
    if (engine < 4) {
        DecayEg *pitch = engine < 3 ? &v->drum.oscPitchEg : &v->snare.oscPitchEg;
        unsigned index = engine < 3 ? 7 : 10;
        DecayEg_setDecay(pitch, data[index]);
        DecayEg_setSlope(pitch, data[index + 1]);
        float amount = data[index + 2] / 127.f;
        amount = amount * amount * PITCH_AMOUNT_FACTOR;
        if (engine < 3) {
            v->drum.egPitchModAmount = amount;
            slopeEg2_setDecay(&v->drum.oscVolEg, data[5], AMP_EG_SYNC);
        } else {
            v->snare.egPitchModAmount = amount;
            v->snare.noiseOsc.freq = data[2] / 127.f * 22000;
            v->snare.mix = data[3] / 127.f;
            v->snare.oscVolEg.repeat = data[8];
            slopeEg2_setDecay(&v->snare.oscVolEg, data[7], 0);
        }
    } else {
        unsigned index = engine == 4 ? 9 : 8;
        OscInfo *first = engine == 4 ? &v->cymbal.modOsc : &v->hat.modOsc;
        OscInfo *second = engine == 4 ? &v->cymbal.modOsc2 : &v->hat.modOsc2;
        first->midiFreq = (data[index] << 8) | 64;
        second->midiFreq = (data[index + 1] << 8) | 64;
        first->waveform = data[index + 4] < NUM_OSC_WAVEFORMS ? data[index + 4] : SINE;
        second->waveform = data[index + 5] < NUM_OSC_WAVEFORMS ? data[index + 5] : SINE;
        osc_recalcFreq(first);
        osc_recalcFreq(second);
        if (engine == 4) {
            v->cymbal.fmModAmount1 = data[index + 2] / 127.f;
            v->cymbal.fmModAmount2 = data[index + 3] / 127.f;
            slopeEg2_setDecay(&v->cymbal.oscVolEg, data[5], 0);
            v->cymbal.oscVolEg.repeat = data[6];
        } else {
            v->hat.fmModAmount1 = data[index + 2] / 127.f;
            v->hat.fmModAmount2 = data[index + 3] / 127.f;
            v->hat.decayClosed = slopeEg2_calcDecay(data[5]);
            v->hat.decayOpen = slopeEg2_calcDecay(data[26]);
        }
    }
}

static void syncOsc(OscInfo *dst, const OscInfo *src) {
    if (dst->midiFreq != src->midiFreq) {
        dst->midiFreq = src->midiFreq;
        osc_recalcFreq(dst);
    }
    dst->waveform = src->waveform;
    dst->modNodeValue = src->modNodeValue;
    dst->cvFreq = src->cvFreq;
}

static void syncChannel(unsigned ch, unsigned engine) {
    ChannelControls *d = &slots[ch].controls;
    const ChannelControls *s = &physical[ch];
    VoiceState *state = &slots[ch].state;
    syncOsc(d->osc, s->osc);
    d->filter->f = s->filter->f;
    d->filter->q = s->filter->q;
    d->filter->drive = s->filter->drive;
    *d->filterType = *s->filterType;
    *d->pan = *s->pan;
    *d->volume = *s->volume;
    *d->pwm = *s->pwm;
    *d->volumeMod = *s->volumeMod;
    d->amp->attack = s->amp->attack;
    d->amp->slope = s->amp->slope;
    d->amp->invSlope = s->amp->invSlope;
    if (engine != 5 && ch != 5) d->amp->decay = s->amp->decay;
    if ((engine == 3 || engine == 4) && (ch == 3 || ch == 4))
        d->amp->repeat = s->amp->repeat;
    d->drive->shape = s->drive->shape;
    d->drive->inv_shape = s->drive->inv_shape;
    d->transient->waveform = s->transient->waveform;
    d->transient->volume = s->transient->volume;
    d->transient->pitch = s->transient->pitch;
    d->transient->cvFreq = s->transient->cvFreq;
    if (engine < 4 && ch < 4) {
        DecayEg *dst = engine < 3 ? &state->drum.oscPitchEg : &state->snare.oscPitchEg;
        const DecayEg *src = ch < 3 ? &voiceArray[ch].oscPitchEg : &snareVoice.oscPitchEg;
        dst->decay = src->decay;
        dst->slope = src->slope;
        float amount = ch < 3 ? voiceArray[ch].egPitchModAmount : snareVoice.egPitchModAmount;
        if (engine < 3) state->drum.egPitchModAmount = amount;
        else state->snare.egPitchModAmount = amount;
    }
    if (engine < 3) {
        state->drum.modOsc.cvFreq = s->osc->cvFreq;
        if (ch < 3) {
            syncOsc(&state->drum.modOsc, &voiceArray[ch].modOsc);
            state->drum.fmModAmount = voiceArray[ch].fmModAmount;
            state->drum.mixOscs = voiceArray[ch].mixOscs;
        }
    } else if (engine == 3) {
        state->snare.noiseOsc.cvFreq = s->osc->cvFreq;
    } else {
        OscInfo *first = engine == 4 ? &state->cymbal.modOsc : &state->hat.modOsc;
        OscInfo *second = engine == 4 ? &state->cymbal.modOsc2 : &state->hat.modOsc2;
        first->cvFreq = second->cvFreq = s->osc->cvFreq;
        if (ch == 4 || ch == 5) {
            syncOsc(first, ch == 4 ? &cymbalVoice.modOsc : &hatVoice.modOsc);
            syncOsc(second, ch == 4 ? &cymbalVoice.modOsc2 : &hatVoice.modOsc2);
            if (engine == 4) {
                state->cymbal.fmModAmount1 = hatVoice.fmModAmount1;
                state->cymbal.fmModAmount2 = hatVoice.fmModAmount2;
            } else {
                state->hat.fmModAmount1 = cymbalVoice.fmModAmount1;
                state->hat.fmModAmount2 = cymbalVoice.fmModAmount2;
            }
        }
    }
}

static int prepare(const uint8_t *kit, unsigned channel, unsigned engine) {
    RackSlot *slot = &slots[channel];
#ifdef LXR_NO_LEGACY_KICK
    if (engine == TKL_ENGINE) {
        slot->selection = engine + 1;
        return engine;
    }
#endif
    if (channel == engine) { slot->selection = 0; return -1; }
    if (techno_kick_is_engine(engine)) {
        const int changed = slot->selection != engine + 1;
        if (changed) {
#ifdef FREAKIT_EURO_STANDARD
            if (engine == ASB_ENGINE) techno_kick_core_reset(channel, REAL_FS);
            else
#endif
            if (engine == TKC_ENGINE) techno_kick_core_reset(channel, REAL_FS);
#ifndef LXR_NO_LEGACY_KICK
            else techno_kick_reset_lxr(channel, REAL_FS);
#endif
            SVF_init(&slot->state.drum.filter);
            slot->selection = engine + 1;
            slot->technoNote = 60;
        }
        return engine;
    }
    if (engine == ACP_ENGINE) {
        if (slot->selection != ACP_ENGINE + 1) {
            acp_reset(&slot->state.clap.synth, REAL_FS);
            SVF_init(&slot->state.clap.filter);
            slot->selection = ACP_ENGINE + 1;
        }
        return ACP_ENGINE;
    }
    if (engine == ASP_ENGINE) {
        if (slot->selection != ASP_ENGINE + 1) {
            av_sample_reset_voice(channel);
            SVF_init(&slot->state.drum.filter);
            slot->selection = ASP_ENGINE + 1;
        }
        return ASP_ENGINE;
    }
    if (engine == MH_ENGINE) {
        if (slot->selection != MH_ENGINE + 1) {
            modular_hat_reset(channel);
            SVF_init(&slot->state.drum.filter);
            slot->selection = MH_ENGINE + 1;
        }
        return MH_ENGINE;
    }
    VoiceState *v = &slot->state;
    int changed = slot->selection != engine + 1;
    if (changed) {
        memset(v, 0, sizeof(*v));
        if (engine < 3) rack_Drum_init(&v->drum, engine);
        else if (engine == 3) rack_Snare_init(&v->snare);
        else if (engine == 4) rack_Cymbal_init(&v->cymbal);
        else rack_HiHat_init(&v->hat);
        if (engine < 3) slot->controls = (ChannelControls)CONTROLS(v->drum);
        else if (engine == 3) slot->controls = (ChannelControls)CONTROLS(v->snare);
        else if (engine == 4) slot->controls = (ChannelControls)CONTROLS(v->cymbal);
        else slot->controls = (ChannelControls)CONTROLS(v->hat);
        for (unsigned i = 0; i < controlCount[engine]; i++)
            slot->ids[i] = rack_parameter(channel, engine, i);
        slot->selection = engine + 1;
    }
    /* Only these engine-specific fields feed configureInstance. The other
       controls are already converted by the physical channel in syncChannel. */
    const unsigned first = engine == 3 ? 2 : 5;
    const unsigned end = engine == 3 ? 13 : engine == 5 ? 27 : 15;
    for (unsigned i = first; i < end; i++) {
        unsigned value = kit[slot->ids[i]];
        if (value > 127) value = 127;
        if (slot->previous[i] != value) {
            slot->previous[i] = value;
            changed = 1;
        }
    }
    if (changed) configureInstance(v, engine, slot->previous);
    syncChannel(channel, engine);
    return engine;
}

/* Rising and falling linear ramps at the native audio block rate. Their
   squared time mapping gives short transients more resolution on the panel. */
static inline unsigned envelopeTicks(unsigned value, unsigned maximum)
{
    return (value * value * maximum + 8064u) / 16129u;
}

IN_ITCM_RAM unsigned rack_filter_envelopes(const uint8_t *kit, float offsets[6])
{
    const unsigned hits = filterHits;
    filterHits = 0;
    if (kit[PAR_FILTER_ENV_TAG] != 'F') {
        if (envelopesConfigured) {
            memset(envelopes, 0, sizeof(envelopes));
            envelopesConfigured = 0;
        }
        return 0;
    }
    envelopesConfigured = 1;
    unsigned mask = 0;
    const uint8_t *settings = kit + PAR_FILTER_ENV_VALUES;
    for (unsigned channel = 0; channel < 6; ++channel, settings += 3) {
        FilterEnvelope *env = &envelopes[channel];
        const int amount = (int)settings[2] - 100;
        if (!amount) {
            env->remaining = 0;
            continue;
        }
        if (hits & (1u << channel)) {
            env->decay = 1 + envelopeTicks(settings[1], (unsigned)(2.f * REAL_FS / OUTPUT_DMA_SIZE));
            env->remaining = envelopeTicks(settings[0], (unsigned)(.5f * REAL_FS / OUTPUT_DMA_SIZE));
            if (env->remaining) {
                env->level = 0.f;
                env->step = 1.f / env->remaining;
            } else {
                env->level = 1.f;
                env->step = 0.f;
                env->remaining = 1;
            }
        }
        if (!env->remaining) continue;
        env->level += env->step;
        if (--env->remaining == 0) {
            if (env->step < 0.f) continue;
            env->level = 1.f;
            env->remaining = env->decay;
            env->step = -1.f / env->decay;
        }
        offsets[channel] = env->level * (amount * .0045f);
        mask |= 1u << channel;
    }
    return mask;
}

void rack_trigger(unsigned channel, uint8_t open, uint8_t velocity, uint8_t note) {
    if (channel == MIXER_HAT_CHANNEL) mixer_hatOpen = open != 0;
    const uint8_t *kit = lxr_scene_dsp_kit(activeParameters);
    filterHits |= 1u << channel;
    const unsigned selected = rack_engine(kit, channel);
#ifdef LXR_NO_LEGACY_KICK
    if (selected == TKL_ENGINE) return;
#endif
    if (techno_kick_is_engine(selected) || selected == MH_ENGINE || selected == ASP_ENGINE || selected == ACP_ENGINE) {
        lfo_retrigger(channel);
        slots[channel].coreTrigger = 0x10000u | ((uint32_t)open << 17) | ((uint32_t)note << 8) | velocity;
        return;
    }
    int engine = prepare(kit, channel, selected);
    if (engine < 0) {
        if (channel < 3) Drum_trigger(channel, velocity, note);
        else if (channel == 3) Snare_trigger(velocity, note);
        else if (channel == 4) Cymbal_trigger(velocity, note);
        else HiHat_trigger(velocity, open, note);
        return;
    }
    VoiceState *v = &slots[channel].state;
    if (engine < 3) rack_Drum_trigger(&v->drum, channel, velocity, note);
    else if (engine == 3) rack_Snare_trigger(&v->snare, channel, velocity, note);
    else if (engine == 4) rack_Cymbal_trigger(&v->cymbal, channel, velocity, note);
    else rack_HiHat_trigger(&v->hat, channel, velocity, open, note);
}

#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
// The trigger jack also supplies note length when a pitch CV destination
// is assigned. Timed drum triggers and front-panel hits keep their envelope.
static unsigned gatedBass = 6;
static const uint16_t bassGatePins[] = { EXTI15_Trigger_1_Pin, EXT11I_Trigger_2_Pin,
    EXT10I_Trigger_3_Pin, EXTI14_Trigger_4_Pin, EXT13I_Trigger_5_Pin };

void rack_trigger_jack(unsigned channel, uint8_t velocity, uint8_t note)
{
    rack_trigger(channel, 0, velocity, note);
    const uint8_t *kit = lxr_scene_dsp_kit(activeParameters);
    if (channel >= 5 || rack_engine(kit, channel) != ASB_ENGINE) return;
    for (unsigned i = 3*channel; i < 3*channel + 3; ++i) {
        if (Matrix_code(kit, i) == MATRIX_PITCH_CV) {
            slots[channel].coreTrigger |= 0x40000u;
            break;
        }
    }
}
#endif

int rack_render(const uint8_t *kit, unsigned channel, unsigned selected, int16_t *buf, float *left, float *right, float cutoffOffset) {
    const int engine = prepare(kit, channel, selected);
    const uint32_t hit = slots[channel].coreTrigger;
    slots[channel].coreTrigger = 0;
    if (engine < 0) return 0;
#ifdef LXR_NO_LEGACY_KICK
    if (engine == TKL_ENGINE) {
        memset(buf, 0, OUTPUT_DMA_SIZE * sizeof(*buf));
        *left = *right = 0.f;
        return 1;
    }
#endif
    VoiceState *v = &slots[channel].state;
    if (techno_kick_is_engine(engine) || engine == MH_ENGINE || engine == ASP_ENGINE || engine == ACP_ENGINE) {
        const ChannelControls *controls = &physical[channel];
        float samples[OUTPUT_DMA_SIZE];
#if LXR_CPU_PROFILE && FREAKIT_SAFE == 3
        const uint32_t hatStart = engine == MH_ENGINE ? DWT->CYCCNT : 0;
#endif
        if (hit && engine != ASP_ENGINE && engine != ACP_ENGINE) {
#if LXR_CPU_PROFILE && defined(FREAKIT_OPT5)
            const uint32_t setupStart = DWT->CYCCNT;
#endif
            const uint8_t note = (uint8_t)(hit >> 8);
            const float velocity = (hit & 127u) / 127.f;
            if (engine == MH_ENGINE) {
                modular_hat_trigger(channel, REAL_FS, kit + PAR_RACK_VALUES + channel * 32,
                                    velocity, (hit & 0x20000u) || note == 46);
            } else {
                uint8_t settings[TK_PARAM_COUNT];
                const unsigned count = techno_kick_parameter_count(engine);
                readTechnoParameters(kit, channel, settings, count);
                slots[channel].technoNote = note;
#ifdef FREAKIT_EURO_STANDARD
                if (engine == ASB_ENGINE) {
                    simple_bass_trigger(channel, settings, velocity);
#ifdef STM32F765xx
                    gatedBass = (hit & 0x40000u) ? channel : 6;
                    if (gatedBass == channel) simple_bass_gate(channel, 1);
#endif
                }
                else
#endif
                if (engine == TKC_ENGINE) techno_kick_core_trigger(channel, settings, velocity);
#ifndef LXR_NO_LEGACY_KICK
                else techno_kick_trigger_lxr(channel, settings, (hit & 127u) / 127.0);
#endif
            }
#if LXR_CPU_PROFILE && defined(FREAKIT_OPT5)
            const uint32_t setupCycles = DWT->CYCCNT - setupStart;
            audioCpuProfile.kickHatSetup += setupCycles;
#ifdef FREAKIT_EURO_STANDARD
            if (engine == ASB_ENGINE) audioCpuProfile.parts.bassSetup = setupCycles;
#endif
#endif
        }
        if (engine == ACP_ENGINE) {
#ifdef FREAKIT_SAFE
            uint8_t params[ACP_COUNT];
            memcpy(params, kit + PAR_RACK_VALUES + channel * 32, ACP_COUNT);
            params[ACP_SNARE_MIX] = safeMix(kit, channel);
            acp_render(&v->clap.synth, REAL_FS, params, hit, samples, OUTPUT_DMA_SIZE);
#else
            acp_render(&v->clap.synth, REAL_FS, kit + PAR_RACK_VALUES + channel * 32, hit, samples, OUTPUT_DMA_SIZE);
#endif
        } else if (engine == ASP_ENGINE) {
            av_sample_render(kit, channel, hit, samples, OUTPUT_DMA_SIZE);
        } else if (engine == MH_ENGINE) {
            modular_hat_render(channel, samples, OUTPUT_DMA_SIZE);
#if LXR_CPU_PROFILE && FREAKIT_SAFE == 3
#ifdef FREAKIT_OPT2
            /* At most two hats. Preserve the existing 5/6 timing order. */
            audioCpuProfile.hatCycles[audioCpuProfile.hatCycles[0] != 0] = DWT->CYCCNT - hatStart;
#else
            if (channel == 4 || channel == 5) audioCpuProfile.hatCycles[channel-4] = DWT->CYCCNT - hatStart;
#endif
#endif
        } else if (engine == TKC_ENGINE && !techno_kick_core_active(channel)) {
            memset(samples, 0, sizeof(samples));
        } else {
            const OscInfo *oscillator = controls->osc;
            const float cents = midiParser_calcDetune(oscillator->midiFreq & 0xff) / midiParser_calcDetune(64);
            int note = (oscillator->midiFreq >> 8) + slots[channel].technoNote - 60;
            note = note < 0 ? 0 : note > 127 ? 127 : note;
            float pitchRatio = MidiNoteFrequencies[note] / MidiNoteFrequencies[60];
            if (oscillator->cvFreq > 0)
                pitchRatio *= oscillator->cvFreq / MidiNoteFrequencies[60];
            pitchRatio *= cents * oscillator->modNodeValue;
            if (pitchRatio < .001f) pitchRatio = .001f;
#ifdef FREAKIT_EURO_STANDARD
            if (engine == ASB_ENGINE) {
#ifdef STM32F765xx
                if (!hit && gatedBass == channel && (GPIOD->IDR & bassGatePins[channel])) {
                    simple_bass_gate(channel, 0);
                    gatedBass = 6;
                }
#endif
                simple_bass_render(channel, samples, OUTPUT_DMA_SIZE, pitchRatio);
            }
            else
#endif
            if (engine == TKC_ENGINE) techno_kick_core_render(channel, samples, OUTPUT_DMA_SIZE, pitchRatio);
#ifndef LXR_NO_LEGACY_KICK
            else techno_kick_render_lxr(channel, samples, OUTPUT_DMA_SIZE, pitchRatio);
#endif
        }
        const int driveId = rack_mixer_drive_parameter(channel, engine);
        const unsigned driveAmount = driveId < 0 ? 0 : kit[driveId];
        if (driveAmount) {
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
            const uint32_t driveStart = DWT->CYCCNT;
#endif
            Distortion drive;
            setDistortionShape(&drive, (driveAmount > 127 ? 127 : driveAmount) / 127.f);
            for (unsigned i = 0; i < OUTPUT_DMA_SIZE; ++i) {
                const float input = fmaxf(-1.f, fminf(1.f, samples[i]));
                samples[i] = distortion_calcSampleFloat(&drive, input);
            }
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
            audioCpuProfile.parts.drive += DWT->CYCCNT - driveStart;
#endif
        }
#ifdef FREAKIT_EURO_STANDARD
        // Dedicated post-drive bass shelf, independent of the normal voice filter.
        if (engine == ASB_ENGINE)
            simple_bass_sub(channel, samples, OUTPUT_DMA_SIZE, kit[PAR_RACK_VALUES + 32*channel + ASB_SUB]);
#endif
        const float gain = *controls->volume * 32767.f;
        for (unsigned i = 0; i < OUTPUT_DMA_SIZE; ++i)
            buf[i] = (int16_t)__SSAT((int32_t)(samples[i] * gain), 16);
        if (*controls->filterType != FILTER_OFF) {
            ResonantFilter *filter = engine == ACP_ENGINE ? &v->clap.filter : &v->drum.filter;
            filter->f = controls->filter->f;
            filter->q = controls->filter->q;
            /* ACP has only mixer drive. Ignore the previous instrument's hidden filter gain. */
#ifdef FREAKIT_EURO_STANDARD
            if (engine == ASB_ENGINE) filter->drive = 1.f;
            else
#endif
            filter->drive = engine == ACP_ENGINE ? 1.f : fmaxf(1.f, controls->filter->drive);
            SVF_recalcFreqOffset(filter, cutoffOffset);
            SVF_calcBlockZDF(filter, *controls->filterType, buf, OUTPUT_DMA_SIZE);
        }
        *right = sqrtf(*controls->pan / 127.f);
        *left = sqrtf((127 - *controls->pan) / 127.f);
    }
    else if (engine < 3) {
        SVF_recalcFreqOffset(&v->drum.filter, cutoffOffset);
        for (unsigned offset = 0; offset < OUTPUT_DMA_SIZE; offset += NATIVE_VOICE_FRAMES) {
            rack_Drum_async(&v->drum, channel);
            rack_Drum_render(&v->drum, buf + offset, NATIVE_VOICE_FRAMES);
        }
        *left = v->drum.triggeredPanL; *right = v->drum.triggeredPanR;
    }
    else if (engine == 3) {
        SVF_recalcFreqOffset(&v->snare.filter, cutoffOffset);
        for (unsigned offset = 0; offset < OUTPUT_DMA_SIZE; offset += NATIVE_VOICE_FRAMES) {
            rack_Snare_async(&v->snare);
            rack_Snare_render(&v->snare, buf + offset, NATIVE_VOICE_FRAMES);
        }
        *left = v->snare.triggeredPanL; *right = v->snare.triggeredPanR;
    }
    else if (engine == 4) {
        SVF_recalcFreqOffset(&v->cymbal.filter, cutoffOffset);
        for (unsigned offset = 0; offset < OUTPUT_DMA_SIZE; offset += NATIVE_VOICE_FRAMES) {
            rack_Cymbal_async(&v->cymbal);
            rack_Cymbal_render(&v->cymbal, buf + offset, NATIVE_VOICE_FRAMES);
        }
        *left = v->cymbal.triggeredPanL; *right = v->cymbal.triggeredPanR;
    }
    else if (engine == 5) {
        SVF_recalcFreqOffset(&v->hat.filter, cutoffOffset);
        for (unsigned offset = 0; offset < OUTPUT_DMA_SIZE; offset += NATIVE_VOICE_FRAMES) {
            rack_HiHat_async(&v->hat);
            rack_HiHat_render(&v->hat, buf + offset, NATIVE_VOICE_FRAMES);
        }
        *left = v->hat.triggeredPanL; *right = v->hat.triggeredPanR;
    }
    return 1;
}
