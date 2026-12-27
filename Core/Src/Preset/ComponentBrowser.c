/* SPDX-License-Identifier: GPL-3.0-only */
#include "Preset/ComponentBrowser.h"

#include "Parameters.h"
#include "Soundengine/FxBus.h"
#include "Performance/RandomizerDevice.h"
#include "Preset/ComponentBank.h"
#include "Preset/PresetManager.h"
#include "Soundengine/MIDI/MidiParser.h"
#include "Soundengine/config.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "main.h"
#include "frontPanelParser_ui.h"
#include "menu/menu.h"
#include <stdio.h>
#include <string.h>

enum BrowserPage { CLOSED, FX_TYPE, BANKS, LIST, SAVE_SLOT, NAME, OVERWRITE, SAVED };
enum { DWELL_MS = 180, NO_ITEM = UINT16_MAX, MODULE_KEYS = 17 };

typedef struct {
    uint16_t item;
    uint8_t bank;
} Position;

static struct {
    enum BrowserPage page;
    LxrComponentKind kind;
    uint8_t slot, fxType, key, bank, heardBank, nameCursor, saving, pending, previewing;
    uint8_t nameEditing, namePots[3], itemAvailable, saveOccupied, previewEdit;
    uint16_t item, count, heardItem, saveItem;
    uint32_t moved;
    const char *status;
    const char *engineCode;
    char name[17], heading[17];
    LxrComponentPreset saved;
    uint8_t original[END_OF_SOUND_PARAMETERS];
    uint8_t changed[(END_OF_SOUND_PARAMETERS + 7) / 8];
    uint8_t parameters[(END_OF_SOUND_PARAMETERS + 7) / 8];
} browser;
enum { NAME_OK = MENU_SAVE_NAME_LENGTH };
static Position recent[2][MODULE_KEYS];
static uint32_t previewRevision;

static unsigned limit_position(unsigned current, int increment, unsigned count)
{
    const int next = (int)current + increment;
    if (!count || next < 0) return 0;
    return (unsigned)next < count ? (unsigned)next : count - 1;
}

static int bit_is_set(const uint8_t *bits, unsigned index)
{
    return (bits[index / 8] >> (index % 8)) & 1;
}

static void disk_begin(void)
{
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
    HAL_TIM_Base_Start_IT(&htim2);
#endif
}

static void disk_end(void)
{
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
    HAL_TIM_Base_Stop_IT(&htim2);
#endif
}

int lxr_component_browser_masks(unsigned parameter)
{
    return browser.previewing && parameter < END_OF_SOUND_PARAMETERS &&
           bit_is_set(browser.parameters, parameter);
}

uint32_t lxr_component_browser_revision(void)
{
    return previewRevision;
}

static void apply_legacy_parameters(int audition)
{
    const unsigned limit = PAR_RACK_TAG < 256 ? PAR_RACK_TAG : 256;
    for (unsigned id = 0; id < limit; ++id) {
        if (!bit_is_set(browser.parameters, id)) continue;
        const uint8_t morph = audition ? 0 : preset_morphValue;
        MidiMsg msg = {0};
        msg.status = id < 128 ? MIDI_CC : CC_2;
        msg.data1 = id < 128 ? id + 1 : id - 128;
        msg.data2 = morph ? preset_getMorphValue(id, morph) : activeParameters[id];
        midiParser_ccHandler(msg, 1, 0, 0.f);
    }
}

static void set_preview_controls(const uint8_t *kit, int hasEdit)
{
    uint16_t ids[LXR_COMPONENT_MAX_CONTROLS];
    unsigned count = lxr_component_controls(kit, browser.kind, browser.slot, ids);
    if (browser.kind == LXR_COMPONENT_SOUND && !hasEdit) count -= LXR_COMPONENT_EDIT_SIZE;
    memset(browser.parameters, 0, sizeof(browser.parameters));
    for (unsigned i = 0; i < count; ++i)
        browser.parameters[ids[i] / 8] |= 1u << (ids[i] % 8);
    if (browser.kind == LXR_COMPONENT_FX && browser.slot == 0)
        browser.parameters[PAR_FX_TYPE / 8] |= 1u << (PAR_FX_TYPE % 8);
    browser.previewEdit = hasEdit;
}

