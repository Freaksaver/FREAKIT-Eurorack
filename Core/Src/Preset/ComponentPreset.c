/* SPDX-License-Identifier: GPL-3.0-only */
#include "Preset/ComponentPreset.h"

#include <string.h>

#include "Parameters.h"
#include "menu/CcNr2Text.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/AvSample.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include "Soundengine/DSPAudio/Oscillator.h"
#include "Soundengine/DSPAudio/ResonantFilter.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/DSPAudio/transientTables.h"
#include "Soundengine/FxBus.h"

const char *lxr_component_folder(const char *id)
{
    static const struct { const char *id, *folder; } names[] = {
#define COMPONENT_FOLDER(key, name) {key, name},
#include "Preset/ComponentFolders.inc"
#undef COMPONENT_FOLDER
    };
    if (id)
        for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i)
            if (!strncmp(id, names[i].id, sizeof(((LxrComponentPreset *)0)->id))) return names[i].folder;
    return NULL;
}

enum {
    FX_KEY_OFFSET = 9,
    ASP_PRESET_KEY = 15,
    ACP_PRESET_KEY = 16,
#ifdef FREAKIT_EURO_STANDARD
    ASB_PRESET_KEY = 17, KEY_LIMIT = 18,
#else
    KEY_LIMIT = 17,
#endif
    SCHEMA = 2, SOUND_SCHEMA = 3,
    WIRE_ID = 6, /* Magic, schema and value count. */
    WIRE_NAME = WIRE_ID + sizeof(((LxrComponentPreset *)0)->id),
    WIRE_VALUES = WIRE_NAME + sizeof(((LxrComponentPreset *)0)->name) - 1,
    WIRE_CRC = WIRE_VALUES + 2 * sizeof(((LxrComponentPreset *)0)->values),
    VALUE_CAPACITY = sizeof(((LxrComponentPreset *)0)->values)
};
_Static_assert(WIRE_CRC + 2 == LXR_COMPONENT_WIRE_SIZE, "Component preset wire size");
_Static_assert((int)WIRE_VALUES == (int)LXR_COMPONENT_HEADER_SIZE, "Component preset header size");
_Static_assert(TK_PARAM_COUNT + 7 <= VALUE_CAPACITY && MH_PARAM_COUNT + 9 <= VALUE_CAPACITY &&
               ASP_CONTROLS + 7 + ASP_ROOT_LENGTH <= VALUE_CAPACITY && ACP_COUNT + 7 <= VALUE_CAPACITY &&
               32 + 4 <= VALUE_CAPACITY && (int)FX_MODULE_MAX_CONTROLS <= (int)VALUE_CAPACITY,
               "Component preset value capacity");

typedef struct {
    uint16_t id;
    uint8_t min, max, tag;
} Field;

static int inRange(unsigned id, unsigned first, unsigned last)
{
    return id >= first && id <= last;
}

int lxr_component_select_fx(uint8_t *kit, unsigned slot, unsigned type)
{
    if (!kit || slot >= LXR_LIBRARY_SENDS || type == FX_OFF || !FxBus_module(type)) return 0;
    const unsigned id = FxKit_busId(slot, PAR_FX_TYPE);
    if (type > FX_REVERB || !(FxKit_typeMask(kit, id) & (1u << type))) return 0;
    if (slot) FxKit_set(kit, id, type);
    else kit[id] = type;
    return 1;
}

