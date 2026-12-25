#include "Performance/DuckKit.h"
#include "Performance/OutputFx.h"
/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/SceneWire.h"
#include "SceneMap.h"
#include "Parameters.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/FxBus.h"
#include "menu/menu.h"
#include <string.h>

/* Version 1 binds the existing .snd parameter byte IDs to the rack/FX module IDs.
   Preserve those assignments when adding parameters or modules. */
static int numeric(unsigned id)
{
    switch (parameter_dtypes[id] & 0xff) {
    case DTYPE_0B127: case DTYPE_0B255: case DTYPE_0B100:
    case DTYPE_PM63: case DTYPE_PM100: case DTYPE_NOTE_NAME:
    case DTYPE_0B15: case DTYPE_1B16: case DTYPE_1B64:
        return 1;
    default:
        return 0;
    }
}

static int inRange(unsigned id, unsigned first, unsigned last)
{
    return id >= first && id <= last;
}

int duck_depth_parameter(unsigned id)
{
    return id >= PAR_DUCK_DEPTH && id < PAR_DUCK_DEPTH + DUCK_TARGET_COUNT;
}

void lxr_scene_map(const uint8_t *kit, int8_t *map)
{
    memset(map, -1, END_OF_SOUND_PARAMETERS);
    for (unsigned channel = 0; channel < 6; ++channel) {
        const unsigned engine = rack_engine(kit, channel);
        const int module = engine + 1;
        for (unsigned control = 0; control < 35; ++control) {
            const int id = rack_parameter(channel, engine, control);
            if (id < 0 || inRange(id, PAR_AUDIO_OUT1, PAR_AUDIO_OUT6)) continue;
#ifdef FREAKIT_SAFE
            if (engine == ACP_ENGINE && control < ACP_COUNT &&
                !rack_acp_control_active(kit, channel, control)) continue;
#endif
            if (id >= PAR_RACK_VALUES && id < PAR_FX_KIT_TAG) {
                if (engine == MH_ENGINE && control == MH_SOURCE) continue;
                unsigned display = control;
#ifdef FREAKIT_EURO_STANDARD
                if (engine == ASB_ENGINE) display = asb_display_index(control);
#endif
                if (techno_kick_is_engine(engine) && techno_kick_option(display, 0)) continue;
                if (engine < 6) {
                    const int templateId = rack_template_parameter(engine, control);
                    if (templateId < 0 || !numeric(templateId)) continue;
                }
            } else if (!numeric(id)) {
                continue;
            }
            map[id] = module;
        }
        const int drive = rack_mixer_drive_parameter(channel, engine);
        if (drive >= 0) map[drive] = module;
    }

    /* These controls keep the same meaning when an instrument is reassigned. */
    map[PAR_PAN1] = map[PAR_PAN2] = map[PAR_PAN3] = 0;
    map[PAR_PAN4] = map[PAR_PAN5] = map[PAR_PAN6] = 0;
    for (unsigned i = 0; i < 6; ++i) {
        map[PAR_VOL1 + i] = 0;
        map[PAR_VOICE_DECIMATION1 + i] = 0;
        map[PAR_FREQ_LFO1 + i] = 0;
        map[PAR_AMOUNT_LFO1 + i] = 0;
        map[PAR_OFFSET_LFO1 + i] = 0;
        map[PAR_VELO_MOD_AMT_1 + i] = 0;
    }
    for (unsigned id = PAR_FILTER_ENV_VALUES; id < PAR_MATRIX_TAG; ++id) map[id] = 0;
    for (unsigned id = PAR_CUTOFF_OFFSET_VALUES; id < PAR_PERF_FX_TAG; ++id) map[id] = 0;
    if (MasterFxKit_has(kit)) {
        for (unsigned slot = 0; slot < LXR_MASTER_SLOTS; ++slot) {
            const unsigned type = MasterFxKit_type(kit, slot);
            if (type != LXR_MASTER_OFF && lxr_master_fx_definition(type))
                map[PAR_MASTER_FX_VALUE + slot] = 64 + type;
        }
    } else {
        for (unsigned id = PAR_PERF_FX_DJF; id <= PAR_PERF_FX_CRS; ++id) map[id] = 0;
    }
    for (unsigned i = 0; i < DUCK_TARGET_COUNT; ++i) map[PAR_DUCK_DEPTH + i] = 0;
    for (unsigned i = 0; i < 3; ++i) map[MasterFxKit_fixed_id(i)] = 0;
#if defined(FREAKIT_SAFE) && FREAKIT_SAFE < 3
    map[PAR_DUCK_MASTER_DEPTH] = -1;
#endif
    map[PAR_VOICE_DECIMATION_ALL] = 0;
    for (unsigned i = PAR_CV_MOD_AMT_1; i <= PAR_CV_MOD_AMT_18; ++i) map[i] = 0;

    static const unsigned send[] = {PAR_SEND_A, PAR_SEND_B, PAR_SEND_C};
    static const unsigned level[] = {PAR_FX_A_RETURN, PAR_FX_B_RETURN, PAR_FX_C_RETURN};
    const int extended = FxKit_hasExtension(kit);
    const int third = extended && FxKit_hasThird(kit);
    for (unsigned bus = 0; bus < 3; ++bus) {
        if ((bus == 1 && !extended) || (bus == 2 && !third)) continue;
#ifdef FREAKIT_SAFE
        if (bus == 2) continue;
#endif
        if (extended) {
            for (unsigned i = 0; i < 6; ++i) map[send[bus] + i] = 0;
            map[level[bus]] = 0;
        }
        const unsigned type = kit[FxKit_busId(bus, PAR_FX_TYPE)];
        const FxModule *fx = FxBus_module(type);
        if (!fx || type == FX_OFF) continue;
        if (!bus || FxKit_hasDirect(kit)) map[FxKit_mixId(bus)] = 32 + type;
        for (unsigned i = 0; i < FX_MODULE_MAX_CONTROLS; ++i) {
            const unsigned id = fx->controls[i].id;
            if (inRange(id, PAR_FX_P1, PAR_FX_P4))
                map[FxKit_busId(bus, id)] = 32 + type;
        }
    }
}