static int apply_preview(const LxrComponentPreset *preset)
{
    uint8_t candidate[END_OF_SOUND_PARAMETERS];
    memcpy(candidate, activeParameters, sizeof(candidate));
    for (unsigned i = 0; i < sizeof(candidate); ++i)
        if (bit_is_set(browser.changed, i)) candidate[i] = browser.original[i];
    if (browser.kind == LXR_COMPONENT_FX &&
        !lxr_component_select_fx(candidate, browser.slot, browser.fxType)) return 0;
    if (!lxr_component_apply(candidate, browser.kind, browser.slot, preset)) return 0;

    for (unsigned i = 0; i < sizeof(candidate); ++i) {
        const unsigned bit = 1u << (i % 8);
        const uint8_t before = bit_is_set(browser.changed, i) ? browser.original[i] : activeParameters[i];
        browser.changed[i / 8] &= (uint8_t)~bit;
        if (candidate[i] != before) {
            browser.original[i] = before;
            browser.changed[i / 8] |= bit;
        }
    }
    /* A legacy audition leaves the kit's mix and modulation under scene control.
       Restore the previous EDIT values before releasing their preview mask. */
    if (preset->hasEdit && !browser.previewEdit) set_preview_controls(candidate, 1);
    memcpy(activeParameters, candidate, sizeof(candidate));
    apply_legacy_parameters(1);
    if (!preset->hasEdit && browser.previewEdit) set_preview_controls(candidate, 0);
    browser.previewing = 1;
    ++previewRevision;
    return 1;
}

static void close_browser(int restore)
{
    if (browser.previewing) {
        if (restore) {
            for (unsigned i = 0; i < END_OF_SOUND_PARAMETERS; ++i)
                if (bit_is_set(browser.changed, i)) activeParameters[i] = browser.original[i];
        } else if (browser.kind == LXR_COMPONENT_SOUND) {
            lxr_random_device_forget_voice(browser.slot);
        }
        browser.previewing = 0;
        ++previewRevision;
        apply_legacy_parameters(0);
    }
    browser.page = CLOSED;
}

static int slot_missing(FRESULT result)
{
    return result == FR_NO_FILE || result == FR_NO_PATH;
}

static void move_to_item(unsigned item)
{
    browser.item = item;
    browser.status = NULL;
    browser.name[0] = 0;
    browser.pending = browser.itemAvailable = 0;
    if (!browser.count) return;

    disk_begin();
    const FRESULT result = lxr_component_bank_name(browser.saved.id, browser.bank, item, browser.name);
    disk_end();
    browser.pending = browser.itemAvailable = result == FR_OK;
    browser.moved = HAL_GetTick();
    if (result == FR_OK) recent[browser.kind][browser.key] = (Position){item, browser.bank};
    else if (!slot_missing(result)) browser.status = result == LXR_SLOT_COLLISION ? "Slot conflict" :
        result == FR_INVALID_OBJECT ? "Preset invalid" : "SD read error";
}

static int read_bank_span(unsigned *first)
{
    unsigned count = 0;
    disk_begin();
    const FRESULT result = lxr_component_bank_span(browser.saved.id, browser.bank, first, &count);
    disk_end();
    browser.count = count;
    browser.status = result == FR_OK ? NULL : "SD unavailable";
    return result == FR_OK;
}

static void enter_list(void)
{
    const Position last = recent[browser.kind][browser.key];
    browser.page = LIST;
    browser.pending = browser.itemAvailable = 0;
    browser.name[0] = 0;
    unsigned first;
    if (read_bank_span(&first)) {
        const unsigned item = last.bank == browser.bank && last.item >= first && last.item < browser.count
            ? last.item : first;
        move_to_item(item);
        if (!browser.itemAvailable && !browser.status && item != first) move_to_item(first);
    }
}

static void select_save_slot(unsigned item)
{
    browser.saveItem = item;
    browser.name[0] = 0;
    browser.status = NULL;
    disk_begin();
    const FRESULT result = lxr_component_bank_name(browser.saved.id, browser.bank, item, browser.name);
    disk_end();
    browser.saveOccupied = result == FR_OK;
    if (result == LXR_SLOT_COLLISION) { browser.status = "Slot conflict"; return; }
    if (!browser.saveOccupied && !slot_missing(result)) browser.status = "SD read error";
}