unsigned lxr_component_key(const uint8_t *kit, LxrComponentKind kind, unsigned slot)
{
    if (!kit) return KEY_LIMIT;
    if (kind == LXR_COMPONENT_SOUND && slot < LXR_LIBRARY_VOICES) {
        const unsigned engine = rack_engine(kit, slot);
#ifdef FREAKIT_EURO_STANDARD
        if (engine == ASB_ENGINE) return ASB_PRESET_KEY;
#endif
        if (engine == ACP_ENGINE) return ACP_PRESET_KEY;
        if (engine == ASP_ENGINE) return ASP_PRESET_KEY;
        if (engine <= FX_KEY_OFFSET && rack_instrument(engine)) return engine;
    }
    if (kind == LXR_COMPONENT_FX && slot < LXR_LIBRARY_SENDS) {
        const unsigned id = FxKit_busId(slot, PAR_FX_TYPE);
        const unsigned type = slot ? FxKit_get(kit, id) : kit[id];
        if (type != FX_OFF && type + FX_KEY_OFFSET < ASP_PRESET_KEY && FxBus_module(type))
            return type + FX_KEY_OFFSET;
    }
    return KEY_LIMIT;
}

static const char *componentId(unsigned key)
{
    if (key >= KEY_LIMIT) return NULL;
#ifdef FREAKIT_EURO_STANDARD
    if (key == ASB_PRESET_KEY) return rack_instrument(ASB_ENGINE)->id;
#endif
    if (key == ACP_PRESET_KEY) return rack_instrument(ACP_ENGINE)->id;
    if (key == ASP_PRESET_KEY) return rack_instrument(ASP_ENGINE)->id;
    if (key <= FX_KEY_OFFSET) {
        const RackInstrument *instrument = rack_instrument(key);
        return instrument ? instrument->id : NULL;
    }
    const FxModule *fx = FxBus_module(key - FX_KEY_OFFSET);
    return fx ? fx->id : NULL;
}

static int matchesId(const LxrComponentPreset *preset, const char *id)
{
    return id && !strncmp(preset->id, id, sizeof(preset->id));
}

static int isNativeSoundControl(unsigned id)
{
    return !inRange(id, PAR_VOL1, PAR_VOL6) &&
           !inRange(id, PAR_PAN1, PAR_PAN6) &&
           !inRange(id, PAR_DRIVE1, PAR_HAT_DISTORTION) &&
           !inRange(id, PAR_VOICE_DECIMATION1, PAR_VOICE_DECIMATION6) &&
           !inRange(id, PAR_VOLUME_MOD_ON_OFF1, PAR_VOLUME_MOD_ON_OFF6) &&
           !inRange(id, PAR_AUDIO_OUT1, PAR_AUDIO_OUT6);
}

static uint8_t nativeMax(unsigned id)
{
    if (inRange(id, PAR_OSC_WAVE_DRUM1, PAR_WAVE1_HH) ||
        inRange(id, PAR_MOD_WAVE_DRUM1, PAR_WAVE3_HH)) return NUM_OSC_WAVEFORMS - 1;
    if (inRange(id, PAR_FILTER_TYPE_1, PAR_FILTER_TYPE_6)) return FILTER_OFF - 1;
    if (inRange(id, PAR_TRANS1_WAVE, PAR_TRANS6_WAVE)) return NUM_TRANSIENTS + 1;
    if (inRange(id, PAR_MIX_MOD_1, PAR_MIX_MOD_3)) return 1;
    return 127;
}

static uint8_t fxMax(unsigned id)
{
    switch (id) {
    case PAR_FX_DIST_TYPE: return DISTORTION_RAT;
    case PAR_FX_RATIO: return 5; /* Compressor ratios or Reverb low cuts. */
    case PAR_FX_WAVE: return NUM_OSC_WAVEFORMS - 1;
    case PAR_FX_DELAY_TYPE: return DELAY_PINGPONG;
    default: return 127;
    }
}

/* LXCP 2 stores (tag,value) pairs. Never recycle tags. Native keys come
 * from MOD1, AV keys from their permanent LXR1 storage offsets, not menu
 * indices or channel addresses. Keep v1 descriptor order for old files. */
enum {
    TAG_CUTOFF = 64, TAG_RESONANCE = 65, TAG_FILTER = 66,
    TAG_ENV = 67, TAG_OFFSET = 70, TAG_WAV = 80
};