/* Only the rack, send format/types and master slot types affect the map. */
int lxr_scene_refresh_map(SceneMap *cache, const uint8_t *kit)
{
    uint8_t layout[sizeof(cache->layout)];
    for (unsigned i = 0; i < 6; ++i) layout[i] = rack_engine(kit, i);
#ifdef FREAKIT_EURO_STANDARD
    /* ACP and ASN share the engine ID, but have different scene targets. */
    for (unsigned i = 0; i < 6; ++i)
        if (layout[i] == ACP_ENGINE && kit[PAR_RACK_VALUES + i*32 + ACP_SNARE_MIX])
            layout[i] |= 0x80;
#endif
    for (unsigned i = 0; i < 3; ++i) layout[6 + i] = kit[FxKit_busId(i, PAR_FX_TYPE)];
    layout[9] = FxKit_hasExtension(kit);
    layout[10] = FxKit_hasThird(kit);
    layout[11] = FxKit_hasDirect(kit);
    layout[12] = MasterFxKit_has(kit);
    for (unsigned i = 0; i < LXR_MASTER_SLOTS; ++i) layout[13 + i] = MasterFxKit_type(kit, i);
    if (cache->valid && !memcmp(cache->layout, layout, sizeof(layout))) return 0;
    lxr_scene_map(kit, cache->modules);
    memcpy(cache->layout, layout, sizeof(layout));
    cache->valid = 1;
    return 1;
}

LxrScene *lxr_scene_at(LxrSceneBank *bank, unsigned index)
{
    return bank && index < LXR_SCENE_COUNT ? &bank->scenes[index] : NULL;
}

int lxr_scene_module(const uint8_t *kit, unsigned parameter)
{
    if (!kit || parameter >= END_OF_SOUND_PARAMETERS) return -1;
    int8_t map[END_OF_SOUND_PARAMETERS];
    lxr_scene_map(kit, map);
    return map[parameter];
}