static void begin_name(void)
{
    if (!browser.name[0]) memcpy(browser.name, "PRESET  ", NAME_OK + 1);
    else {
        const size_t length = strlen(browser.name);
        for (unsigned i = (unsigned)length; i < NAME_OK; ++i) browser.name[i] = ' ';
        /* Preserve an imported longer name when the visible prefix is unchanged. */
        if (length <= NAME_OK) browser.name[NAME_OK] = 0;
    }
    memset(browser.namePots, 0, sizeof(browser.namePots));
    browser.nameCursor = browser.nameEditing = 0;
    browser.page = NAME;
}

static int open_banks(LxrComponentKind kind, unsigned slot, int saving, int quick)
{
    const uint8_t *source = activeParameters;
    // No preview is active here. Reuse the undo storage until the first audition.
    if (kind == LXR_COMPONENT_FX && !saving) {
        memcpy(browser.original, activeParameters, sizeof(browser.original));
        if (!lxr_component_select_fx(browser.original, slot, browser.fxType)) return 0;
        source = browser.original;
    }
    const unsigned key = lxr_component_key(source, kind, slot);
    if (key >= MODULE_KEYS || !lxr_component_capture(source, kind, slot, &browser.saved)) return 0;

    browser.page = BANKS;
    browser.kind = kind;
    browser.slot = slot;
    browser.key = key;
    browser.saving = !!saving;
    browser.previewing = browser.pending = 0;
    browser.heardItem = NO_ITEM;
    browser.status = NULL;
    browser.bank = recent[kind][key].bank;
    memset(browser.changed, 0, sizeof(browser.changed));
    /* Legacy morph can change the running Send A effect independently of the
       working kit. Audition uses the algorithm that owns the selected bank. */
    set_preview_controls(source, browser.saved.hasEdit);
    browser.engineCode = NULL;
    if (kind == LXR_COMPONENT_SOUND && rack_engine(activeParameters, slot) >= 6)
        browser.engineCode = rack_instrument(rack_engine(activeParameters, slot))->shortName;
    if (kind == LXR_COMPONENT_FX)
        snprintf(browser.heading, sizeof(browser.heading), "Send %c", 'A' + (int)slot);
    else if (browser.engineCode)
        snprintf(browser.heading, sizeof(browser.heading), "V%u %s", slot + 1, browser.engineCode);
    else
        snprintf(browser.heading, sizeof(browser.heading), "Voice %u", slot + 1);
    if (quick && !saving) {
        enter_list();
        browser.pending = 0; /* Opening DATA must be silent, even after dwell. */
    }
    return 1;
}

int lxr_component_browser_begin(LxrComponentKind kind, unsigned slot, int saving, int quick)
{
    if (browser.page != CLOSED || lxr_random_device_busy()) return 0;
    if (kind == LXR_COMPONENT_FX && !saving) {
        if (slot >= LXR_LIBRARY_SENDS) return 0;
        const unsigned id = FxKit_busId(slot, PAR_FX_TYPE);
        const unsigned type = slot ? FxKit_get(activeParameters, id) : activeParameters[id];
        const int valid = type != FX_OFF && FxBus_module(type);
        browser.fxType = valid ? type : FX_DISTORTION;
        if (!quick || !valid) {
            browser.kind = kind;
            browser.slot = slot;
            browser.saving = 0;
            browser.status = NULL;
            browser.page = FX_TYPE;
            return 1;
        }
    }
    return open_banks(kind, slot, saving, quick);
}

int lxr_component_browser_active(void)
{
    return browser.page != CLOSED;
}

void lxr_component_browser_cancel(void)
{
    close_browser(1);
}

static int preview_selected(void)
{
    browser.pending = 0;
    LxrComponentPreset preset;
    disk_begin();
    const FRESULT result = lxr_component_bank_load(browser.saved.id, browser.bank, browser.item, &preset);
    disk_end();
    if (result != FR_OK || !apply_preview(&preset)) {
        browser.status = "Preset invalid";
        return 0;
    }
    browser.heardBank = browser.bank;
    browser.heardItem = browser.item;
    memcpy(browser.name, preset.name, sizeof(browser.name));
    browser.status = NULL;
    return 1;
}

int lxr_component_browser_tick(uint32_t now)
{
    if (browser.page != LIST || !browser.pending || now - browser.moved < DWELL_MS) return 0;
    preview_selected();
    return 1;
}