static uint8_t fxTag(unsigned id)
{
    switch (id) {
    case PAR_FX_P1: return 1;
    case PAR_FX_P2: return 2;
    case PAR_FX_P3: return 3;
    case PAR_FX_P4: return 4;
    case PAR_FX_RATIO: return 5;
    case PAR_FX_WAVE: return 6;
    case PAR_FX_DIST_TYPE: return 7;
    case PAR_FX_DELAY_TYPE: return 8;
    default: return 0;
    }
}

static unsigned layout(unsigned key, unsigned slot, Field fields[VALUE_CAPACITY])
{
    unsigned count = 0;
    if (key > FX_KEY_OFFSET && key < ASP_PRESET_KEY) {
        const FxModule *fx = FxBus_module(key - FX_KEY_OFFSET);
        for (unsigned i = 0; i < FX_MODULE_MAX_CONTROLS && fx->controls[i].id; ++i) {
            const unsigned id = fx->controls[i].id;
            const int stereo = key == FX_KEY_OFFSET + FX_DELAY && id == PAR_FX_RATIO;
            fields[count++] = (Field){FxKit_busId(slot, id), 0, stereo ? DELAY_STEREO_MAX_MS : fxMax(id), fxTag(id)};
        }
        return count;
    }

    if (key == ASP_PRESET_KEY || key == ACP_PRESET_KEY) {
        const unsigned engine = key == ACP_PRESET_KEY ? ACP_ENGINE : ASP_ENGINE;
        const unsigned n = engine == ACP_ENGINE ? ACP_COUNT : ASP_CONTROLS;
        for (unsigned i = 0; i < n; ++i)
            fields[count++] = (Field){rack_parameter(slot, engine, i), 0, engine == ACP_ENGINE ? 100 : 127, 1 + i};
        fields[count++] = (Field){PAR_FILTER_FREQ_1 + slot, 0, 127, TAG_CUTOFF};
        fields[count++] = (Field){PAR_RESO_1 + slot, 0, 127, TAG_RESONANCE};
        fields[count++] = (Field){PAR_FILTER_TYPE_1 + slot, 0, FILTER_OFF - 1, TAG_FILTER};
    } else if (key < 6) {
        for (unsigned i = 0; i < 32; ++i) {
            const int templateId = rack_template_parameter(key, i);
            if (templateId < 0) break;
            if (isNativeSoundControl(templateId))
                fields[count++] = (Field){rack_parameter(slot, key, i), 0, nativeMax(templateId), 1 + rack_native_control_key(key, i)};
        }
    } else {
#ifdef FREAKIT_EURO_STANDARD
        if (key == ASB_PRESET_KEY) key = ASB_ENGINE;
#endif
        const unsigned instrumentCount = key == MH_ENGINE ? MH_PARAM_COUNT : techno_kick_parameter_count(key);
        for (unsigned i = 0; i < instrumentCount; ++i) {
#ifdef FREAKIT_EURO_STANDARD
            // New ASB fields are appended below, keeping the original layout intact.
            if (key == ASB_ENGINE && (i == TK_LOW_CUT || i == TK_TRANSIENT || i == ASB_OCTAVE || i == ASB_SUSTAIN || i == ASB_SUB)) continue;
            // Preserve the two retired preview bytes for LXCP round trips.
            // Neither byte is an active sound, scene or matrix control.
            if (key == ASB_ENGINE && (i == TK_BODY || i == TK_AMP_CURVE)) {
                fields[count++] = (Field){PAR_RACK_VALUES + slot*32 + i, 0, techno_kick_control(i)->maximum, 1+i};
                continue;
            }
#endif
            const int id = rack_parameter(slot, key, i);
            if (id < 0) continue;
            if (key == MH_ENGINE) {
                fields[count++] = (Field){id, 0, modular_hat_control(i)->maximum, 1 + i};
            } else {
                unsigned display = i;
#ifdef FREAKIT_EURO_STANDARD
                if (key == ASB_ENGINE) display = asb_display_index(i);
#endif
                const TechnoKickControl *control = techno_kick_control(display);
                fields[count++] = (Field){id, control->minimum, control->maximum, 1 + i};
            }
        }
        fields[count++] = (Field){PAR_FILTER_FREQ_1 + slot, 0, 127, TAG_CUTOFF};
        fields[count++] = (Field){PAR_RESO_1 + slot, 0, 127, TAG_RESONANCE};
        fields[count++] = (Field){PAR_FILTER_TYPE_1 + slot, 0, FILTER_OFF - 1, TAG_FILTER};
    }

    for (unsigned i = 0; i < 3; ++i) {
        const unsigned id = PAR_FILTER_ENV_VALUES + 3 * slot + i;
        fields[count++] = (Field){id, 0, FilterEnvKit_max(id), TAG_ENV + i};
    }
    fields[count++] = (Field){PAR_CUTOFF_OFFSET_VALUES + slot, 0, FilterEnvKit_max(PAR_CUTOFF_OFFSET_VALUES + slot), TAG_OFFSET};
#ifdef FREAKIT_EURO_STANDARD
    // ASB_PRESET_KEY was converted to the instrument ID above. FX layouts return early.
    if (key == ASB_ENGINE) {
        fields[count++] = (Field){PAR_RACK_VALUES + slot*32 + TK_LOW_CUT, 0, 127, 1 + TK_LOW_CUT};
        fields[count++] = (Field){PAR_RACK_VALUES + slot*32 + TK_TRANSIENT, 0, 127, 1 + TK_TRANSIENT};
        fields[count++] = (Field){rack_parameter(slot, key, ASB_OCTAVE), 0, 3, 1 + ASB_OCTAVE};
        fields[count++] = (Field){rack_parameter(slot, key, ASB_SUSTAIN), 0, 101, 1 + ASB_SUSTAIN};
        fields[count++] = (Field){rack_parameter(slot, key, ASB_SUB), 1, 127, 1 + ASB_SUB};
    }
#endif
    if (key == ASP_PRESET_KEY)
        for (unsigned i = 0; i < ASP_ROOT_LENGTH; ++i)
            fields[count++] = (Field){PAR_RACK_VALUES + slot * 32 + ASP_NAME_OFFSET + i, 0, 127, TAG_WAV + i};
    if (key == MH_ENGINE) {
        const int id = rack_parameter(slot, key, MH_OPEN_DECAY);
        fields[count++] = (Field){id, 0, modular_hat_control(MH_OPEN_DECAY)->maximum, 1 + MH_OPEN_DECAY};
        fields[count++] = (Field){PAR_RACK_VALUES + slot * 32 + MH_EQ_BYTE, 0, 127, 1 + MH_EQ_BYTE};
#ifdef FREAKIT_EURO_STANDARD
        fields[count++] = (Field){rack_parameter(slot, key, MH_OPEN_VOL), 0, 100, 1 + MH_OPEN_VOL};
        fields[count++] = (Field){rack_parameter(slot, key, MH_CLOSED_VOL), 0, 100, 1 + MH_CLOSED_VOL};
#endif
    }
    return count;
}

