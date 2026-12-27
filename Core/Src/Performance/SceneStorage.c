/* SPDX-License-Identifier: GPL-3.0-only */
#include "Performance/SceneStorage.h"
#include "Preset/SdName.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "Performance/Runtime.h"
#include "Performance/OutputFx.h"
#include "Soundengine/FxBus.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/ReturnSends.h"
#include "Performance/DuckKit.h"
#if !defined(LXR_HOST_INSTANCES)
#include "Soundengine/config.h"
#include "main.h"
#endif
#include "Performance/RandomizerDevice.h"
#include "Preset/PresetManager.h"
#include "menu/menu.h"


static LxrSceneBank current, clipboard;
static unsigned copied;
static uint8_t reference[END_OF_SOUND_PARAMETERS];
#if defined(FREAKIT_EURO_RAM) && !defined(LXR_HOST_INSTANCES)
#include "Performance/ForegroundScratch.h"
_Alignas(32) LxrForegroundScratch lxr_foreground_scratch;
#define wire lxr_foreground_scratch.kit
#else
static uint8_t wire[LXR_KIT_WIRE_MAX] __attribute__((aligned(4)));
#endif
static uint32_t savedCRC;
static int scenesChanged;

const LxrSceneBank *lxr_scene_current_bank(void) { return &current; }
const uint8_t *lxr_scene_reference_kit(void) { return reference; }

static uint32_t sceneCRC(void)
{
    size_t n = lxr_scene_encode(&current, wire, sizeof wire);
    uint32_t crc = 0;
    if (n) memcpy(&crc, wire+n-4, 4);
    return crc;
}

void lxr_scene_saved(const uint8_t *base)
{
    return_send_saved();
    memcpy(reference, base, sizeof reference);
    savedCRC = sceneCRC();
    scenesChanged = 0;
}

int lxr_kit_dirty(void)
{
    return scenesChanged || return_send_dirty() || memcmp(reference, activeParameters, sizeof reference);
}

static void activateKit(const uint8_t *data, size_t size, const uint8_t *base, const uint8_t *returns)
{
    lxr_perf_reset();
    /* Consume the FXR1 tail before lxr_scene_saved reuses wire for the CRC. */
    return_send_load(returns);
    if (!data || !lxr_scene_decode(&current, data, size)) memset(&current, 0, sizeof current);
    lxr_scene_saved(base);
}

void lxr_scene_activateEmbedded(const uint8_t *data, size_t size, const uint8_t *base)
{
    activateKit(data, size, base, NULL);
}

void lxr_scene_activate(const uint8_t *base)
{
    lxr_scene_activateEmbedded(NULL, 0, base);
}

_Static_assert(8 + PAR_CV_DEST_1 == 255, "Factory kit layout changed");

static FRESULT readWire(const char *path, UINT *n)
{
    FIL f;
    FRESULT r = f_open(&f, path, FA_READ);
    if (r != FR_OK) return r;
    const size_t size = f_size(&f);
    if (size > sizeof wire || size < 8 + PAR_CV_DEST_1) r = FR_INVALID_OBJECT;
    else r = f_read(&f, wire, size, n);
    FRESULT closed = f_close(&f);
    if (r != FR_OK) return r;
    return *n == size ? closed : FR_DISK_ERR;
}

static int requiresDocument(const char *path)
{
    const char *ext = strrchr(path, '.');
    return ext && lxr_sd_equal(ext, ".FKT");
}

FRESULT lxr_kit_stored_name(const char *path, char name[8], int *native)
{
    UINT n = 0;
    FRESULT result = readWire(path, &n);
    if (result != FR_OK) return result;
    *native = lxr_kit_validate(wire, n) != 0;
    if (!*native && requiresDocument(path)) return FR_INVALID_OBJECT;
    memcpy(name, wire + (*native ? 8 : 0), 8);
    return FR_OK;
}