static void save_preset(int overwrite)
{
    disk_begin();
    const FRESULT result = lxr_component_bank_save(browser.bank, browser.saveItem, &browser.saved, overwrite);
    disk_end();
    if (result == FR_OK) {
        recent[browser.kind][browser.key] = (Position){browser.saveItem, browser.bank};
        browser.page = SAVED;
    } else if (result == FR_EXIST && !overwrite) {
        browser.saveOccupied = 1;
        browser.page = OVERWRITE;
    } else {
        browser.status = result == LXR_SLOT_COLLISION ? "Slot conflict" : "SD write error";
        browser.page = NAME;
    }
}

static void finish_name(void)
{
    char *name = browser.saved.name;
    memcpy(name, browser.name, sizeof(browser.saved.name));
    unsigned length = (unsigned)strlen(name);
    while (length && name[length - 1] == ' ') --length;
    name[length] = 0;
    if (!length) {
        browser.status = "Enter a name";
        return;
    }

    browser.status = NULL;
    if (browser.saveOccupied) browser.page = OVERWRITE;
    else save_preset(0);
}

void lxr_component_browser_save_button(void)
{
    switch (browser.page) {
    case BANKS:
        if (!browser.saving && browser.kind == LXR_COMPONENT_FX) {
            close_browser(1);
            browser.status = NULL;
            browser.page = FX_TYPE;
        }
        break;
    case LIST:
        browser.pending = 0;
        browser.page = BANKS;
        break;
    case SAVE_SLOT:
        browser.status = NULL;
        browser.page = BANKS;
        break;
    case NAME: finish_name(); break;
    default: break;
    }
}

static int move_name_cursor(int increment)
{
    const unsigned next = limit_position(browser.nameCursor, increment, NAME_OK + 1);
    if (browser.nameCursor == next) return 0;
    browser.nameCursor = next;
    browser.status = NULL;
    return 1;
}

static void step_name_character(int increment)
{
    browser.name[NAME_OK] = 0;
    char *value = &browser.name[browser.nameCursor];
    *value = menu_saveNameGlyph(menu_stepSaveNameGlyph(menu_saveNameGlyphIndex(*value), increment));
    browser.status = NULL;
}

int lxr_component_browser_name_knob(unsigned pot, int increment)
{
    if (browser.page != NAME || !increment || pot >= 3 || browser.nameCursor == NAME_OK) return 0;
    browser.namePots[pot] = limit_position(browser.namePots[pot], increment, 128);
    uint8_t glyph = menu_saveNameGlyphIndex(browser.name[browser.nameCursor]);
    const unsigned next = menu_saveNameKnob(browser.nameCursor, &glyph, pot, browser.namePots[pot]);
    browser.name[NAME_OK] = 0;
    browser.name[browser.nameCursor] = menu_saveNameGlyph(glyph);
    browser.nameCursor = next;
    browser.status = NULL;
    return 1;
}

int lxr_component_browser_name_cursor(void)
{
    return browser.page == NAME && !browser.nameEditing && browser.nameCursor < NAME_OK
        ? 5 + browser.nameCursor : -1;
}

void lxr_component_browser_encoder(int increment, int clicked)
{
    switch (browser.page) {
    case FX_TYPE:
        browser.fxType = FxKit_stepChoice(
            FxKit_typeMask(activeParameters, FxKit_busId(browser.slot, PAR_FX_TYPE)) & ~1u,
            browser.fxType, increment);
        if (clicked) open_banks(LXR_COMPONENT_FX, browser.slot, 0, 0);
        break;
    case BANKS:
        if (increment) {
            browser.bank = limit_position(browser.bank, increment, LXR_COMPONENT_BANKS);
            browser.status = NULL;
        }
        if (!clicked) break;
        if (!browser.saving) enter_list();
        else {
            unsigned first;
            if (read_bank_span(&first)) {
                browser.page = SAVE_SLOT;
                select_save_slot(browser.count < LXR_COMPONENT_BANK_LIMIT ? browser.count : browser.count - 1);
            }
        }
        break;
    case SAVE_SLOT:
        if (increment) {
            const unsigned next = limit_position(browser.saveItem, increment, LXR_COMPONENT_BANK_LIMIT);
            if (next != browser.saveItem) select_save_slot(next);
        }
        if (clicked && !browser.status) begin_name();
        break;
    case LIST:
        if (increment) {
            const unsigned next = limit_position(browser.item, increment, browser.count);
            if (browser.count && (next != browser.item || browser.heardItem == NO_ITEM)) move_to_item(next);
        }
        if (clicked && browser.itemAvailable) {
            if (!browser.status && browser.heardItem == NO_ITEM && !browser.pending) {
                preview_selected(); /* Audition the remembered selection before committing. */
                break;
            }
            if (browser.pending) preview_selected();
            if (!browser.status && browser.heardBank == browser.bank &&
                browser.heardItem == browser.item) close_browser(0);
        }
        break;
    case NAME:
        if (increment) {
            if (browser.nameEditing) step_name_character(increment);
            else move_name_cursor(increment);
        }
        if (clicked) {
            if (browser.nameCursor == NAME_OK) finish_name();
            else browser.nameEditing = !browser.nameEditing;
        }
        break;
    case OVERWRITE:
        if (increment) browser.page = NAME;
        else if (clicked) save_preset(1);
        break;
    case SAVED:
        if (clicked) close_browser(0);
        break;
    default: break;
    }
}