/* LXCP 3 keeps the existing keyed synthesis block and CRC. Bytes 138..157
   are a fixed EDIT record. Byte 137 marks voice-relative legacy targets. Never reinterpret LXCP 1/2 padding as settings. */
enum { EDIT_START = WIRE_CRC - LXR_COMPONENT_EDIT_SIZE, EDIT_MATRIX = 8 };
_Static_assert(WIRE_VALUES + 2 * 37 < EDIT_START, "Sound payload overlap");

static void editIds(unsigned slot, unsigned engine, uint16_t *ids)
{
    const int drive = rack_mixer_drive_parameter(slot, engine);
    ids[0] = PAR_VOL1 + slot;
    ids[1] = voicePanParameter(slot);
    ids[2] = PAR_VOICE_DECIMATION1 + slot;
    ids[3] = drive >= 0 ? (unsigned)drive : PAR_DRIVE1 + slot;
    ids[4] = PAR_VOLUME_MOD_ON_OFF1 + slot;
    ids[5] = PAR_VELO_MOD_AMT_1 + slot;
    ids[6] = PAR_VEL_DEST_1 + slot;
    ids[7] = PAR_CV_1VOCT_1 + slot;
    for (unsigned row = 0; row < 3; ++row) {
        const unsigned n = 3 * slot + row, offset = EDIT_MATRIX + 4 * row;
        ids[offset] = PAR_CV_SRC_1 + n;
        ids[offset+1] = PAR_CV_MOD_AMT_1 + n;
        ids[offset+2] = PAR_CV_DEST_1 + n;
        ids[offset+3] = PAR_MATRIX_VALUES + n;
    }
}