FRESULT lxr_kit_read(const char *path, uint8_t *kit, char *name, int activate)
{
    UINT n = 0;
    FRESULT r = readWire(path, &n);
    if (r != FR_OK) return r;
    const size_t base = lxr_kit_validate(wire, n);
    if (!base) {
        if (requiresDocument(path)) return FR_INVALID_OBJECT;
        /* Factory Eurorack files end before the CV matrix (8 + 247 bytes).
           Later raw kits include the matrix or a tagged LXR1 extension. */
        const unsigned payload = n - 8;
        const int stock = payload == PAR_CV_DEST_1 || n == INIT_KIT_SIZE || payload == PAR_RACK_TAG;
        const int rack = payload >= PAR_FX_KIT_TAG && payload <= END_OF_SOUND_PARAMETERS &&
                         !memcmp(wire + 8 + PAR_RACK_TAG, "LXR1", 4);
        if (!stock && !rack && payload != END_OF_SOUND_PARAMETERS) return FR_INVALID_OBJECT;
        /* Never fall back to raw decoding for a truncated FK01 document. */
        if (!memcmp(wire, "FK01", 4) && !wire[6] && !wire[7] && (wire[4] | wire[5]<<8) >= 8 + PAR_RACK_TAG)
            return FR_INVALID_OBJECT;
    }
    const uint8_t *raw = wire + (base ? 8 : 0);
    unsigned count = (base ? base : n) - 8;
    if (!rack_kit_allowed(raw + 8, count)) return LXR_KIT_LIMIT;
    const uint8_t *returns = NULL;
    if (base && count >= PAR_FILTER_ENV_TAG + RETURN_SEND_BYTES &&
        count <= END_OF_SOUND_PARAMETERS + RETURN_SEND_BYTES &&
        !memcmp(raw + base - RETURN_SEND_BYTES, "FXR1", 4)) {
        const unsigned prefix = count - RETURN_SEND_BYTES;
#ifdef FREAKIT_SAFE
        /* Reject unsupported feedback before touching the destination kit. */
        if (!rack_returns_allowed(raw + base - RETURN_SEND_BYTES + 4)) return LXR_KIT_LIMIT;
#endif
        memset(kit, 0, END_OF_SOUND_PARAMETERS);
        memcpy(kit, raw + 8, prefix);
        if (prefix == END_OF_SOUND_PARAMETERS || prefix == FxKit_size(kit)) {
            returns = raw + base - RETURN_SEND_BYTES;
            count = prefix;
        }
    }
    if (count > END_OF_SOUND_PARAMETERS) count = END_OF_SOUND_PARAMETERS;
    memcpy(name, raw, 8);
    memset(kit, 0, END_OF_SOUND_PARAMETERS);
    memcpy(kit, raw+8, count);
    FxKit_clearInvalid(kit, count);
    MasterFxKit_materialize(kit);
    if (activate) activateKit(base ? raw+base : NULL, base ? n-base-12 : 0, kit, returns);
    return FR_OK;
}

FRESULT lxr_kit_stage(const char *path, const uint8_t *kit, const char *name)
{
    if (!rack_kit_allowed(kit, END_OF_SOUND_PARAMETERS)) return LXR_KIT_LIMIT;
    size_t base = 8 + END_OF_SOUND_PARAMETERS;
    memcpy(wire+8, name, 8);
    memcpy(wire+16, kit, END_OF_SOUND_PARAMETERS);
    _Static_assert(8 + END_OF_SOUND_PARAMETERS + RETURN_SEND_BYTES <= 2048, "FK01 kit limit");
    if (return_send_store(wire + 8 + base)) {
        /* Mark the full parameter prefix for the editor's FXR1 locator. */
        if (FxKit_size(kit) < END_OF_SOUND_PARAMETERS)
            duck_kit_set_source(wire + 16, duck_kit_source(kit));
        base += RETURN_SEND_BYTES;
    }
    size_t n = lxr_scene_encode(&current, wire+8+base, LXR_SCENE_WIRE_MAX);
    n = lxr_kit_finish(wire, base, n);
    if (!n) return FR_INVALID_OBJECT;
    uint8_t expected[4];
    memcpy(expected, wire+n-4, 4);
    FIL file;
    const char *ext = strrchr(path, '.');
    const BYTE mode = ext && lxr_sd_equal(ext, ".KNE") ? FA_CREATE_NEW : FA_CREATE_ALWAYS;
    FRESULT r = f_open(&file, path, FA_WRITE | mode);
    if (r != FR_OK) return r;
    UINT count = 0;
    r = f_write(&file, wire, n, &count);
    if (r == FR_OK && count != n) r = FR_DISK_ERR;
    if (r == FR_OK) r = f_sync(&file);
    FRESULT closed = f_close(&file);
    if (r != FR_OK) return r;
    if (closed != FR_OK) return closed;
    r = readWire(path, &count);
    if (r != FR_OK) return r;
    return n == count && !memcmp(expected, wire+n-4, 4) && lxr_kit_validate(wire, n) ? FR_OK : FR_DISK_ERR;
}

void lxr_scene_commit(unsigned index, const LxrScene *scene)
{
    if (index >= LXR_SCENE_COUNT) return;
    lxr_perf_mutating(1);
    if (scene) current.scenes[index] = *scene;
    else memset(&current.scenes[index], 0, sizeof(LxrScene));
    lxr_perf_mutating(0);
    scenesChanged = sceneCRC() != savedCRC;
}

FRESULT lxr_scene_copy(unsigned index)
{
    if (index >= LXR_SCENE_COUNT || !current.scenes[index].count) return FR_INVALID_OBJECT;
    clipboard.scenes[0] = current.scenes[index];
    copied = 1;
    return FR_OK;
}

FRESULT lxr_scene_copy_all(void)
{
    clipboard = current;
    copied = LXR_SCENE_COUNT;
    return FR_OK;
}

FRESULT lxr_scene_paste(unsigned index)
{
    if (copied != 1) return FR_NO_FILE;
    lxr_scene_commit(index, clipboard.scenes);
    return FR_OK;
}

FRESULT lxr_scene_clear(unsigned index)
{
    lxr_scene_commit(index, NULL);
    return FR_OK;
}

static FRESULT replaceAll(int paste)
{
    if (paste && copied != LXR_SCENE_COUNT) return FR_NO_FILE;
    lxr_perf_mutating(1);
    if (paste) current = clipboard;
    else memset(&current, 0, sizeof current);
    lxr_perf_mutating(0);
    scenesChanged = sceneCRC() != savedCRC;
    return FR_OK;
}

FRESULT lxr_scene_clear_all(void) { return replaceAll(0); }
FRESULT lxr_scene_paste_all(void) { return replaceAll(1); }