static void save_title(char first[17])
{
    const char *name = browser.engineCode ? browser.engineCode :
                       browser.kind == LXR_COMPONENT_SOUND ? "Sound" : "FX";
    snprintf(first, 17, "Save: %s %c", name, 'A' + browser.bank);
}

void lxr_component_browser_lines(char first[17], char second[17])
{
    first[0] = second[0] = 0;
    switch (browser.page) {
    case FX_TYPE:
        snprintf(first, 17, "Load FX %c Type", 'A' + browser.slot);
        snprintf(second, 17, ">%.15s", FxBus_module(browser.fxType)->name);
        break;
    case BANKS:
        snprintf(first, 17, "%s %.8s", browser.saving ? "Save" : "Load", browser.heading);
        snprintf(second, 17, "Bank %c", 'A' + browser.bank);
        break;
    case LIST: {
        const int heard = browser.heardBank == browser.bank && browser.heardItem == browser.item;
        const unsigned item = browser.count ? (browser.item + 1u) % 1000 : 0;
        const unsigned count = browser.count % 1000u;
        const char *status = heard ? "LIVE" : browser.itemAvailable ? "PLAY" : "";
        if (browser.engineCode)
            snprintf(first, 17, "%c %03u %s %s", 'A' + browser.bank, item, browser.engineCode, status);
        else
            snprintf(first, 17, "%c %03u/%03u %s", 'A' + browser.bank, item, count, status);
        snprintf(second, 17, "%s", browser.itemAvailable ? browser.name :
                 browser.count ? "Empty slot" : "Empty - SL Banks");
        break;
    }
    case SAVE_SLOT:
        save_title(first);
        if (browser.name[0]) {
            snprintf(first, 17, "Save %c %03u", 'A' + browser.bank, (browser.saveItem + 1u) % 1000);
            snprintf(second, 17, "%s", browser.name);
        } else snprintf(second, 17, "[%03u] Empty", (browser.saveItem + 1u) % 1000);
        break;
    case NAME:
        save_title(first);
        memset(second, ' ', 16);
        second[16] = 0;
        snprintf(second + 1, 4, "%3u", (browser.saveItem + 1u) % 1000);
        second[4] = ' ';
        memcpy(second + 5, browser.name, NAME_OK);
        menu_saveNameCursor(second, browser.nameCursor, browser.nameEditing);
        break;
    case OVERWRITE:
        snprintf(first, 17, "Replace %c %03u?", 'A' + browser.bank, (browser.saveItem + 1u) % 1000);
        snprintf(second, 17, "Push=Yes Turn=No");
        break;
    case SAVED:
        snprintf(first, 17, "Saved to %c %03u", 'A' + browser.bank, (browser.saveItem + 1u) % 1000);
        snprintf(second, 17, "%s", browser.saved.name);
        break;
    default: break;
    }
    if (browser.status) {
        snprintf(first, 17, "%s", browser.status);
        if (browser.page == LIST || browser.page == SAVE_SLOT)
            snprintf(second, 17, "Bank %c / %03u", 'A' + browser.bank,
                     (unsigned)(browser.page == LIST ? browser.item : browser.saveItem) + 1);
    }
}