static int validEdit(const LxrComponentPreset *p, unsigned key, unsigned count)
{
    if (!p->hasEdit) return 1;
    if ((key > FX_KEY_OFFSET && key < ASP_PRESET_KEY) || p->count != count ||
        WIRE_VALUES + 2 * count >= EDIT_START || p->localTargets > 15) return 0;
    const uint8_t *e = p->edit;
    for (unsigned i = 0; i < EDIT_MATRIX; ++i)
        if (i != 6 && e[i] > (i == 4 ? 1 : 127)) return 0;
    if (e[6] >= getNumModTargets()) return 0;
    for (unsigned i = EDIT_MATRIX; i < LXR_COMPONENT_EDIT_SIZE; i += 4)
        if (e[i] >= 18 || e[i+1] > 100 || e[i+2] >= getNumModTargets() ||
            e[i+3] >= MATRIX_LIMIT || (e[i+3] && e[i+2])) return 0;
    return 1;
}

static int prepareEdit(const uint8_t *kit, unsigned slot, const LxrComponentPreset *p, uint8_t *edit)
{
    memcpy(edit, p->edit, LXR_COMPONENT_EDIT_SIZE);
    for (unsigned i = 6; i < LXR_COMPONENT_EDIT_SIZE; i += 4) {
        if (i != 6 && edit[i+1] && !Matrix_kit_target(kit, slot, edit[i+1]).label) return 0;
        const unsigned target = edit[i];
        if (!(p->localTargets & (1u << ((i-6)/4))) || voiceFromModTargValue(target) == slot + 1) continue;
        if (!voiceFromModTargValue(target)) return 0;
        edit[i] = getModTargetIdxFromGapIdx(slot, getModTargetGapIndex(target));
        if (!edit[i]) return 0;
    }
    return 1;
}

unsigned lxr_component_controls(const uint8_t *kit, LxrComponentKind kind, unsigned slot, uint16_t *ids)
{
    const unsigned key = lxr_component_key(kit, kind, slot);
    if (key >= KEY_LIMIT) return 0;
    Field fields[VALUE_CAPACITY];
    const unsigned count = layout(key, slot, fields);
    for (unsigned i = 0; i < count; ++i) ids[i] = fields[i].id;
    if (kind == LXR_COMPONENT_SOUND) {
        editIds(slot, rack_engine(kit, slot), ids + count);
        return count + LXR_COMPONENT_EDIT_SIZE;
    }
    return count;
}

static uint8_t capturedValue(const uint8_t *kit, LxrComponentKind kind, unsigned slot, const Field *field)
{
    const unsigned id = field->id;
    if (kind == LXR_COMPONENT_FX) {
        const uint8_t value = slot ? FxKit_get(kit, id) : kit[id];
        if (FxKit_isDelayStereo(kit, id)) return value <= DELAY_STEREO_MAX_MS ? value : 0;
        return FxKit_preview(FxKit_busId(1, FxKit_originalId(id)), value);
    }
    if (FilterEnvKit_control(id)) {
        const uint8_t value = FilterEnvKit_get(kit, id);
        return value <= field->max ? value : field->max;
    }
    const int techno = rack_techno_parameter_index(kit, id);
    if (techno >= 0) return rack_techno_edit_value(kit, id, techno);
    return kit[id] <= field->max ? kit[id] : field->max;
}