static unsigned lowerBound(const LxrScene *scene, unsigned parameter)
{
    unsigned lo = 0, hi = scene->count;
    while (lo < hi) {
        const unsigned mid = lo + (hi - lo) / 2;
        if (scene->entries[mid].parameter < parameter) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

const LxrSceneEntry *lxr_scene_find(const LxrScene *scene, unsigned parameter)
{
    if (!scene || scene->count > LXR_SCENE_MAX_ENTRIES) return NULL;
    const unsigned i = lowerBound(scene, parameter);
    return i < scene->count && scene->entries[i].parameter == parameter ? &scene->entries[i] : NULL;
}

int lxr_scene_has(const LxrScene *scene, unsigned parameter)
{
    return lxr_scene_find(scene, parameter) != NULL;
}

int lxr_scene_set(LxrScene *scene, unsigned parameter, unsigned module, unsigned target)
{
    if (!scene || scene->count > LXR_SCENE_MAX_ENTRIES || parameter >= END_OF_SOUND_PARAMETERS ||
        module > 127 || target > UINT8_MAX) return 0;
    const unsigned i = lowerBound(scene, parameter);
    if (i == scene->count || scene->entries[i].parameter != parameter) {
        if (scene->count == LXR_SCENE_MAX_ENTRIES) return 0;
        memmove(&scene->entries[i + 1], &scene->entries[i],
                (scene->count - i) * sizeof(scene->entries[0]));
        ++scene->count;
    }
    scene->entries[i] = (LxrSceneEntry){.parameter=parameter, .module=module, .target=target};
    return 1;
}

int lxr_scene_entry_valid(const LxrSceneEntry *entry, const int8_t *map)
{
    return entry->parameter < END_OF_SOUND_PARAMETERS &&
        map[entry->parameter] == entry->module && !LXR_ENTRY_MODE(entry) && !LXR_ENTRY_RESERVED(entry);
}

unsigned lxr_scene_filter(LxrScene *scene, const uint8_t *kit)
{
    int8_t map[END_OF_SOUND_PARAMETERS];
    lxr_scene_map(kit, map);
    unsigned count = 0;
    const unsigned original = scene->count;
    for (unsigned i = 0; i < original && i < LXR_SCENE_MAX_ENTRIES; ++i)
        if (lxr_scene_entry_valid(&scene->entries[i], map)) scene->entries[count++] = scene->entries[i];
    scene->count = count;
    return original - count;
}

static uint32_t checksum(const uint8_t *data, size_t count)
{
    return ~sceneWireUpdate(UINT32_MAX, data, count);
}

size_t lxr_scene_encode(const LxrSceneBank *bank, uint8_t *out, size_t capacity)
{
    size_t size = sizeof(sceneWireHeader) + 4;
    for (unsigned slot = 0; slot < LXR_SCENE_COUNT; ++slot) {
        if (bank->scenes[slot].count > LXR_SCENE_MAX_ENTRIES) return 0;
        size += LXR_SCENE_NAME + 2 + bank->scenes[slot].count * 6;
    }
    if (size > capacity) return 0;
    memcpy(out, sceneWireHeader, sizeof(sceneWireHeader));
    uint8_t *p = out + sizeof(sceneWireHeader);
    for (unsigned slot = 0; slot < LXR_SCENE_COUNT; ++slot) {
        const LxrScene *scene = &bank->scenes[slot];
        memcpy(p, scene->name, LXR_SCENE_NAME);
        p[LXR_SCENE_NAME - 1] = 0;
        p += LXR_SCENE_NAME;
        sceneWrite16(p, scene->count);
        p += 2;
        for (unsigned i = 0; i < scene->count; ++i, p += 6) {
            const LxrSceneEntry *entry = &scene->entries[i];
            sceneWrite16(p, entry->parameter);
            p[2] = entry->module;
            p[3] = entry->target;
            p[4] = LXR_ENTRY_MODE(entry);
            p[5] = LXR_ENTRY_RESERVED(entry);
        }
    }
    const uint32_t crc = checksum(out, p - out);
    sceneWrite16(p, crc);
    sceneWrite16(p + 2, crc >> 16);
    return size;
}

int lxr_scene_decode(LxrSceneBank *bank, const uint8_t *data, size_t size)
{
    if (size < sizeof(sceneWireHeader) + 4 || size > LXR_SCENE_WIRE_MAX ||
        memcmp(data, sceneWireHeader, sizeof(sceneWireHeader))) return 0;
    const uint8_t *end = data + size - 4;
    const uint32_t crc = sceneRead16(end) | (uint32_t)sceneRead16(end + 2) << 16;
    if (checksum(data, size - 4) != crc) return 0;

    /* Validate before committing so corrupt data leaves the loaded bank intact. */
    const unsigned passes = bank ? 2 : 1;
    for (unsigned pass = 0; pass < passes; ++pass) {
        const uint8_t *p = data + sizeof(sceneWireHeader);
        for (unsigned slot = 0; slot < LXR_SCENE_COUNT; ++slot) {
            if (end - p < LXR_SCENE_NAME + 2) return 0;
            const unsigned count = sceneRead16(p + LXR_SCENE_NAME);
            if (count > LXR_SCENE_MAX_ENTRIES || end - p < LXR_SCENE_NAME + 2 + (ptrdiff_t)count * 6)
                return 0;
            LxrScene *scene = bank ? &bank->scenes[slot] : NULL;
            if (pass) {
                memcpy(scene->name, p, LXR_SCENE_NAME);
                scene->name[LXR_SCENE_NAME - 1] = 0;
                scene->count = count;
            }
            p += LXR_SCENE_NAME + 2;
            unsigned previous = 0;
            for (unsigned i = 0; i < count; ++i, p += 6) {
                const unsigned id = sceneRead16(p);
                if (SCENE_ENTRY_INVALID(id, p, i, previous)) return 0;
                previous = id;
                if (pass) scene->entries[i] = (LxrSceneEntry){.parameter=id, .module=p[2], .target=p[3]};
            }
        }
        if (p != end) return 0;
    }
    return 1;
}

uint8_t lxr_scene_interpolate(uint8_t base, uint8_t target, unsigned permille)
{
    if (permille >= LXR_SCENE_FULL) return target;
    return (base * (LXR_SCENE_FULL - permille) + target * permille + LXR_SCENE_FULL / 2) / LXR_SCENE_FULL;
}

unsigned lxr_scene_cv(float normalized, unsigned bipolar, unsigned inverted)
{
    float value = bipolar ? normalized : normalized * 2.f - 1.f;
    if (value < 0.f) value = 0.f;
    if (value > 1.f) value = 1.f;
    if (inverted) value = 1.f - value;
    return (unsigned)(value * LXR_SCENE_FULL + .5f);
}

size_t lxr_kit_finish(uint8_t *file, size_t base, size_t scenes)
{
    if (!file || base < SCENE_BASE_MIN || base > SCENE_BASE_MAX ||
        !lxr_scene_decode(NULL, file + 8 + base, scenes)) return 0;
    memcpy(file, LXR_KIT_MAGIC, 4);
    sceneWrite16(file+4, base);
    sceneWrite16(file+6, 0);
    size_t n = 8 + base + scenes;
    uint32_t crc = checksum(file, n);
    sceneWrite16(file+n, crc);
    sceneWrite16(file+n+2, crc >> 16);
    return n + 4;
}

size_t lxr_kit_validate(const uint8_t *file, size_t size)
{
    if (!file || size < 12 || size > LXR_KIT_WIRE_MAX ||
        memcmp(file, LXR_KIT_MAGIC, 4) || sceneRead16(file+6)) return 0;
    size_t base = sceneRead16(file+4);
    if (base < SCENE_BASE_MIN || base > SCENE_BASE_MAX || base > size - 12) return 0;
    uint32_t crc = sceneRead16(file+size-4) | (uint32_t)sceneRead16(file+size-2) << 16;
    return checksum(file, size-4) == crc &&
           lxr_scene_decode(NULL, file+8+base, size-12-base) ? base : 0;
}