int lxr_component_capture(const uint8_t *kit, LxrComponentKind kind, unsigned slot, LxrComponentPreset *preset)
{
    const unsigned key = lxr_component_key(kit, kind, slot);
    const char *id = componentId(key);
    if (!preset || !id || strlen(id) >= sizeof(preset->id)) return 0;

    Field fields[VALUE_CAPACITY];
    LxrComponentPreset result = {0};
    result.count = layout(key, slot, fields);
    memcpy(result.id, id, strlen(id));
    const char *name = kind == LXR_COMPONENT_SOUND ? rack_instrument(rack_engine(kit, slot))->name : FxBus_module(key - FX_KEY_OFFSET)->name;
    const unsigned length = strlen(name);
    memcpy(result.name, name, length < sizeof(result.name) ? length : sizeof(result.name) - 1);
    for (unsigned i = 0; i < result.count; ++i)
        result.values[i] = capturedValue(kit, kind, slot, &fields[i]);
    if (kind == LXR_COMPONENT_SOUND) {
        uint16_t ids[LXR_COMPONENT_EDIT_SIZE];
        editIds(slot, rack_engine(kit, slot), ids);
        result.hasEdit = 1;
        for (unsigned i = 0; i < LXR_COMPONENT_EDIT_SIZE; ++i) result.edit[i] = kit[ids[i]];
        for (unsigned i = EDIT_MATRIX; i < LXR_COMPONENT_EDIT_SIZE; i += 4) {
            if (kit[PAR_MATRIX_TAG] != 'M') result.edit[i+3] = MATRIX_LEGACY;
            if (result.edit[i+3]) result.edit[i+2] = 0;
        }
        for (unsigned i = 6; i < LXR_COMPONENT_EDIT_SIZE; i += 4)
            if (voiceFromModTargValue(result.edit[i]) == slot + 1)
                result.localTargets |= 1u << ((i-6)/4);
        if (!validEdit(&result, key, result.count)) return 0;
    }
    *preset = result;
    return 1;
}

static int validValues(const LxrComponentPreset *preset, const Field *fields, unsigned count, unsigned key)
{
    if (!validEdit(preset, key, count)) return 0;
    /* Reverb presets before Size (3 controls) and before Low Cut (4). */
    const int legacy =
#ifdef FREAKIT_EURO_STANDARD
        (key == MH_ENGINE && (preset->count + 4u == count || preset->count + 3u == count)) ||
        (key == ASB_PRESET_KEY && (preset->count + 5u == count || preset->count + 3u == count || preset->count + 2u == count || preset->count + 1u == count)) ||
#endif
        (key == FX_KEY_OFFSET + FX_DELAY && preset->count == 5) ||
        (key == MH_ENGINE && (preset->count + 1u == count || preset->count + 2u == count)) ||
        (key == FX_KEY_OFFSET + FX_REVERB && (preset->count == 3 || preset->count == 4));
    if (preset->count != count && !legacy) return 0;
    if (key == ASP_PRESET_KEY) {
        const char *name = (const char *)(preset->values + count - ASP_ROOT_LENGTH);
        if (name[ASP_ROOT_LENGTH - 1] || (*name && !av_sample_valid_name(name))) return 0;
    }
    for (unsigned i = 0; i < preset->count; ++i)
        if (preset->values[i] < fields[i].min || preset->values[i] > fields[i].max) return 0;
    return 1;
}

int lxr_component_apply(uint8_t *kit, LxrComponentKind kind, unsigned slot, const LxrComponentPreset *preset)
{
    const unsigned key = lxr_component_key(kit, kind, slot);
    if (!preset || !matchesId(preset, componentId(key))) return 0;
    Field fields[VALUE_CAPACITY];
    const unsigned count = layout(key, slot, fields);
    uint8_t edit[LXR_COMPONENT_EDIT_SIZE];
    if (!validValues(preset, fields, count, key) ||
        (preset->hasEdit && !prepareEdit(kit, slot, preset, edit))) return 0;

#ifdef FREAKIT_SAFE
    for (unsigned i = 0; i < count && i < preset->count; ++i)
        if (!rack_value_allowed(kit, fields[i].id, preset->values[i])) return 0;
#endif
    if (kind == LXR_COMPONENT_SOUND && key == TKC_ENGINE) rack_upgrade_techno_core(kit, slot);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned id = fields[i].id;
        const uint8_t value = i < preset->count ? preset->values[i] :
#ifdef FREAKIT_EURO_STANDARD
            key == MH_ENGINE && (fields[i].tag == 1 + MH_OPEN_VOL || fields[i].tag == 1 + MH_CLOSED_VOL) ? 100 :
            key == ASB_PRESET_KEY && fields[i].tag == 1 + ASB_SUB ? ASB_SUB_CENTER :
            key == ASB_PRESET_KEY && fields[i].tag == 1 + ASB_SUSTAIN ? techno_kick_control(ASB_SUSTAIN_DISPLAY)->initial :
            key == ASB_PRESET_KEY && fields[i].tag == 1 + TK_TRANSIENT ? techno_kick_control(TK_TRANSIENT)->initial :
#endif
            (key == FX_KEY_OFFSET + FX_REVERB && i == 3 ? SEND_REVERB_DEFAULT_SIZE : 0);
        if (!FilterEnvKit_control(id)) {
            kit[id] = value;
        } else if (FilterEnvKit_get(kit, id) != value) {
            FilterEnvKit_set(kit, id, value);
        }
    }
    if (preset->hasEdit) {
        uint16_t ids[LXR_COMPONENT_EDIT_SIZE];
        editIds(slot, rack_engine(kit, slot), ids);
        for (unsigned i = 0; i < LXR_COMPONENT_EDIT_SIZE; ++i) {
            if (i >= EDIT_MATRIX && (i - EDIT_MATRIX) % 4 == 3) {
                if (edit[i]) Matrix_set(kit, ids[i] - PAR_MATRIX_VALUES, edit[i]);
                else if (kit[PAR_MATRIX_TAG] == 'M') kit[ids[i]] = MATRIX_LEGACY;
            } else kit[ids[i]] = edit[i];
        }
    }
    return 1;
}

static unsigned presetLayout(const LxrComponentPreset *preset, Field *fields, unsigned *key)
{
    unsigned length = 0;
    while (length < sizeof(preset->name) && preset->name[length]) {
        const unsigned char c = preset->name[length++];
        if (c < 32 || c > 126) return 0;
    }
    if (!length || length == sizeof(preset->name)) return 0;

    for (*key = 0; *key < KEY_LIMIT; ++*key) {
        if (!matchesId(preset, componentId(*key))) continue;
        const unsigned n = layout(*key, 0, fields);
        for (unsigned i = 0; i < n; ++i) {
            if (!fields[i].tag) return 0;
            for (unsigned j = 0; j < i; ++j)
                if (fields[i].tag == fields[j].tag) return 0;
        }
        return n;
    }
    return 0;
}

/* CRC-16/CCITT-FALSE with a little-endian wire checksum. */
static uint16_t wireCrc(const uint8_t *bytes, unsigned length)
{
    uint16_t crc = 0xffff;
    for (unsigned i = 0; i < length; ++i) {
        crc ^= (uint16_t)bytes[i] << 8;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}

int lxr_component_encode(uint8_t *bytes, const LxrComponentPreset *preset)
{
    if (!bytes || !preset) return 0;
    Field fields[VALUE_CAPACITY];
    unsigned key;
    unsigned n = presetLayout(preset, fields, &key);
    if (!n || !validValues(preset, fields, n, key)) return 0;
    memset(bytes, 0, LXR_COMPONENT_WIRE_SIZE);
    memcpy(bytes, "LXCP", 4);
    bytes[4] = preset->hasEdit ? SOUND_SCHEMA : SCHEMA;
    if (preset->hasEdit) {
        bytes[EDIT_START-1] = preset->localTargets;
        memcpy(bytes + EDIT_START, preset->edit, LXR_COMPONENT_EDIT_SIZE);
    }
    bytes[5] = preset->count;
    memcpy(bytes + WIRE_ID, preset->id, strlen(preset->id));
    memcpy(bytes + WIRE_NAME, preset->name, strlen(preset->name));
    for (unsigned i = 0; i < preset->count; ++i) {
        bytes[WIRE_VALUES + 2*i] = fields[i].tag;
        bytes[WIRE_VALUES + 2*i + 1] = preset->values[i];
    }
    const uint16_t crc = wireCrc(bytes, WIRE_CRC);
    bytes[WIRE_CRC] = crc & 0xff;
    bytes[WIRE_CRC + 1] = crc >> 8;
    return 1;
}

int lxr_component_decode(LxrComponentPreset *preset, const uint8_t *bytes, unsigned size)
{
    if (!preset || !bytes || (size != LXR_COMPONENT_WIRE_SIZE && size != LXR_COMPONENT_V1_SIZE) ||
        memcmp(bytes, "LXCP", 4) || (size == LXR_COMPONENT_V1_SIZE ? bytes[4] != 1 : (bytes[4] != SCHEMA && bytes[4] != SOUND_SCHEMA)) ||
        bytes[5] > VALUE_CAPACITY ||
        wireCrc(bytes, size-2) != (bytes[size-2] | (uint16_t)bytes[size-1] << 8)) return 0;

    LxrComponentPreset result = {0};
    result.count = bytes[5];
    if (bytes[4] == SOUND_SCHEMA) {
        result.hasEdit = 1;
        result.localTargets = bytes[EDIT_START-1];
        memcpy(result.edit, bytes + EDIT_START, LXR_COMPONENT_EDIT_SIZE);
    }
    memcpy(result.id, bytes + WIRE_ID, sizeof(result.id));
    memcpy(result.name, bytes + WIRE_NAME, sizeof(result.name) - 1);
    Field fields[VALUE_CAPACITY];
    unsigned key;
    unsigned n = presetLayout(&result, fields, &key);
    if (!n || result.count > n) return 0;
    if (bytes[4] == 1) {
        memcpy(result.values, bytes + WIRE_VALUES, result.count);
    } else {
        /* Only the legacy layouts accepted by validValues may omit trailing fields. */
        uint8_t seen[VALUE_CAPACITY] = {0};
        for (unsigned i = 0; i < result.count; ++i) {
            unsigned j = 0;
            while (j < result.count && fields[j].tag != bytes[WIRE_VALUES + 2*i]) ++j;
            if (j == result.count || seen[j]) return 0;
            seen[j] = 1;
            result.values[j] = bytes[WIRE_VALUES + 2*i + 1];
        }
    }
    if (!validValues(&result, fields, n, key)) return 0;
    *preset = result;
    return 1;
}

/* Listing reads just the header. Audition still checks length, identity, all
   values and the full CRC before changing the kit. */
int lxr_component_read_name(char name[17], const char *id, const uint8_t *header)
{
    const unsigned idLength = strlen(id);
    if (memcmp(header, "LXCP", 4) || (header[4] != 1 && header[4] != SCHEMA && header[4] != SOUND_SCHEMA) || header[5] > VALUE_CAPACITY ||
        idLength >= WIRE_NAME - WIRE_ID || header[WIRE_ID + idLength] ||
        memcmp(header + WIRE_ID, id, idLength)) return 0;
    unsigned length = 0;
    while (length < 16 && header[WIRE_NAME + length]) {
        const unsigned char c = header[WIRE_NAME + length];
        if (c < 32 || c > 126) return 0;
        ++length;
    }
    if (!length) return 0;
    memcpy(name, header + WIRE_NAME, length);
    name[length] = 0;
    return 1;
}
