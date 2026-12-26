#include "Performance/Randomizer.h"
#include "Performance/OutputFx.h"
#include "Performance/DuckKit.h"
#include "Performance/Ducking.h"
#include "Performance/RandomizerDevice.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include <math.h>
/*
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */

#include "menu/menu.h"
#include "Preset/ComponentBrowser.h"
#include "Preset/AvSampleBrowser.h"
#include "Soundengine/DSPAudio/AvSample.h"
#include "Soundengine/DSPAudio/AvSampleStream.h"
#include "lcd.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "ledHandler.h"

#include "IO/uart.h"


#include "Preset/PresetManager.h"
#include "menu/menuPages.h"
#include "menu/MenuText.h"
//#include "../Hardware/timebase.h"
//#include "../Hardware/SD/SPI_routines.h"
#include "menu/screensaver.h"
#include "menu/CcNr2Text.h"
//#include "menu/copyClearTools.h"
#include "buttonHandler.h"
#include <ctype.h>
#include <frontPanelParser_ui.h>
#include "front.h"
#include "Soundengine/FxBus.h"
#include "Soundengine/ReturnSends.h"
//#include "Soundengine/Sequencer/sequencer.h"
#include "Soundengine/Soundengine.h"
#if EURORACK_MODULE
#include "Performance/Runtime.h"
#include "Performance/SceneStorage.h"
#include "Preset/SdFiles.h"
#endif


uint8_t display_refresh_state = 0;
volatile uint8_t display_needs_refresh = 0;
uint8_t display_needs_clear_all = 0;
uint8_t saveScreenPots[4]; //hold absolute pot position for save page name editing


#include "Soundengine/DSPAudio/modulationNode.h"

// uppercase 3 letters in buf
static void upr_three(char *buf);
// given a menuid and a param value fill buf with the short menu item value. will not exceed 3 chars
static void getMenuItemNameForValue(const uint8_t menuId, const uint8_t curParmVal, char *buf);
// given a menu id returns the number of entries
static uint8_t getMaxEntriesForMenu(uint8_t menuId);
// given a number, convert it to a note name
static void setNoteName(uint8_t num, char *buf);



static void menu_moveToMenuItem(int8_t inc);
#ifdef FREAKIT_EURO_STANDARD
static uint8_t menu_sendPage(unsigned bus);
#endif
static void menu_encoderChangeParameter(int8_t inc);

#define ARROW_SIGN '>'
#define ARROW_UP 0b11000101
#define ARROW_DOWN 0b11000110
//#define VERTICAL_LINE 0b01111100

enum saveStateEnum
{
	//SAVE_STATE_EDIT_TYPE,			// select one of the types of data to load/save (kit, pattern etc)
	SAVE_STATE_EDIT_PRESET_NR,		// editing the preset number slot
	SAVE_STATE_CHANGE_NAME_DIALOG_Y,
	SAVE_STATE_CHANGE_NAME_DIALOG_N,

	SAVE_STATE_EDIT_NAME1,
	SAVE_STATE_EDIT_NAME2,
	SAVE_STATE_EDIT_NAME3,
	SAVE_STATE_EDIT_NAME4,
	SAVE_STATE_EDIT_NAME5,
	SAVE_STATE_EDIT_NAME6,
	SAVE_STATE_EDIT_NAME7,
	SAVE_STATE_EDIT_NAME8,
	SAVE_STATE_OK,
    SAVE_STATE_REPLACE
};

/** a struct for some save page parameters.*/
static volatile struct {
	unsigned category:3;					/**< 0= save kit, 1 = save pattern, 2 = morph target, etc */
	unsigned nameBuffer:3;					// which name char array to use (kit, pattern, song, performance
	unsigned state:4;						/**< 0=edit kit/pat, 1=edit preset nr, 2-9 = edit name, 10=ok*/
} menu_saveOptions;


//-----------------------------------------------------------------
/** array holding all the names for the parameters
 *  short name, category, long name
 * These correspond with NamesEnum in menu.h
 * */
/* Main sound pages follow the selected engine. The mixer and modulation
   pages keep their physical channel's routing and modulation slots. */
static const Page technoKickCorePages[] = {
    { TEXT_COARSE, TEXT_WAVEFORM, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_TUNE, TK_WAVE, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_DECAY, TEXT_TK_AMP_CURVE, TEXT_TK_TRANSIENT, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_DECAY, TK_AMP_CURVE, TK_TRANSIENT, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_MOD_AMOUNT, TEXT_PITCH_DECAY, TEXT_TK_PITCH_CURVE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_DEPTH, TK_SWEEP, TK_PITCH_CURVE, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ATTACK, TEXT_TK_ATTACK_TYPE, TEXT_TK_ATTACK_TUNE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_ATTACK, TK_ATTACK_TYPE, TK_ATTACK_TUNE, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_FILTER_F, TEXT_FILTER_RESO, TEXT_FILTER_TYPE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_CUTOFF, TK_RESONANCE, TK_FILTER, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX }
};

#ifdef FREAKIT_EURO_STANDARD
static const Page simpleBassPages[] = {
    { TEXT_COARSE, TEXT_WAVEFORM, TEXT_ASB_OCT, TEXT_ASB_SUB, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_TUNE, TK_WAVE, ASB_OCTAVE, ASB_SUB, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ATTACK, TEXT_DECAY, TEXT_ASB_SUS, TEXT_TK_RELEASE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_ATTACK, TK_DECAY, ASB_SUSTAIN, TK_RELEASE, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ASB_RNG, TEXT_ASB_TIM, TEXT_ASB_CRV, TEXT_TK_DIRECTION, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_DEPTH, TK_SWEEP, TK_PITCH_CURVE, TK_DIRECTION, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_FILTER_F, TEXT_FILTER_RESO, TEXT_FILTER_TYPE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      TK_CUTOFF, TK_RESONANCE, TK_FILTER, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
};
#endif

static const Page modularHatPages[] = {
    { TEXT_MH_SOURCE, TEXT_COARSE, TEXT_FX_TONE, TEXT_MH_HPF, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      MH_SOURCE, MH_PITCH, MH_TONE, MH_LOW_CUT, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_MH_HOLD, TEXT_DECAY, TEXT_DECAY_OPEN, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      MH_BODY, MH_TAIL, MH_OPEN_DECAY, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
#ifdef FREAKIT_EURO_STANDARD
    { TEXT_MH_LOW, TEXT_MH_CLOSED_VOL, TEXT_MH_OPEN_VOL, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      MH_LOW, MH_CLOSED_VOL, MH_OPEN_VOL, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
#else
    { TEXT_MH_LOW, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      MH_LOW, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
#endif
    { TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_FILTER_F, TEXT_FILTER_RESO, TEXT_FILTER_TYPE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      MH_CUTOFF, MH_RESONANCE, MH_FILTER, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX }
};

static const Page avClapPages[] = {
    { TEXT_ACP_SNARE_MIX, TEXT_ACP_DECAY_TIME, TEXT_ACP_GATE_TIME, TEXT_ACP_GATE_AMOUNT, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ACP_SNARE_MIX, ACP_DECAY_TIME, ACP_GATE_TIME, ACP_GATE_AMOUNT, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ACP_CLAP_PITCH, TEXT_ACP_CLAP_SPACING, TEXT_ACP_ACCENT, TEXT_ACP_CLAP_TONE, TEXT_ACP_CLAP_ROOM, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ACP_CLAP_PITCH, ACP_CLAP_SPACING, ACP_ACCENT, ACP_CLAP_TONE, ACP_CLAP_ROOM, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ACP_BODY_PITCH, TEXT_ACP_HEAD_SHAPE, TEXT_ACP_SNARE_BODY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ACP_BODY_PITCH, ACP_HEAD_SHAPE, ACP_SNARE_BODY, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ACP_WIRES, TEXT_ACP_NOISE_PITCH, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ACP_WIRES, ACP_NOISE_PITCH, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ACP_SNARE_SNAP, TEXT_ACP_SNARE_TONE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ACP_SNARE_SNAP, ACP_SNARE_TONE, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_FILTER_F, TEXT_FILTER_RESO, TEXT_FILTER_TYPE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ACP_CUTOFF, ACP_RESONANCE, ACP_FILTER, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX }
};

static const Page avSamplePages[] = {
    { TEXT_ASP_WAV, TEXT_COARSE, TEXT_ASP_START, TEXT_ASP_END, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      UINT16_MAX, ASP_PITCH, ASP_START, ASP_END, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_ATTACK, TEXT_DECAY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ASP_ATTACK, ASP_DECAY, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_MOD_AMOUNT, TEXT_PITCH_DECAY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ASP_PITCH_AMOUNT, ASP_PITCH_DECAY, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX },
    { TEXT_EMPTY }, { TEXT_EMPTY },
    { TEXT_FILTER_F, TEXT_FILTER_RESO, TEXT_FILTER_TYPE, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
      ASP_CUTOFF, ASP_RESONANCE, ASP_FILTER, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX }
};
enum { FILTER_PAGE = 5, MIX_PAGE = 6, MIX_SEND_C_PAGE = NUM_SUB_PAGES };
enum { FX_B_PAGE = 6, FX_MIX_PAGE = 7, FX_C_PAGE = NUM_SUB_PAGES };
enum { FX_DUCK_PAGE = NUM_SUB_PAGES + 1, FX_SENDS_PAGE };

static unsigned fx_page_type(unsigned bus)
{
    const unsigned id = FxKit_busId(bus, PAR_FX_TYPE);
    const unsigned type = bus ? FxKit_get(activeParameters, id) : activeParameters[id];
    return FxKit_preview(PAR_FX_TYPE, type);
}

#if EURORACK_MODULE
static uint8_t activeSend;
#endif

static const Page *fx_page(unsigned subpage)
{
    static Page mapped;
    if (subpage == FX_MIX_PAGE) {
        mapped = (Page){TEXT_FX_MIX_A, TEXT_FX_MIX_B, TEXT_FX_MIX_C, TEXT_EMPTY,
                        TEXT_FX_BYPASS_A, TEXT_FX_BYPASS_B, TEXT_FX_BYPASS_C, TEXT_EMPTY,
                        PAR_FX_DRY_WET, PAR_FX_B_MIX, PAR_FX_C_MIX, PAR_NONE,
                        PAR_FX_A_BYPASS, PAR_FX_B_BYPASS, PAR_FX_C_BYPASS, PAR_NONE};
#if EURORACK_MODULE
#if FREAKIT_SAFE >= 2
        mapped.top3 = mapped.top7 = TEXT_EMPTY;
        mapped.bot3 = mapped.bot7 = PAR_NONE;
#endif
        // Output routing for the selected return occupies the free fourth mix knob.
        mapped.top4 = TEXT_FX_ROUTING;
        mapped.bot4 = FxKit_busId(activeSend, PAR_FX_ROUTING);
#endif
        return &mapped;
    }
    const unsigned bus = subpage == FX_C_PAGE ? 2 : subpage == FX_B_PAGE ? 1 : 0;
    static const uint8_t types[] = { TEXT_FX_TYPE_A, TEXT_FX_TYPE_B, TEXT_FX_TYPE_C };
    static const uint8_t returns[] = { TEXT_RETURN_A, TEXT_RETURN_B, TEXT_RETURN_C };
    mapped = menuPages[FX_MODE_PAGE][fx_page_type(bus)];
    mapped.top1 = types[bus];
#if EURORACK_MODULE
    mapped.top2 = TEXT_DUCK_DEPTH;
    mapped.bot2 = PAR_DUCK_DEPTH + 6 + bus;
#endif
    mapped.top3 = returns[bus];
    mapped.bot3 = bus ? PAR_FX_DRY_WET : PAR_FX_A_RETURN;
    if (bus) {
        uint16_t ids[8];
        memcpy(ids, &mapped.bot1, sizeof(ids));
        for (unsigned i = 0; i < 8; ++i) ids[i] = FxKit_busId(bus, ids[i]);
        memcpy(&mapped.bot1, ids, sizeof(ids));
    }
    return &mapped;
}

static unsigned menu_sampleVoice(void) { return menu_activePage == VOICE7_PAGE ? 5 : menu_activePage; }

static const Page *rack_page(unsigned page, unsigned subpage) {
    if (page == FX_MODE_PAGE) return fx_page(subpage);
    static Page mapped;
    const unsigned channel = page == VOICE7_PAGE ? 5 : page;
    const unsigned routing = page <= VOICE7_PAGE && FxKit_hasDirect(activeParameters)
        ? activeParameters[PAR_AUDIO_OUT1 + channel] : MIXER_ROUTING_DAC1_STEREO;
    if (page <= VOICE7_PAGE && subpage == MIX_SEND_C_PAGE) {
#ifdef FREAKIT_EURO_STANDARD
        mapped = (Page){TEXT_DUCK_DEPTH, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
                        TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
                        PAR_DUCK_DEPTH + channel, PAR_NONE, PAR_NONE, PAR_NONE,
                        PAR_NONE, PAR_NONE, PAR_NONE, PAR_NONE};
#else
        mapped = (Page){TEXT_SEND_C, TEXT_DUCK_DEPTH, TEXT_EMPTY, TEXT_EMPTY,
                        TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
                        PAR_SEND_C + channel, PAR_DUCK_DEPTH + channel, PAR_NONE, PAR_NONE,
                        PAR_NONE, PAR_NONE, PAR_NONE, PAR_NONE};
#ifdef FREAKIT_SAFE
        mapped.top1 = TEXT_EMPTY;
        mapped.bot1 = PAR_NONE;
#endif
        if (routing == MIXER_ROUTING_FX_C) {
            mapped.top1 = TEXT_FX_DIRECT;
            mapped.bot1 = PAR_NONE;
        }
#endif
        return &mapped;
    }
    const Page *native = &menuPages[page][subpage < NUM_SUB_PAGES ? subpage : 0];
    if (page > VOICE7_PAGE || subpage > MIX_PAGE) return native;
    unsigned engine = rack_engine(activeParameters, channel);
    if (subpage == MIX_PAGE) {
        mapped = *native;
        mapped.top7 = TEXT_SEND_A;
        mapped.top8 = TEXT_SEND_B;
        mapped.bot7 = PAR_SEND_A + channel;
        mapped.bot8 = PAR_SEND_B + channel;
#if FREAKIT_SAFE == 1
        if (rack_engine(activeParameters, 2) == 2) { mapped.top8 = TEXT_EMPTY; mapped.bot8 = PAR_NONE; }
#endif
        if (routing == MIXER_ROUTING_FX_BUS && (activeParameters[PAR_FX_DIRECT_A_MASK] & (1u << channel))) {
            mapped.top7 = TEXT_FX_DIRECT;
            mapped.bot7 = PAR_NONE;
        } else if (routing == MIXER_ROUTING_FX_B) {
            mapped.top8 = TEXT_FX_DIRECT;
            mapped.bot8 = PAR_NONE;
        }
        const int drive = rack_mixer_drive_parameter(channel, engine);
        if (drive >= 0) {
            mapped.bot4 = drive;
        } else if (techno_kick_is_engine(engine)) {
            mapped.top4 = TEXT_EMPTY;
            mapped.bot4 = PAR_NONE;
        }
        return &mapped;
    }
    if (!rack_instrument(engine)) {
        mapped = (Page){TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
                        TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY, TEXT_EMPTY,
                        PAR_NONE, PAR_NONE, PAR_NONE, PAR_NONE, PAR_NONE, PAR_NONE, PAR_NONE, PAR_NONE};
        return &mapped;
    }
    if (engine == channel && subpage != FILTER_PAGE) return native;
    if (engine == channel) {
        mapped = *native;
    } else if (techno_kick_is_engine(engine) || engine == MH_ENGINE || engine == ASP_ENGINE || engine == ACP_ENGINE) {
        if (engine == ACP_ENGINE) mapped = avClapPages[subpage];
        else if (engine == ASP_ENGINE) {
            if (subpage == 3 || subpage == 4) return &avSamplePages[subpage];
            mapped = avSamplePages[subpage];
        }
#ifdef FREAKIT_EURO_STANDARD
        else if (engine == ASB_ENGINE) mapped = simpleBassPages[subpage];
#endif
        else if (engine == TKC_ENGINE) mapped = technoKickCorePages[subpage];
        else mapped = modularHatPages[subpage];
        uint16_t ids[8];
        memcpy(ids, &mapped.bot1, sizeof(ids));
#ifdef FREAKIT_EURO_STANDARD
        if (engine == ACP_ENGINE && subpage < FILTER_PAGE) {
            uint8_t labels[8];
            memset(labels, TEXT_EMPTY, sizeof labels);
            memset(ids, 0xff, sizeof ids);
            for (unsigned index = 0; index < ACP_COUNT; ++index) {
                const int pos = rack_acp_panel_position(index);
                if (pos < 0 || (unsigned)pos / 4 != subpage ||
                    !rack_acp_control_active(activeParameters, channel, index)) continue;
                labels[pos % 4] = TEXT_ACP_SNARE_MIX + index;
                ids[pos % 4] = index;
            }
            memcpy(&mapped.top1, labels, sizeof labels);
        }
#elif defined(FREAKIT_SAFE)
        if (engine == ACP_ENGINE) {
            uint8_t labels[8];
            memcpy(labels, &mapped.top1, sizeof labels);
            for (unsigned i = 0; i < 8; ++i) {
                if (ids[i] < ACP_COUNT && !rack_acp_control_active(activeParameters, channel, ids[i])) {
                    labels[i] = TEXT_EMPTY;
                    ids[i] = UINT16_MAX;
                }
            }
            memcpy(&mapped.top1, labels, sizeof labels);
        }
#endif
        for (unsigned i = 0; i < 8; ++i)
            ids[i] = ids[i] == UINT16_MAX ? PAR_NONE : rack_parameter(channel, engine, ids[i]);
        memcpy(&mapped.bot1, ids, sizeof(ids));
    } else {
        mapped = menuPages[engine][subpage];
        uint16_t ids[8];
        memcpy(ids, &mapped.bot1, sizeof(ids));
        for (int i = 0; i < 8; i++) {
            if (!ids[i]) continue;
            for (int n = 0; n < 32; n++) {
                if (rack_template_parameter(engine, n) == ids[i]) {
                    ids[i] = rack_parameter(channel, engine, n);
                    break;
                }
            }
        }
        memcpy(&mapped.bot1, ids, sizeof(ids));
    }
    if (subpage == FILTER_PAGE) {
        mapped.top5 = TEXT_FILTER_ENV_ATTACK;
        mapped.top6 = TEXT_FILTER_ENV_DECAY;
        mapped.top7 = TEXT_FILTER_ENV_AMOUNT;
        mapped.bot5 = PAR_FILTER_ENV_VALUES + 3 * channel;
        mapped.bot6 = mapped.bot5 + 1;
        mapped.bot7 = mapped.bot5 + 2;
        mapped.top8 = TEXT_CUTOFF_OFFSET;
        mapped.bot8 = PAR_CUTOFF_OFFSET_VALUES + channel;
    }
    return &mapped;
}

static unsigned rack_display_id(unsigned id) {
    if (id < PAR_RACK_VALUES || id >= PAR_FX_KIT_TAG) return id;
    unsigned offset = id - PAR_RACK_VALUES;
    unsigned engine = rack_engine(activeParameters, offset / 32);
    int original = rack_template_parameter(engine, offset % 32);
    return original < 0 ? PAR_NONE : (unsigned)original;
}

static int rack_techno_index(unsigned id) {
#ifdef FREAKIT_EURO_STANDARD
    return rack_techno_display_index(activeParameters, id);
#else
    return rack_techno_parameter_index(activeParameters, id);
#endif
}

static const ModularHatControl *rack_hat_control(unsigned id) {
    if (id < PAR_RACK_VALUES || id >= PAR_FX_KIT_TAG) return NULL;
    unsigned offset = id - PAR_RACK_VALUES;
    return rack_engine(activeParameters, offset / 32) == MH_ENGINE ? modular_hat_control(offset % 32) : NULL;
}

static int rack_clap_control(unsigned id) {
    if (id < PAR_RACK_VALUES || id >= PAR_FX_KIT_TAG) return 0;
    unsigned offset = id - PAR_RACK_VALUES;
    return offset % 32 < ACP_COUNT && rack_engine(activeParameters, offset / 32) == ACP_ENGINE;
}

static unsigned rack_display_type(unsigned id) {
    if (rack_clap_control(id)) return DTYPE_0B100;
    if (duck_depth_parameter(id) || id == PAR_FX_B_MIX || id == PAR_FX_C_MIX) return DTYPE_0B100;
    if (id >= PAR_FX_A_BYPASS && id <= PAR_FX_C_BYPASS) return DTYPE_ON_OFF;
    if (FilterEnvKit_control(id)) return FilterEnvKit_max(id) == 200 ? DTYPE_PM100 : DTYPE_0B127;
    const ModularHatControl *hat = rack_hat_control(id);
    if (hat) {
        if (hat->maximum == 1) return DTYPE_MENU | (MENU_MODULAR_HAT_SOURCE << 8);
        return hat->maximum == 100 ? DTYPE_0B100 : DTYPE_0B127;
    }
    int index = rack_techno_index(id);
    if (index >= 0) {
        if (techno_kick_option(index, 0)) return DTYPE_MENU | ((MENU_TECHNO_KICK + index) << 8);
        const TechnoKickControl *control = techno_kick_control(index);
        if (control && control->maximum == 100) return DTYPE_0B100;
    }
    if ((id >= PAR_SEND_A && id <= PAR_FX_A_RETURN) ||
        (id >= PAR_SEND_C && id < PAR_FX_C_TYPE)) return DTYPE_0B100;
    const unsigned original = FxKit_originalId(rack_display_id(id));
    if (original == PAR_FX_RATIO) {
        const unsigned bus = id == PAR_FX_RATIO ? 0 : id == PAR_FX_B_RATIO ? 1 : 2;
        if (fx_page_type(bus) == FX_DELAY) return DTYPE_MENU | (MENU_DELAY_STEREO << 8);
        if (fx_page_type(bus) == FX_REVERB) return DTYPE_MENU | (MENU_REVERB_LOW_CUT << 8);
    }
    return parameter_dtypes[original];
}

static int matrix_destination_slot(unsigned id)
{
    return id >= PAR_CV_DEST_1 && id <= PAR_CV_DEST_18 ? (int)(id - PAR_CV_DEST_1) : -1;
}

static const char *matrix_destination_label(unsigned slot, unsigned code)
{
    const unsigned channel = slot / 3;
    return Matrix_kit_target(activeParameters, channel, code).label;
}

static int menu_adjust_matrix_destination(unsigned id, int delta)
{
    const int slot = matrix_destination_slot(id);
    if (slot < 0) return -1;
    if (!delta) return 0;
    int code = Matrix_code(activeParameters, slot);
    const int step = delta > 0 ? 1 : -1;
    for (int moves = 0; moves < abs(delta); ++moves) {
        int next = code + step;
        while (next >= MATRIX_OFF && next < MATRIX_LIMIT && !matrix_destination_label(slot, next))
            next += step;
        if (next < MATRIX_OFF || next >= MATRIX_LIMIT) break;
        code = next;
    }
    if ((unsigned)code == Matrix_code(activeParameters, slot)) return 0;
    Matrix_set(activeParameters, slot, code);
    return 1;
}

static unsigned rack_engine_from_menu(unsigned choice) {
#ifdef FREAKIT_EURO_STANDARD
    if (choice == MENU_ENGINE_BASS) return ASB_ENGINE;
#endif
    if (choice == MENU_ENGINE_CORE) return TKC_ENGINE;
    if (choice == MENU_ENGINE_HAT) return MH_ENGINE;
    if (choice == MENU_ENGINE_CLAP) return ACP_ENGINE;
#ifdef FREAKIT_SAFE5
    if (choice == MENU_ENGINE_CLAP4) return RACK_CHOICE_CLAP4;
#endif
    if (choice == MENU_ENGINE_SAMPLE) return ASP_ENGINE;
    return choice < MENU_ENGINE_CORE ? choice : TKL_ENGINE;
}

/* Only skip unavailable choices. Keep wire IDs and the current option stable. */
static unsigned menu_choice_mask(unsigned id)
{
    if (id >= PAR_RACK_ENGINE && id < PAR_RACK_ENGINE + 6) {
        unsigned mask = 0;
        for (unsigned i = 0; i < MENU_ENGINE_COUNT; ++i)
            if (rack_can_assign(activeParameters, id - PAR_RACK_ENGINE, rack_engine_from_menu(i)))
                mask |= 1u << i;
        return mask;
    }
    const unsigned types = FxKit_typeMask(activeParameters, id);
    return types != ~0u ? types : FxKit_outputMask(activeParameters, id);
}

static uint8_t rack_edit_value(unsigned id) {
#if EURORACK_MODULE
    const int live = lxr_perf_edit_value(id);
    if (live >= 0) return (uint8_t)live;
#endif
    if (duck_depth_parameter(id)) return duck_kit_depth(activeParameters, id - PAR_DUCK_DEPTH);
    const int slot = matrix_destination_slot(id);
    if (slot >= 0) return Matrix_code(activeParameters, slot);
    if (FilterEnvKit_control(id)) return FilterEnvKit_get(activeParameters, id);
    if (id == PAR_FX_TYPE) return FxKit_preview(id, activeParameters[id]);
    if (FxKit_isDelayStereo(activeParameters, id))
        return activeParameters[id] <= DELAY_STEREO_MAX_MS ? activeParameters[id] : 0;
    if (FxKit_control(id)) return FxKit_preview(id, FxKit_get(activeParameters, id));
    int index = rack_techno_index(id);
    uint8_t stored = activeParameters[id];
    if (id >= PAR_RACK_ENGINE && id < PAR_RACK_ENGINE + 6) {
        const unsigned engine = rack_choice(activeParameters, id - PAR_RACK_ENGINE);
#ifdef FREAKIT_SAFE5
        if (engine == RACK_CHOICE_CLAP4) return MENU_ENGINE_CLAP4;
#endif
#ifdef FREAKIT_EURO_STANDARD
        if (engine == ASB_ENGINE) return MENU_ENGINE_BASS;
#endif
        if (engine == TKL_ENGINE) return MENU_ENGINE_MISSING;
        if (engine == TKC_ENGINE) return MENU_ENGINE_CORE;
        if (engine == MH_ENGINE) return MENU_ENGINE_HAT;
        if (engine == ACP_ENGINE) return MENU_ENGINE_CLAP;
        if (engine == ASP_ENGINE) return MENU_ENGINE_SAMPLE;
        return engine;
    }
    return index < 0 ? stored : rack_techno_edit_value(activeParameters, id, index);
}

const Name valueNames[NUM_NAMES] =
{
		{SHORT_EMPTY,CAT_EMPTY,LONG_EMPTY},					//empty						//0
		{SHORT_COARSE,CAT_OSC,LONG_COARSE},					//coarse tune
		{SHORT_FINE,CAT_OSC,LONG_FINE},						//fine tune
		{SHORT_ATTACK,CAT_VELO_EG,LONG_ATTACK},				//attack velocity
		{SHORT_DECAY,CAT_VELO_EG,LONG_DECAY},				//decay velocity
		{SHORT_DECAY,CAT_PITCH_EG,LONG_DECAY},				//pitch decay
		{SHORT_MOD,CAT_PITCH_MOD,LONG_AMOUNT},				//mod amount
		{SHORT_AMNT,CAT_FM,LONG_AMOUNT},					//fm amount
		{SHORT_FREQ,CAT_FM,LONG_FREQ},						//fm frequency
		{SHORT_DRIVE, CAT_VOICE,LONG_DRIVE},				//drive
		{SHORT_VOL,CAT_VOICE,LONG_VOL},						//volume					//10
		{SHORT_PAN,CAT_VOICE,LONG_PAN},						//pan
		{SHORT_NOISE,CAT_NOISE,LONG_FREQ},					//noise frequency
		{SHORT_MIX,CAT_NOISE_OSC,LONG_MIX},					//mix
		{SHORT_REPEAT,CAT_VELO_EG,LONG_REPEAT_CNT},			//repeat
		{SHORT_FREQ,CAT_FILTER,LONG_FREQ},					//filter freq
		{SHORT_FIL_RESO,CAT_FILTER,LONG_RESONANCE},			//filter reso
		{SHORT_TYPE,CAT_FILTER,LONG_TYPE},				//filter type
		{SHORT_MOD_OSC1_FREQ,CAT_MOD_OSC,LONG_FREQ1},		//mod osc 1 freq
		{SHORT_MOD_OSC2_FREQ,CAT_MOD_OSC,LONG_FREQ2},		//mod osc 2 freq
		{SHORT_MOD_OSC1_GAIN,CAT_MOD_OSC,LONG_GAIN1},		//mod osc 1 gain			//20
		{SHORT_MOD_OSC2_GAIN,CAT_MOD_OSC,LONG_GAIN2},		//mod osc 2 gain

		{SHORT_FREQ,CAT_LFO,LONG_FREQ},						//freq lfo
		{SHORT_MOD,CAT_LFO,LONG_AMOUNT},					//mod lfo
		{SHORT_WAVE,CAT_LFO,LONG_WAVE},						//wave lfo
		{SHORT_DEST,CAT_LFO,LONG_DEST_PARAM},				//destination lfo (destination)

		{SHORT_SYNC,CAT_LFO,LONG_CLOCKSYNC},				//TEXT_SYNC_LFO,
		{SHORT_RETRIGGER,CAT_LFO,LONG_RETRIGGER},			//TEXT_RETRIGGER_LFO,
		{SHORT_OFFSET,CAT_LFO,LONG_OFFSET},					//TEXT_OFFSET_LFO,
		{SHORT_VOICE,CAT_LFO,LONG_DEST_VOICE},				//TEXT_TARGET_VOICE_LFO,

		{SHORT_SLOPE,CAT_VELO_EG,LONG_SLOPE},				//TEXT_EG_SLOPE,			//30

		{SHORT_DECAY1,CAT_VELO_EG,LONG_DECAY_CLOSED},		//TEXT_DECAY_CLOSED,
		{SHORT_DECAY2,CAT_VELO_EG,LONG_DECAY_OPEN},			//TEXT_DECAY_OPEN,

		{SHORT_WAVE,CAT_OSC,LONG_WAVE},						//TEXT_WAVEFORM

		{SHORT_WAVE,CAT_TRANS,LONG_WAVE},					//TEXT_TRANSIENT_WAVE
		{SHORT_VOL,CAT_TRANS,LONG_VOL},						//TEXT_TRANSIENT_VOLUME
		{SHORT_FREQ,CAT_TRANS,LONG_FREQ},					//TEXT_TRANSIENT_FREQ


		{SHORT_EQ_GAIN,CAT_EQ,LONG_GAIN},					//TEXT_EQ_GAIN
		{SHORT_EQ_FREQ,CAT_EQ,LONG_FREQ},					//TEXT_EQ_FREQ

#if USE_CODEC_EQ

		{SHORT_EQ,CAT_EQ,LONG_ENABLE},						//TEXT_CODEC_EQ_ENABLE
		{SHORT_MOD_OSC1_FREQ,CAT_EQ,LONG_FREQ},				//TEXT_CODEC_EQ_FB
		{SHORT_MOD_OSC2_FREQ,CAT_EQ,LONG_FREQ},				//TEXT_CODEC_EQ_FT
		{SHORT_MOD_OSC1_GAIN,CAT_EQ,LONG_GAIN},				//TEXT_CODEC_EQ_GB
		{SHORT_MOD_OSC2_GAIN,CAT_EQ,LONG_GAIN},				//TEXT_CODEC_EQ_GT

		{SHORT_LIMITER,CAT_LIMIT,LONG_ENABLE},				//TEXT_CODEC_LIMIT_ENABLE
		{SHORT_ATTACK,CAT_LIMIT,LONG_ATTACK},				//TEXT_CODEC_LIMIT_ATTACK
		{SHORT_RELEASE,CAT_LIMIT,LONG_RELEASE},				//TEXT_CODEC_LIMIT_RELEASE
		{SHORT_MAX,CAT_LIMIT,LONG_THRESH_MAX},				//TEXT_CODEC_LIMIT_MAX
		{SHORT_MIN,CAT_LIMIT,LONG_THRESH_MIN},				//TEXT_CODEC_LIMIT_MIN

#endif

		{SHORT_ROLL,CAT_PATTERN,LONG_ROLLRATE},				//TEXT_ROLL_SPEED
		{SHORT_MORPH,CAT_SOUND,LONG_MORPH},					//TEXT_X_FADE					//40


		{SHORT_VELOCITY,CAT_STEP,LONG_VELOCITY},			//TEXT_STEP_VELOCITY
		{SHORT_NOTE,CAT_STEP,LONG_NOTE},					//TEXT_NOTE
		{SHORT_PROBABILITY,CAT_STEP,LONG_PROBABILITY},		//TEXT_PROBABILITY,
		{SHORT_STEP,CAT_STEP,LONG_NUMBER},					//TEXT_ACTIVE_STEP

		{SHORT_LENGTH,CAT_PATTERN,LONG_LENGTH},				//TEXT_PAT_LENGTH,
		{SHORT_STEP,CAT_EUKLID,LONG_STEPS},					//TEXT_NUM_STEPS,
		{SHORT_ROTATION, CAT_EUKLID, LONG_ROTATION}, 		//TEXT_ROTATION
		{SHORT_FLAM, CAT_STEP, LONG_FLAM}, 		//TEXT_FLAM
		{SHORT_SHIFT, CAT_STEP, LONG_SHIFT}, 		//TEXT_SHIFT


		{SHORT_BPM,CAT_GLOBAL,LONG_TEMPO},					//TEXT_BPM

		{SHORT_CHANNEL,CAT_VOICE,LONG_MIDI_CHANNEL},		//TEXT_MIDI_CHANNEL
		{SHORT_OUT,CAT_VOICE,LONG_AUDIO_OUT},				//TEXT_AUDIO_OUT				//50

		{SHORT_SR,CAT_VOICE,LONG_SAMPLE_RATE},				//TEXT_SAMPLE_RATE

		{SHORT_REPEAT,CAT_PATTERN,LONG_REPEAT_CNT},				//TEXT_PATTERN_REPEAT
		{SHORT_NXT,CAT_PATTERN,LONG_NEXT_PAT},				//TEXT_PATTERN_NEXT

		//	{SHORT_PHASE,CAT_OSC,LONG_PHASE},				//TEXT_OSC_PHASE
		{SHORT_MODE,CAT_OSC,LONG_MODE},				//TEXT_MODE mix or mod for fm osc
		{SHORT_VOL,CAT_OSC,LONG_VOL},				//TEXT_OSC_VOLUME fm oscillator volume in mix mode
		{SHORT_DRIVE, CAT_FILTER,LONG_DRIVE},			//TEXT_FILTER_DRIVE

		{SHORT_DEST,	CAT_ACCENT,	LONG_DEST_PARAM},		//TEXT_VEL_DEST,
		{SHORT_AMNT,	CAT_ACCENT,	LONG_AMOUNT},			//TEXT_VEL_AMT,
		{SHORT_VOL,CAT_ACCENT,	LONG_VOLUME_MOD},		//TEXT_VEL_MOD_VOL,

		{SHORT_FETCH,	CAT_PARAMETER,	LONG_FETCH},		//TEXT_FETCH					//60
		{SHORT_FOLLOW,	CAT_SEQUENCER,	LONG_FOLLOW},		//TEXT_FOLLOW
		{SHORT_QUANT,	CAT_SEQUENCER,	LONG_QUANTISATION},			//TEXT_QUANTISATION

		{SHORT_TRACK,	CAT_SEQUENCER,	LONG_AUTOMATION_TRACK},			//TEXT_AUTOMATION_TRACK

		{SHORT_DEST,	CAT_SEQUENCER,	LONG_AUTOMATION_DEST},	//TEXT_PARAM_DEST
		{SHORT_VALUE,	CAT_SEQUENCER,	LONG_AUTOMATION_VAL},	//TEXT_PARAM_VAL

		{SHORT_SHUFFLE,	CAT_SEQUENCER,	LONG_SHUFFLE},	//TEXT_SHUFFLE

		{SHORT_SCREEN_SAVER, CAT_GLOBAL,LONG_SCREENSAVER},	//TEXT_SCREENSAVER_ON_OFF

		{SHORT_EMPTY,CAT_EMPTY,LONG_EMPTY},					//SKIP

		{SHORT_X,CAT_GENERATOR,LONG_X},	//TEXT_POS_X,
		{SHORT_Y,CAT_GENERATOR,LONG_Y},	//TEXT_POS_Y,										//70
		{SHORT_FLUX,CAT_GENERATOR,LONG_FLUX},	//TEXT_FLUX,
		{SHORT_FREQ,CAT_GENERATOR,LONG_FREQ},	//TEXT_SOM_FREQ,
		{SHORT_MIDI,CAT_MIDI,LONG_MODE},	//TEXT_MIDI_MODE
		{SHORT_MIDI_ROUTING, CAT_MIDI, LONG_MIDI_ROUTING}, // TEXT_MIDI_ROUTING
		{SHORT_MIDI_FILT_TX, CAT_MIDI, LONG_MIDI_FILT_TX}, // TEXT_MIDI_FILT_TX
		{SHORT_MIDI_FILT_RX, CAT_MIDI, LONG_MIDI_FILT_RX}, // TEXT_MIDI_FILT_RX
		{SHORT_TRIGGER_IN, CAT_CLOCK, LONG_CLOCK_IN}, // TEXT_TRIGGER_IN_PPQ
		{SHORT_TRIGGER_OUT1, CAT_CLOCK, LONG_CLOCK_OUT1}, // TEXT_TRIGGER_OUT1_PPQ
		{SHORT_TRIGGER_OUT2, CAT_CLOCK, LONG_TRIGGER_OUT2}, // TEXT_TRIGGER_OUT2_PPQ
		{SHORT_MODE, CAT_CLOCK, LONG_TRIGGER_GATE_MODE}, //TEXT_TRIGGER_GATE_MODE
		{SHORT_BAR_RESET_MODE, CAT_SEQUENCER, LONG_BAR_RESET_MODE}, // TEXT_BAR_RESET_MODE
		{SHORT_CHANNEL, CAT_MIDI, LONG_MIDI_CHANNEL}, // TEXT_MIDI_CHAN_GLOBAL
		{SHORT_PWM, CAT_OSC, LONG_PWM}, // PWM
		{SHORT_TYPE, CAT_FX, LONG_TYPE},  //TEXT_FX_TYPE
		{SHORT_OUT,CAT_FX,LONG_AUDIO_OUT},  //TEXT_FX_ROUTING*/
		{SHORT_DRY_WET, CAT_FX, LONG_DRY_WET},  //TEXT_FX_DRY_WET*/


		{SHORT_DRIVE, CAT_FX, LONG_DRIVE},/*TEXT_FX_DIST_DRIVE*/
		{SHORT_COLOR, CAT_FX, LONG_COLOR},/*TEXT_FX_DIST_P1*/
		{SHORT_RATIO, CAT_FX, LONG_RATIO},/*TEXT_FX_RATIO*/
		{SHORT_ATTACK, CAT_FX, LONG_ATTACK},/*TEXT_FX_COMP_ATTACK*/
		{SHORT_DECAY, CAT_FX, LONG_DECAY},/*TEXT_FX_COMP_DECAY*/
		{SHORT_THRESH, CAT_FX, LONG_THRESH},/*TEXT_FX_COMP_THRESHOLD*/
		{SHORT_FREQ, CAT_FX, LONG_FREQ},/*TEXT_FX_FREQ*/
		{SHORT_WAVE, CAT_FX, LONG_WAVE},/*TEXT_FX_WAVE*/
		{SHORT_VOL, CAT_FX, LONG_VOL},/*TEXT_FX_VOLUME*/
		{SHORT_TONE, CAT_FX, LONG_TONE},/*TEXT_FX_TONE*/
		{SHORT_GAIN, CAT_FX, LONG_GAIN},/*TEXT_FX_GAIN*/
		{SHORT_FEEDBACK, CAT_FX, LONG_FEEDBACK},/*TEXT_FX_FEEDBACK*/
		{SHORT_RANGE, CAT_FX, LONG_RANGE},/*TEXT_FX_RANGE*/
		{SHORT_TIME, CAT_FX, LONG_TIME},/*TEXT_FX_TIME*/
		{SHORT_PRE, CAT_FX, LONG_PREDELAY},/*TEXT_FX_PREDELAY*/
		{SHORT_REF, CAT_FX, LONG_REFLECTION},/*TEXT_FX_REFLECTION*/
		{SHORT_P1, CAT_FX, LONG_P1},/*TEXT_FX_P1*/
		{SHORT_P2, CAT_FX, LONG_P2},/*TEXT_FX_P2*/
		{SHORT_P3, CAT_FX, LONG_P3},/*TEXT_FX_P3*/
		{SHORT_P4, CAT_FX, LONG_P4},/*TEXT_FX_P4*/
		{SHORT_KCM, CAT_GLOBAL, LONG_PATTERN_MODE},/*TEXT_AUTO_SWITCH_KIT*/

		{SHORT_DEST, CAT_MOD, LONG_DEST_PARAM},/*TEXT_CV_DEST*/
		{SHORT_AMNT, CAT_MOD, LONG_AMOUNT},/*TEXT_CV_AMT*/
		{SHORT_SRC, CAT_MOD, LONG_SRC}, /*TEXT_CV_SRC*/
		{SHORT_1VOCT, CAT_MOD, LONG_1VOCT},/*TEXT_1VOCT*/

		{SHORT_CV, CAT_GLOBAL, LONG_CV},/*TEXT_CV_SAVE*/
		{SHORT_MORPH_TARGET, CAT_SOUND, LONG_MORPH_TARGET},
        {SHORT_ENGINE, CAT_VOICE, LONG_ENGINE},
        {SHORT_TK_PITCH_CURVE, CAT_VOICE, LONG_TK_PITCH_CURVE},
        {SHORT_TK_AMP_CURVE, CAT_VOICE, LONG_TK_AMP_CURVE},
        {SHORT_TK_DIRECTION, CAT_VOICE, LONG_TK_DIRECTION},
        {SHORT_TK_RELEASE, CAT_VOICE, LONG_TK_RELEASE},
        {SHORT_TK_ATTACK_TYPE, CAT_VOICE, LONG_TK_ATTACK_TYPE},
        {SHORT_TK_ATTACK_TUNE, CAT_VOICE, LONG_TK_ATTACK_TUNE},
        {SHORT_TK_BODY, CAT_VOICE, LONG_TK_BODY},
        {SHORT_TK_DRIVE_TYPE, CAT_VOICE, LONG_TK_DRIVE_TYPE},
        {SHORT_TK_DRIVE_MIX, CAT_VOICE, LONG_TK_DRIVE_MIX},
        {SHORT_TK_LOW_CUT, CAT_VOICE, LONG_TK_LOW_CUT},
        {SHORT_TK_HIGH_CUT, CAT_VOICE, LONG_TK_HIGH_CUT},
        {SHORT_TK_LOW_CUT_POST, CAT_VOICE, LONG_TK_LOW_CUT_POST},
        {SHORT_TK_SYMMETRIC, CAT_VOICE, LONG_TK_SYMMETRIC},
        {SHORT_TK_SATURATION, CAT_VOICE, LONG_TK_SATURATION},
        {SHORT_TK_CLIP, CAT_VOICE, LONG_TK_CLIP},
        {SHORT_TK_CLIP_MODE, CAT_VOICE, LONG_TK_CLIP_MODE},
        {SHORT_TK_POST_COMP, CAT_VOICE, LONG_TK_POST_COMP},
        {SHORT_TK_WET_BOOST, CAT_VOICE, LONG_TK_WET_BOOST},
        {SHORT_TK_WET_GAIN, CAT_VOICE, LONG_TK_WET_GAIN},
        {SHORT_TK_TRANSIENT, CAT_VOICE, LONG_TK_TRANSIENT},
        {SHORT_TK_FAT, CAT_VOICE, LONG_TK_FAT},
        {SHORT_MH_SOURCE, CAT_VOICE, LONG_MH_SOURCE},
        {SHORT_MH_HOLD, CAT_VOICE, LONG_MH_HOLD},
        {SHORT_MH_LOW, CAT_VOICE, LONG_MH_LOW},
        {SHORT_SEND_A, CAT_FX, LONG_SEND_A},
        {SHORT_SEND_B, CAT_FX, LONG_SEND_B},
        {SHORT_RETURN_A, CAT_FX, LONG_RETURN_A},
        {SHORT_RETURN_B, CAT_FX, LONG_RETURN_B},
        {SHORT_FX_TYPE_A, CAT_FX, LONG_FX_TYPE_A},
        {SHORT_FX_TYPE_B, CAT_FX, LONG_FX_TYPE_B},
        {SHORT_SEND_C, CAT_FX, LONG_SEND_C},
        {SHORT_RETURN_C, CAT_FX, LONG_RETURN_C},
        {SHORT_FX_TYPE_C, CAT_FX, LONG_FX_TYPE_C},
        {SHORT_FX_DAMPING, CAT_FX, LONG_FX_DAMPING},
        {SHORT_FX_SIZE, CAT_FX, LONG_FX_SIZE},
        {SHORT_FX_LOW_CUT, CAT_FX, LONG_FX_LOW_CUT},
        {SHORT_FX_STEREO, CAT_FX, LONG_FX_STEREO},
        {SHORT_ATTACK, CAT_FILTER, LONG_ATTACK},
        {SHORT_DECAY, CAT_FILTER, LONG_DECAY},
        {SHORT_AMNT, CAT_FILTER, LONG_AMOUNT},
        {SHORT_FX_MIX_A, CAT_FX, LONG_FX_MIX_A},
        {SHORT_FX_MIX_B, CAT_FX, LONG_FX_MIX_B},
        {SHORT_FX_MIX_C, CAT_FX, LONG_FX_MIX_C},
        {SHORT_FX_BYPASS_A, CAT_FX, LONG_FX_BYPASS_A},
        {SHORT_FX_BYPASS_B, CAT_FX, LONG_FX_BYPASS_B},
        {SHORT_FX_BYPASS_C, CAT_FX, LONG_FX_BYPASS_C},
        {SHORT_FX_DIRECT, CAT_FX, LONG_FX_DIRECT},
        {SHORT_CUTOFF_OFFSET, CAT_FILTER, LONG_CUTOFF_OFFSET},
        {SHORT_DUCK_DEPTH, CAT_VOICE, LONG_DUCK_DEPTH},
        {SHORT_ASP_WAV, CAT_VOICE, LONG_ASP_WAV},
        {SHORT_ASP_START, CAT_VOICE, LONG_ASP_START},
        {SHORT_ASP_END, CAT_VOICE, LONG_ASP_END},
        {SHORT_ACP_SNARE_MIX, CAT_VOICE, LONG_ACP_SNARE_MIX},
        {SHORT_ACP_CLAP_PITCH, CAT_VOICE, LONG_ACP_CLAP_PITCH},
        {SHORT_ACP_BODY_PITCH, CAT_VOICE, LONG_ACP_BODY_PITCH},
        {SHORT_ACP_NOISE_PITCH, CAT_VOICE, LONG_ACP_NOISE_PITCH},
        {SHORT_ACP_DECAY_TIME, CAT_VOICE, LONG_ACP_DECAY_TIME},
        {SHORT_ACP_GATE_TIME, CAT_VOICE, LONG_ACP_GATE_TIME},
        {SHORT_ACP_GATE_AMOUNT, CAT_VOICE, LONG_ACP_GATE_AMOUNT},
        {SHORT_ACP_CLAP_SPACING, CAT_VOICE, LONG_ACP_CLAP_SPACING},
        {SHORT_ACP_ACCENT, CAT_VOICE, LONG_ACP_ACCENT},
        {SHORT_ACP_CLAP_ROOM, CAT_VOICE, LONG_ACP_CLAP_ROOM},
        {SHORT_ACP_SNARE_BODY, CAT_VOICE, LONG_ACP_SNARE_BODY},
        {SHORT_ACP_HEAD_SHAPE, CAT_VOICE, LONG_ACP_HEAD_SHAPE},
        {SHORT_ACP_WIRES, CAT_VOICE, LONG_ACP_WIRES},
        {SHORT_ACP_CLAP_TONE, CAT_VOICE, LONG_ACP_CLAP_TONE},
        {SHORT_ACP_SNARE_TONE, CAT_VOICE, LONG_ACP_SNARE_TONE},
        {SHORT_ACP_SNARE_SNAP, CAT_VOICE, LONG_ACP_SNARE_SNAP},
        {SHORT_MH_HPF, CAT_VOICE, LONG_MH_HPF},
#ifdef FREAKIT_EURO_STANDARD
        {SHORT_ASB_OCT, CAT_VOICE, LONG_ASB_OCT},
        {SHORT_ASB_SUS, CAT_VOICE, LONG_ASB_SUS},
        {SHORT_ASB_RNG, CAT_VOICE, LONG_ASB_RNG},
        {SHORT_ASB_TIM, CAT_VOICE, LONG_ASB_TIM},
        {SHORT_ASB_CRV, CAT_VOICE, LONG_ASB_CRV},
        {SHORT_ASB_SUB, CAT_VOICE, LONG_ASB_SUB},
        {SHORT_MH_OPEN_VOL, CAT_VOICE, LONG_MH_OPEN_VOL},
        {SHORT_MH_CLOSED_VOL, CAT_VOICE, LONG_MH_CLOSED_VOL},
#endif





};

//---------------------------------------------------------------
// Parameter types. These correspond with ParamEnums and entries in parameter_values
const enum Datatypes PROGMEM parameter_dtypes[NUM_PARAMS] = {
	    /*PAR_NONE*/ 			DTYPE_0B127,							// 0
	    /*PAR_OSC_WAVE_DRUM1*/ 	DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_OSC_WAVE_DRUM2*/ 	DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_OSC_WAVE_DRUM3*/ 	DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_OSC_WAVE_SNARE*/  DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*NRPN_DATA_ENTRY_COARSE*/ DTYPE_0B127,
	    /*PAR_WAVE1_CYM*/  		DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_WAVE1_HH*/  		DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_COARSE1*/ 		DTYPE_PM63,//DTYPE_0B127,
	    /*PAR_FINE1*/ 			DTYPE_PM63,
	    /*PAR_COARSE2*/			DTYPE_PM63,//DTYPE_0B127,,							// 10
	    /*PAR_FINE2*/ 			DTYPE_PM63,
	    /*PAR_COARSE3*/ 		DTYPE_PM63,//DTYPE_0B127,,
	    /*PAR_FINE3*/ 			DTYPE_PM63,
	    /*PAR_COARSE4*/ 		DTYPE_PM63,//DTYPE_0B127,,
	    /*PAR_FINE4*/ 			DTYPE_PM63,
	    /*PAR_COARSE5*/			DTYPE_PM63,//DTYPE_0B127,,
	    /*PAR_FINE5*/ 			DTYPE_PM63,
	    /*PAR_COARSE6*/ 		DTYPE_PM63,//DTYPE_0B127,,
	    /*PAR_FINE6*/ 			DTYPE_PM63,
	    /*PAR_MOD_WAVE_DRUM1*/  DTYPE_MENU | (MENU_WAVEFORM<<8),		//20
	    /*PAR_MOD_WAVE_DRUM2*/  DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_MOD_WAVE_DRUM3*/  DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_WAVE2_CYM*/ 		DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_WAVE3_CYM*/ 		DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_WAVE2_HH*/ 		DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_WAVE3_HH*/ 		DTYPE_MENU | (MENU_WAVEFORM<<8),
	    /*PAR_NOISE_FREQ1*/ 	DTYPE_0B127,
	    /*PAR_MIX1*/ 			DTYPE_0B127,
	    /*PAR_MOD_OSC_F1_CYM*/ 	DTYPE_PM63,//DTYPE_0B127,,
	    /*PAR_MOD_OSC_F2_CYM*/ 	DTYPE_PM63,//DTYPE_0B127,,							//30
	    /*PAR_MOD_OSC_GAIN1_CYM*/ DTYPE_0B127,
	    /*PAR_MOD_OSC_GAIN2_CYM*/ DTYPE_0B127,
	    /*PAR_MOD_OSC_F1*/ 		DTYPE_PM63,//DTYPE_0B127,,
	    /*PAR_MOD_OSC_F2*/ 		DTYPE_PM63,//DTYPE_0B127,,
	    /*PAR_MOD_OSC_GAIN1*/ 	DTYPE_0B127,
	    /*PAR_MOD_OSC_GAIN2*/ 	DTYPE_0B127,
	    /*PAR_FILTER_FREQ_1*/ 	DTYPE_0B127,
	    /*PAR_FILTER_FREQ_2*/ 	DTYPE_0B127,
	    /*PAR_FILTER_FREQ_3*/ 	DTYPE_0B127,
	    /*PAR_FILTER_FREQ_4*/ 	DTYPE_0B127,							//40
	    /*PAR_FILTER_FREQ_5*/ 	DTYPE_0B127,
	    /*PAR_FILTER_FREQ_6*/ 	DTYPE_0B127,
	    /*PAR_RESO_1*/ 			DTYPE_0B127,
	    /*PAR_RESO_2*/ 			DTYPE_0B127,
	    /*PAR_RESO_3*/ 			DTYPE_0B127,
	    /*PAR_RESO_4*/ 			DTYPE_0B127,
	    /*PAR_RESO_5*/ 			DTYPE_0B127,
	    /*PAR_RESO_6*/ 			DTYPE_0B127,
	    /*PAR_VELOA1*/ 			DTYPE_0B127,
	    /*PAR_VELOD1*/ 			DTYPE_0B127,							//50
	    /*PAR_VELOA2*/ 			DTYPE_0B127,
	    /*PAR_VELOD2*/ 			DTYPE_0B127,
	    /*PAR_VELOA3*/ 			DTYPE_0B127,
	    /*PAR_VELOD3*/ 			DTYPE_0B127,
	    /*PAR_VELOA4*/ 			DTYPE_0B127,
	    /*PAR_VELOD4*/ 			DTYPE_0B127,
	    /*PAR_VELOA5*/ 			DTYPE_0B127,
	    /*PAR_VELOD5*/ 			DTYPE_0B127,
	    /*PAR_VELOA6*/ 			DTYPE_0B127,
	    /*PAR_VELOD6_CLOSED*/ 	DTYPE_0B127,							//60
	    /*PAR_VELOD6_OPEN*/ 	DTYPE_0B127,
	    /*PAR_VOL_SLOPE1*/ 		DTYPE_0B127,
	    /*PAR_VOL_SLOPE2*/ 		DTYPE_0B127,
	    /*PAR_VOL_SLOPE3*/ 		DTYPE_0B127,
	    /*PAR_VOL_SLOPE4*/ 		DTYPE_0B127,
	    /*PAR_VOL_SLOPE5*/ 		DTYPE_0B127,
	    /*PAR_VOL_SLOPE6*/ 		DTYPE_0B127,
	    /*PAR_REPEAT4*/ 		DTYPE_0B127,
	    /*PAR_REPEAT5*/ 		DTYPE_0B127,
	    /*PAR_MOD_EG1*/ 		DTYPE_0B127,							//70
	    /*PAR_MOD_EG2*/ 		DTYPE_0B127,
	    /*PAR_MOD_EG3*/ 		DTYPE_0B127,
	    /*PAR_MOD_EG4*/ 		DTYPE_0B127,
	    /*PAR_MODAMNT1*/ 		DTYPE_0B127,
	    /*PAR_MODAMNT2*/ 		DTYPE_0B127,
	    /*PAR_MODAMNT3*/ 		DTYPE_0B127,
	    /*PAR_MODAMNT4*/ 		DTYPE_0B127,
	    /*PAR_PITCH_SLOPE1*/ 	DTYPE_0B127,
	    /*PAR_PITCH_SLOPE2*/ 	DTYPE_0B127,
	    /*PAR_PITCH_SLOPE3*/ 	DTYPE_0B127,							//80
	    /*PAR_PITCH_SLOPE4*/ 	DTYPE_0B127,
	    /*PAR_FMAMNT1*/ 		DTYPE_0B127,
	    /*PAR_FM_FREQ1*/ 		DTYPE_PM63,//DTYPE_0B127,
	    /*PAR_FMAMNT2*/ 		DTYPE_0B127,
	    /*PAR_FM_FREQ2*/ 		DTYPE_PM63,//DTYPE_0B127,
	    /*PAR_FMAMNT3*/ 		DTYPE_0B127,
	    /*PAR_FM_FREQ3*/ 		DTYPE_PM63,//DTYPE_0B127,
	    /*PAR_VOL1*/ 			DTYPE_0B127,
	    /*PAR_VOL2*/ 			DTYPE_0B127,
	    /*PAR_VOL3*/ 			DTYPE_0B127,							//90
	    /*PAR_VOL4*/ 			DTYPE_0B127,
	    /*PAR_VOL5*/ 			DTYPE_0B127,
	    /*PAR_VOL6*/ 			DTYPE_0B127,
	    /*PAR_PAN1*/ 			DTYPE_PM63,
	    /*PAR_PAN2*/ 			DTYPE_PM63,
	    /*PAR_PAN3*/ 			DTYPE_PM63,
	    /*NRPN_FINE*/ 			DTYPE_0B127,
	    /*NRPN_COARSE*/ 		DTYPE_0B127,
	    /*PAR_PAN4*/ 			DTYPE_PM63,
	    /*PAR_PAN5*/ 			DTYPE_PM63,								//100
	    /*PAR_PAN6*/ 			DTYPE_PM63,
	    /*PAR_DRIVE1*/ 			DTYPE_0B127,
	    /*PAR_DRIVE2*/ 			DTYPE_0B127,
	    /*PAR_DRIVE3*/ 			DTYPE_0B127,
	    /*PAR_SNARE_DISTORTION*/ DTYPE_0B127,
	    /*PAR_CYMBAL_DISTORTION*/ DTYPE_0B127,
	    /*PAR_HAT_DISTORTION*/ 	DTYPE_0B127,
	    /*PAR_VOICE_DECIMATION1*/ DTYPE_0B127,
	    /*PAR_VOICE_DECIMATION2*/ DTYPE_0B127,
	    /*PAR_VOICE_DECIMATION3*/ DTYPE_0B127,							//110
	    /*PAR_VOICE_DECIMATION4*/ DTYPE_0B127,
	    /*PAR_VOICE_DECIMATION5*/ DTYPE_0B127,
	    /*PAR_VOICE_DECIMATION6*/ DTYPE_0B127,
	    /*PAR_VOICE_DECIMATION_ALL */ DTYPE_0B127,
	    /*PAR_FREQ_LFO1 */ 		DTYPE_0B127,
	    /*PAR_FREQ_LFO2*/		DTYPE_0B127,
	    /*PAR_FREQ_LFO3*/ 		DTYPE_0B127,
	    /*PAR_FREQ_LFO4*/ 		DTYPE_0B127,
	    /*PAR_FREQ_LFO5*/ 		DTYPE_0B127,
	    /*PAR_FREQ_LFO6*/ 		DTYPE_0B127,							//120
	    /*PAR_AMOUNT_LFO1*/		DTYPE_0B127,
	    /*PAR_AMOUNT_LFO2*/ 	DTYPE_0B127,
	    /*PAR_AMOUNT_LFO3*/ 	DTYPE_0B127,
	    /*PAR_AMOUNT_LFO4*/		DTYPE_0B127,
	    /*PAR_AMOUNT_LFO5*/ 	DTYPE_0B127,
	    /*PAR_AMOUNT_LFO6*/ 	DTYPE_0B127,
	    /*PAR_RESERVED4*/ 		DTYPE_0B127,
	    /*PAR_FILTER_DRIVE_1*/ 	DTYPE_0B127,
	    /*PAR_FILTER_DRIVE_2*/ 	DTYPE_0B127,
	    /*PAR_FILTER_DRIVE_3*/ 	DTYPE_0B127,							//130
	    /*PAR_FILTER_DRIVE_4*/ 	DTYPE_0B127,
	    /*PAR_FILTER_DRIVE_5*/ 	DTYPE_0B127,
	    /*PAR_FILTER_DRIVE_6*/	DTYPE_0B127,
	    /*PAR_MIX_MOD_1*/ 		DTYPE_MENU | (MENU_MIX_FM<<8),
	    /*PAR_MIX_MOD_2*/ 		DTYPE_MENU | (MENU_MIX_FM<<8),
	    /*PAR_MIX_MOD_3*/ 		DTYPE_MENU | (MENU_MIX_FM<<8),
	    /*PAR_VOLUME_MOD_ON_OFF1*/ DTYPE_ON_OFF,
	    /*PAR_VOLUME_MOD_ON_OFF2*/ DTYPE_ON_OFF,
	    /*PAR_VOLUME_MOD_ON_OFF3*/ DTYPE_ON_OFF,
	    /*PAR_VOLUME_MOD_ON_OFF4*/ DTYPE_ON_OFF,						//140
	    /*PAR_VOLUME_MOD_ON_OFF5*/ DTYPE_ON_OFF,
	    /*PAR_VOLUME_MOD_ON_OFF6*/ DTYPE_ON_OFF,
	    /*PAR_VELO_MOD_AMT_1*/ 	DTYPE_0B127,
	    /*PAR_VELO_MOD_AMT_2*/ 	DTYPE_0B127,
	    /*PAR_VELO_MOD_AMT_3*/ 	DTYPE_0B127,
	    /*PAR_VELO_MOD_AMT_4*/ 	DTYPE_0B127,
	    /*PAR_VELO_MOD_AMT_5*/ 	DTYPE_0B127,
	    /*PAR_VELO_MOD_AMT_6*/ 	DTYPE_0B127,
	    /*PAR_VEL_DEST_1*/ 		DTYPE_TARGET_SELECTION_VELO,
	    /*PAR_VEL_DEST_2*/ 		DTYPE_TARGET_SELECTION_VELO,			//150
	    /*PAR_VEL_DEST_3*/ 		DTYPE_TARGET_SELECTION_VELO,
	    /*PAR_VEL_DEST_4*/ 		DTYPE_TARGET_SELECTION_VELO,
	    /*PAR_VEL_DEST_5*/ 		DTYPE_TARGET_SELECTION_VELO,
	    /*PAR_VEL_DEST_6*/ 		DTYPE_TARGET_SELECTION_VELO,
	    /*PAR_WAVE_LFO1*/ 		DTYPE_MENU | (MENU_LFO_WAVES<<8),
	    /*PAR_WAVE_LFO2*/ 		DTYPE_MENU | (MENU_LFO_WAVES<<8),
	    /*PAR_WAVE_LFO3*/ 		DTYPE_MENU | (MENU_LFO_WAVES<<8),
	    /*PAR_WAVE_LFO4 */ 		DTYPE_MENU | (MENU_LFO_WAVES<<8),
	    /*PAR_WAVE_LFO5*/ 		DTYPE_MENU | (MENU_LFO_WAVES<<8),
	    /*PAR_WAVE_LFO6*/ 		DTYPE_MENU | (MENU_LFO_WAVES<<8),		//160
	    /*PAR_VOICE_LFO1*/ 		DTYPE_VOICE_LFO,
	    /*PAR_VOICE_LFO2*/ 		DTYPE_VOICE_LFO,
	    /*PAR_VOICE_LFO3*/ 		DTYPE_VOICE_LFO,
	    /*PAR_VOICE_LFO4*/ 		DTYPE_VOICE_LFO,
	    /*PAR_VOICE_LFO5*/ 		DTYPE_VOICE_LFO,
	    /*PAR_VOICE_LFO6*/ 		DTYPE_VOICE_LFO,
	    /*PAR_TARGET_LFO1*/ 	DTYPE_TARGET_SELECTION_LFO,
	    /*PAR_TARGET_LFO2*/ 	DTYPE_TARGET_SELECTION_LFO,
	    /*PAR_TARGET_LFO3*/ 	DTYPE_TARGET_SELECTION_LFO,
	    /*PAR_TARGET_LFO4*/ 	DTYPE_TARGET_SELECTION_LFO,				//170
	    /*PAR_TARGET_LFO5*/ 	DTYPE_TARGET_SELECTION_LFO,
	    /*PAR_TARGET_LFO6*/ 	DTYPE_TARGET_SELECTION_LFO,
	    /*PAR_RETRIGGER_LFO1*/ 	DTYPE_MENU | (MENU_RETRIGGER<<8),
	    /*PAR_RETRIGGER_LFO2*/ 	DTYPE_MENU | (MENU_RETRIGGER<<8),
	    /*PAR_RETRIGGER_LFO3*/ 	DTYPE_MENU | (MENU_RETRIGGER<<8),
	    /*PAR_RETRIGGER_LFO4*/ 	DTYPE_MENU | (MENU_RETRIGGER<<8),
	    /*PAR_RETRIGGER_LFO5*/ 	DTYPE_MENU | (MENU_RETRIGGER<<8),
	    /*PAR_RETRIGGER_LFO6*/ 	DTYPE_MENU | (MENU_RETRIGGER<<8),
	    /*PAR_SYNC_LFO1*/ 		DTYPE_MENU | (MENU_SYNC_RATES<<8),
	    /*PAR_SYNC_LFO2*/ 		DTYPE_MENU | (MENU_SYNC_RATES<<8),		//180
	    /*PAR_SYNC_LFO3*/ 		DTYPE_MENU | (MENU_SYNC_RATES<<8),
	    /*PAR_SYNC_LFO4*/ 		DTYPE_MENU | (MENU_SYNC_RATES<<8),
	    /*PAR_SYNC_LFO5*/ 		DTYPE_MENU | (MENU_SYNC_RATES<<8),
	    /*PAR_SYNC_LFO6*/ 		DTYPE_MENU | (MENU_SYNC_RATES<<8),
	    /*PAR_OFFSET_LFO1*/ 	DTYPE_0B127,
	    /*PAR_OFFSET_LFO2*/ 	DTYPE_0B127,
	    /*PAR_OFFSET_LFO3*/ 	DTYPE_0B127,
	    /*PAR_OFFSET_LFO4*/ 	DTYPE_0B127,
	    /*PAR_OFFSET_LFO5*/ 	DTYPE_0B127,
	    /*PAR_OFFSET_LFO6*/ 	DTYPE_0B127,							//190
	    /*PAR_FILTER_TYPE_1*/ 	DTYPE_MENU | (MENU_FILTER<<8),
	    /*PAR_FILTER_TYPE_2*/ 	DTYPE_MENU | (MENU_FILTER<<8),
	    /*PAR_FILTER_TYPE_3*/ 	DTYPE_MENU | (MENU_FILTER<<8),
	    /*PAR_FILTER_TYPE_4*/ 	DTYPE_MENU | (MENU_FILTER<<8),
	    /*PAR_FILTER_TYPE_5*/ 	DTYPE_MENU | (MENU_FILTER<<8),
	    /*PAR_FILTER_TYPE_6*/ 	DTYPE_MENU | (MENU_FILTER<<8),
	    /*PAR_TRANS1_VOL*/ 		DTYPE_0B127,
	    /*PAR_TRANS2_VOL*/ 		DTYPE_0B127,
	    /*PAR_TRANS3_VOL*/ 		DTYPE_0B127,
	    /*PAR_TRANS4_VOL*/ 		DTYPE_0B127,							//200
	    /*PAR_TRANS5_VOL*/ 		DTYPE_0B127,
	    /*PAR_TRANS6_VOL*/ 		DTYPE_0B127,
	    /*PAR_TRANS1_WAVE*/ 	DTYPE_MENU | (MENU_TRANS<<8),
	    /*PAR_TRANS2_WAVE*/ 	DTYPE_MENU | (MENU_TRANS<<8),
	    /*PAR_TRANS3_WAVE*/ 	DTYPE_MENU | (MENU_TRANS<<8),
	    /*PAR_TRANS4_WAVE*/ 	DTYPE_MENU | (MENU_TRANS<<8),
	    /*PAR_TRANS5_WAVE*/ 	DTYPE_MENU | (MENU_TRANS<<8),
	    /*PAR_TRANS6_WAVE*/ 	DTYPE_MENU | (MENU_TRANS<<8),
	    /*PAR_TRANS1_FREQ*/ 	DTYPE_0B127,
	    /*PAR_TRANS2_FREQ*/ 	DTYPE_0B127,							//210
	    /*PAR_TRANS3_FREQ*/ 	DTYPE_0B127,
	    /*PAR_TRANS4_FREQ*/ 	DTYPE_0B127,
	    /*PAR_TRANS5_FREQ*/ 	DTYPE_0B127,
	    /*PAR_TRANS6_FREQ*/ 	DTYPE_0B127,
	    /*PAR_AUDIO_OUT1*/ 		DTYPE_MENU | (MENU_AUDIO_OUT<<8),
	    /*PAR_AUDIO_OUT2*/ 		DTYPE_MENU | (MENU_AUDIO_OUT<<8),
	    /*PAR_AUDIO_OUT3*/ 		DTYPE_MENU | (MENU_AUDIO_OUT<<8),
	    /*PAR_AUDIO_OUT4*/ 		DTYPE_MENU | (MENU_AUDIO_OUT<<8),
	    /*PAR_AUDIO_OUT5*/ 		DTYPE_MENU | (MENU_AUDIO_OUT<<8),
	    /*PAR_AUDIO_OUT6*/ 		DTYPE_MENU | (MENU_AUDIO_OUT<<8),		//220
	    // these 7
	    /*CV_1VOCT_1*/		DTYPE_NOTE_NAME,
	    /*CV_1VOCT_2*/		DTYPE_NOTE_NAME,
	    /*CV_1VOCT_3*/		DTYPE_NOTE_NAME,
	    /*CV_1VOCT_4*/		DTYPE_NOTE_NAME,
	    /*CV_1VOCT_5*/		DTYPE_NOTE_NAME,
	    /*CV_1VOCT_6*/		DTYPE_NOTE_NAME,
	    /*PAR_UNUSED7*/		DTYPE_NOTE_NAME,

		/*PAR_PWM_1,*/			DTYPE_0B127,
		/*PAR_PWM_2,*/			DTYPE_0B127,
		/*PAR_PWM_3,*/			DTYPE_0B127,
		/*PAR_PWM_4,*/			DTYPE_0B127,
		/*PAR_PWM_5,*/			DTYPE_0B127,
		/*PAR_PWM_6,*/			DTYPE_0B127,

		/*PAR_FX_TYPE*/			DTYPE_MENU | (MENU_FX<<8),
		/*TEXT_FX_ROUTING*/		DTYPE_MENU | (MENU_AUDIO_OUT_FX<<8),
		/*TEXT_FX_AMOUNT*/		DTYPE_0B100,

		/*PAR_FX_DIST_TYPE*/ 	DTYPE_MENU| (MENU_DIST<<8),
		/*PAR_FX_P1*/			DTYPE_0B127,
		/*PAR_FX_P2*/			DTYPE_0B127,
		/*PAR_FX_P3*/			DTYPE_0B127,
		/*PAR_FX_P4*/			DTYPE_0B127,
		/*PAR_FX_RATIO*/		DTYPE_MENU | (MENU_RATIO<<8),
		/*PAR_FX_WAVE*/			DTYPE_MENU | (MENU_WAVEFORM<<8),
		/*PAR_FX_REVERB_TYPE*/	DTYPE_MENU | (MENU_REVERB<<8),
		/*PAR_FX_DELAY_TYPE*/	DTYPE_MENU | (MENU_DELAY<<8),
		/*PAR_MORPH_KIT_DEST*/	DTYPE_0B127,

		/*PAR_CV_DEST_1*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_2*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_3*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_4*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_5*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_6*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_7*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_8*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_9*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_10*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_11*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_12*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_13*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_14*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_15*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_16*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_17*/		DTYPE_TARGET_SELECTION_CV,
		/*PAR_CV_DEST_18*/		DTYPE_TARGET_SELECTION_CV,

		/*PAR_CV_MOD_AMT_1*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_2*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_3*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_4*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_5*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_6*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_7*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_8*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_9*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_10*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_11*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_12*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_13*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_14*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_15*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_16*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_17*/	DTYPE_0B100,
		/*PAR_CV_MOD_AMT_18*/	DTYPE_0B100,

		/*PAR_CV_SRC_1*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_2*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_3*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_4*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_5*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_6*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_7*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_8*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_9*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_10*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_11*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_12*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_13*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_14*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_15*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_16*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_17*/		DTYPE_MENU | (MENU_CV_SRC<<8),
		/*PAR_CV_SRC_18*/		DTYPE_MENU | (MENU_CV_SRC<<8),


	    [PAR_RACK_ENGINE ... PAR_RACK_ENGINE+5] = DTYPE_MENU | (MENU_ENGINE<<8),
        [PAR_ROLL] = /*PAR_ROLL*/ 			DTYPE_MENU | (MENU_ROLL_RATES<<8),
	    /*PAR_MORPH*/ 			DTYPE_0B255,
	    /*PAR_ACTIVE_STEP */ 	DTYPE_0B127,							//230
	    /*PAR_STEP_VOLUME*/ 	DTYPE_0B127,
	    /*PAR_STEP_PROB*/ 		DTYPE_0B100,
	    /*PAR_STEP_NOTE*/ 		DTYPE_NOTE_NAME,
	    /*PAR_EUKLID_LENGTH*/ 	DTYPE_1B16,
	    /*PAR_EUKLID_STEPS*/ 	DTYPE_1B16,
	    /*PAR_EUKLID_ROTATION*/	DTYPE_0B15,
	    /*PAR_AUTOM_TRACK*/ 	DTYPE_0b1,
	    /*PAR_P1_DEST*/ 		DTYPE_0B127,//DTYPE_AUTOM_TARGET, ->unused in module
	    /*PAR_P2_DEST*/ 		DTYPE_0B127,//DTYPE_AUTOM_TARGET, ->unused in module,
	    /*PAR_P1_VAL*/ 			DTYPE_0B127,							//240
	    /*PAR_P2_VAL*/ 			DTYPE_0B127,
	    /*PAR_SHUFFLE*/ 		DTYPE_0B127,
	    /*PAR_UNUSED*/ 			DTYPE_0B127,
	    /*PAR_PATTERN_NEXT*/ 	DTYPE_MENU | (MENU_NEXT_PATTERN<<8),
	    /*PAR_TRACK_LENGTH*/ 	DTYPE_1B64,
	    /*PAR_GLO_SAT*/			DTYPE_0B127,
	    /*PAR_POS_Y*/ 			DTYPE_0B127,
	    /*PAR_FLUX*/ 			DTYPE_0B127,
	    /*PAR_SOM_FREQ*/ 		DTYPE_0B127,
	    /*PAR_TRACK_ROTATION*/  DTYPE_1B16,  //**PATROT this is not shown in menu, but if it were it would really be 0 to 15
		/*PAR_STEP_FLAM*/ 		DTYPE_MENU | (MENU_STEP_FLAM<<8),							//251
		/*PAR_STEP_SHIFT*/		DTYPE_MENU | (MENU_STEP_SHIFT<<8),
	    /*PAR_BPM*/ 			DTYPE_0B255,							//251
	    /*PAR_MIDI_CHAN_1*/ 	DTYPE_1B16,
	    /*PAR_MIDI_CHAN_2*/ 	DTYPE_1B16,
	    /*PAR_MIDI_CHAN_3*/ 	DTYPE_1B16,
	    /*PAR_MIDI_CHAN_4*/ 	DTYPE_1B16,
	    /*PAR_MIDI_CHAN_5*/ 	DTYPE_1B16,
	    /*PAR_MIDI_CHAN_6*/ 	DTYPE_1B16,
	   /*PAR_CV_SAVE*/ 			DTYPE_MENU| (MENU_CV_SAVE<<8),
	    /*PAR_FOLLOW*/ 			DTYPE_ON_OFF,//DTYPE_MENU | (MENU_FOLLOW<<8),
	    /*PAR_QUANTISATION*/ 	DTYPE_MENU | (MENU_SEQ_QUANT<<8),
	    /*PAR_SCREENSAVER_ON_OFF*/ DTYPE_ON_OFF,						//261
	    /*PAR_MIDI_MODE*/ 		DTYPE_MENU | (MENU_MIDI<<8),			  // This is now unused.
	    /*PAR_MIDI_CHAN_7*/ 	DTYPE_1B16,
	    /*PAR_MIDI_ROUTING*/	DTYPE_MENU | (MENU_MIDI_ROUTING<<8),
	    /*PAR_MIDI_FILT_TX*/    DTYPE_MENU | (MENU_MIDI_FILTERING<<8),
	    /*PAR_MIDI_FILT_RX*/    DTYPE_MENU | (MENU_MIDI_FILTERING<<8),
		/*PAR_PRESCALER_CLOCK_IN*/		DTYPE_MENU | (MENU_PPQ_IN<<8),
		/*PAR_PRESCALER_CLOCK_OUT1*/	DTYPE_MENU | (MENU_PPQ_OUT<<8),
		/*PAR_PRESCALER_CLOCK_OUT2*/	DTYPE_MENU | (MENU_PPQ_OUT<<8),
		/*PAR_TRIGGER_GATE_MODE*/	DTYPE_ON_OFF,
	    /*PAR_BAR_RESET_MODE*/  DTYPE_ON_OFF,
	    /*PAR_MIDI_CHAN_GLOBAL*/DTYPE_1B16,		// global midi channel

	    /*PAR_MIDI_NOTE1*/		DTYPE_NOTE_NAME,
	    /*PAR_MIDI_NOTE2*/		DTYPE_NOTE_NAME,
	    /*PAR_MIDI_NOTE3*/		DTYPE_NOTE_NAME,
	    /*PAR_MIDI_NOTE4*/		DTYPE_NOTE_NAME,
	    /*PAR_MIDI_NOTE5*/		DTYPE_NOTE_NAME,
	    /*PAR_MIDI_NOTE6*/		DTYPE_NOTE_NAME,
	    /*PAR_MIDI_NOTE7*/		DTYPE_NOTE_NAME,
		/*PAR_PATTERN_MODE*/ DTYPE_MENU | (MENU_PAT_MODE<<8),
		/*PAR_MORPH_TARGET*/ 	DTYPE_0B127
};



#define NUM_CHARS 76
//beware! rearranging this will break toUpper and toLowerCase functions!
const char characterOrder[NUM_CHARS] =
{
		32, //space
		65, //A
		66,
		67,
		68,
		69,
		70,
		71,
		72,
		73,
		74,
		75,
		76,
		77,
		78,
		79,
		80,
		81,
		82,
		83,
		84,
		85,
		86,
		87,
		88,
		89,
		90, //Z
		97, //a
		98,
		99,
		100,
		101,
		102,
		103,
		104,
		105,
		106,
		107,
		108,
		109,
		110,
		111,
		112,
		113,
		114,
		115,
		116,
		117,
		118,
		119,
		120,
		121,
		122, //z
		48, //0
		49,
		50,
		51,
		52,
		53,
		54,
		55,
		56,
		57, //9
		95, //_
		45, //-
		46, //.
		91, // [
		93, //]
		33, // !
		63, //?
		126, //~
		43, //+
		36, //$
		64,//@
		38,//&
		35//#
};
//-----------------------------------------------------------------------
//                            vars
//-----------------------------------------------------------------------
/** the lower 3 bit indicate the active parameter.
the upper bits indicate the active page no.
 */

char nameEditBuffer[8];

static uint8_t menuIndex = 0;
#if EURORACK_MODULE
#endif

static uint8_t menu_TargetVoiceGapIndex = 0xFF;

uint8_t menu_numSamples = 0;

//preset vars
uint8_t menu_selectedPresetNr[NUM_PRESET_LOCATIONS];
uint8_t menu_loadedPresetNr[NUM_CURRENT];

uint32_t sucessTimer = 0;

uint8_t menu_shownPattern = 0;
uint8_t menu_muteModeActive = 0;
uint8_t menu_activeBar = 0;	//the currently visible bar, selectable with <-> bar buttons
uint8_t menu_songMenuPosition = 0;

/** buffer to minimize the display configuration.
It holds a representation of the display content so only the changed cells have to be updated*/
char currentDisplayBuffer[2][16];	/**< what is currently shown on the LCD*/
char editDisplayBuffer[2][17];		/**< what should be shown on the LCD after the next update. length 17 to allow zero termination without overflow.*/
uint8_t visibleCursor=0;	/* cursor position and whether it's visible rightmost=visible, then row (0,1) then col: ccccrv */
/* calc cursor to location (row, col both zero based) and make visible/invisible */
#define VIS_CURS(r,c,v) (((c) << 2) | ((r) << 1) | (v))
uint8_t menu_activePage = 0;				/**< indicates which menu page is currently shown*/
uint8_t menu_activeVoice = 0;
uint8_t menu_playedPattern = 0;
uint8_t menu_activePatternBank = 0;
static uint8_t editModeActive = 0;			/**< when edit mode is active, only the currently active parameter is shown with full name*/
static uint8_t lastEncoderButton = 0;		/**< stores the state of the encoder button so the edit mode is only switched once when the button is pressed*/

#if EURORACK_MODULE
enum SceneFileAction
{
    SCENE_FILE_LOAD_KIT,
#ifdef LXR_EMBEDDED_DEMO
    SCENE_FILE_LOAD_DEMO,
    SCENE_FILE_LOAD_START,
#endif
    SCENE_FILE_SAVE_KIT,
    SCENE_FILE_COMPONENT_LOAD,
    SCENE_FILE_COMPONENT_SAVE,
    SCENE_FILE_EDIT,
    SCENE_FILE_COPY,
    SCENE_FILE_PASTE,
    SCENE_FILE_COPY_ALL,
    SCENE_FILE_PASTE_ALL,
    SCENE_FILE_CLEAR,
    SCENE_FILE_CLEAR_ALL,
#if LXR_CPU_PROFILE
    SCENE_FILE_MARK,
    SCENE_FILE_EXPORT,
#endif
    SCENE_FILE_ACTIONS
};

enum SceneFileState
{
    SCENE_FILE_CHOOSE,
    SCENE_FILE_SLOT,
    SCENE_FILE_CONFIRM,
    SCENE_FILE_RESULT
};

static const char *const scene_file_labels[SCENE_FILE_ACTIONS] = {
    "Load Kit",
#ifdef LXR_EMBEDDED_DEMO
    "Load Perfdemo", "Load Start Kit",
#endif
    "Save Kit", "Load Sound", "Save Sound", "Edit Scene", "Copy Scene",
    "Paste Scene", "Copy All Scenes", "Paste All Scenes", "Clear Scene", "Clear All Scenes",
#if LXR_CPU_PROFILE
    "Mark Event", "Export Log",
#endif
};

static enum SceneFileAction scene_file_action;
static enum SceneFileState scene_file_state;
static uint8_t scene_file_slot;
static const char *scene_file_result;
static struct {
    uint8_t page, index, mode, fx, duck;
} preset_origin;

static const char *menu_sceneFileLabel(void)
{
    if (preset_origin.fx && scene_file_action == SCENE_FILE_COMPONENT_LOAD) return "Load FX";
    if (preset_origin.fx && scene_file_action == SCENE_FILE_COMPONENT_SAVE) return "Save FX";
    return scene_file_labels[scene_file_action];
}
static uint8_t perf_scene_view;
static uint8_t perf_fx_view;
static uint8_t master_fx_slot, master_fx_editing_type;
static unsigned master_fx_preview_type;
static uint8_t perf_config_view;
static uint8_t perf_config_item;
#if LXR_CPU_PROFILE
static uint8_t infoPage;
enum { CONFIG_INFO = 4, CONFIG_LAST = CONFIG_INFO, INFO_PAGES = 13 };
#else
enum { CONFIG_LAST = 3 };
#endif
static volatile uint8_t perf_display_dirty;
static const char *const perf_sources[] = { "Internal", "CV1", "CV2", "CV3", "CV4", "CV5" };

static void menu_sceneLine(unsigned row, const char *text)
{
    memset(editDisplayBuffer[row], ' ', 16);
    for (unsigned i = 0; i < 16 && text[i]; ++i) {
        const unsigned char c = text[i];
        editDisplayBuffer[row][i] = c >= 32 && c <= 126 ? (char)c : '?';
    }
    editDisplayBuffer[row][16] = 0;
}

/* Only numeric edits use acceleration. Keep lists and navigation detent-based. */
enum { DATA_DUCK = NUM_PARAMS, DATA_AMOUNT = NUM_PARAMS + 8, DATA_MORPH, DATA_FX_SEND };
static int8_t dataDirection;

static int menu_dataDelta(int step, unsigned field)
{
    static unsigned lastField;
    static uint32_t lastTick;
    const uint32_t now = HAL_GetTick();
    const uint32_t interval = now - lastTick;
    const int continuing = step == dataDirection && field == lastField && !lastEncoderButton;
    lastTick = now;
    lastField = field;
    dataDirection = lastEncoderButton ? 0 : step;
    /* Detents queued during SD access can arrive in the same tick. */
    if (!continuing || !interval || interval >= 75) return step;
    return step * (interval < 20 ? 6 : interval < 40 ? 4 : 2);
}

static int menu_numericType(unsigned type)
{
    switch (type & 0xff) {
    case DTYPE_0B255: case DTYPE_0B127: case DTYPE_0B100:
    case DTYPE_PM100: case DTYPE_PM63: case DTYPE_1B64: case DTYPE_NOTE_NAME:
        return 1;
    default:
        return 0;
    }
}

static int menu_sendsPage(void)
{
    return menu_activePage == FX_MODE_PAGE && (menuIndex >> PAGE_SHIFT) == FX_SENDS_PAGE;
}

static void menu_repaintSends(void)
{
    const unsigned selected = menuIndex & MASK_PARAMETER;
    const char source = 'A' + activeSend;
    char line[17];
    const int pan = (int)return_send_pan(activeSend) - 63;
#ifdef FREAKIT_SAFE
    snprintf(line, sizeof line, "FX %c Return PAN", source);
    menu_sceneLine(0, line);
    snprintf(line, sizeof line, "%16d", pan);
    menu_sceneLine(1, line);
    return;
#endif
    if (editModeActive) {
        if (selected == 3) {
            snprintf(line, sizeof line, "FX %c Return Pan", source);
            menu_sceneLine(0, line);
            snprintf(line, sizeof line, "%d", pan);
        } else {
            snprintf(line, sizeof line, "FX %c > FX %c%s", source, 'A' + selected,
                     selected == activeSend ? " LOOP" : "");
            menu_sceneLine(0, line);
            snprintf(line, sizeof line, "Send %3u / 100", return_send_get(activeSend, selected));
        }
        menu_sceneLine(1, line);
        return;
    }
    char labels[17] = "a>a a>b a>c pan ";
    for (unsigned i = 0; i < 3; ++i) labels[4*i] = 'a' + activeSend;
    for (unsigned i = 4*selected; i < 4*selected+3 && i < 16; ++i)
        if (labels[i] >= 'a' && labels[i] <= 'z') labels[i] -= 'a' - 'A';
    menu_sceneLine(0, labels);
    snprintf(line, sizeof line, "%3u %3u %3u %3d", return_send_get(activeSend, 0),
             return_send_get(activeSend, 1), return_send_get(activeSend, 2), pan);
    menu_sceneLine(1, line);
}

static uint8_t menu_adjustSend(unsigned dest, int diff, int reset)
{
    if (dest >= 4 || lxr_perf_editing()) return 0;
    if (dest == 3) {
        int value = reset ? 63 : (int)return_send_pan(activeSend) + diff;
        return return_send_set_pan(activeSend, value < 0 ? 0 : value > 127 ? 127 : value);
    }
    int amount = reset ? 0 : (int)return_send_get(activeSend, dest) + diff;
    return return_send_set(activeSend, dest, amount < 0 ? 0 : amount > 100 ? 100 : amount);
}

static void menu_handleSendEncoder(int increment, int clicked)
{
#ifdef FREAKIT_SAFE
    menuIndex = (FX_SENDS_PAGE << PAGE_SHIFT) | 3;
    if (increment) menu_adjustSend(3, menu_dataDelta(increment, DATA_FX_SEND + activeSend * 4 + 3), 0);
    menu_repaint();
    return;
#endif
    if (clicked) editModeActive = !editModeActive;
    const unsigned dest = menuIndex & MASK_PARAMETER;
    if (increment && editModeActive) {
        menu_adjustSend(dest, menu_dataDelta(increment, DATA_FX_SEND + activeSend * 4 + dest), 0);
    } else if (increment) {
        int next = (int)dest + increment;
        menuIndex = (FX_SENDS_PAGE << PAGE_SHIFT) | (next < 0 ? 0 : next > 3 ? 3 : next);
    }
    menu_repaint();
}

static int menu_duckPage(void)
{
    return menu_activePage == FX_MODE_PAGE && (menuIndex >> PAGE_SHIFT) == FX_DUCK_PAGE;
}

static unsigned menu_duckDisplayedBpm(void)
{
    return duck_kit_mode(activeParameters) ? duck_kit_bpm(activeParameters) : duck_estimated_bpm();
}

static unsigned duck_displayed_bpm;

static int menu_duckBpmPage(void)
{
    return (menuIndex & MASK_PARAMETER) >= 4;
}

static const uint8_t duck_parameter_order[] = {0, 1, 2, 3, 6, 7};
static const char *const duck_parameter_titles[] = {
    "Trigger source", "Time mode", "Envelope shape", "Envelope offset", NULL, NULL, "Tempo", "Exclude voice"
};

static void menu_duckValueText(unsigned position, char value[17])
{
    switch (position) {
    case 0: {
        const unsigned source = duck_kit_source(activeParameters);
        if (!source) snprintf(value, 17, "Off");
        else if (source <= 7) snprintf(value, 17, "Tr%u", source);
        else snprintf(value, 17, "CV%u", source - 7);
        break;
    }
    case 1: snprintf(value, 17, "%s", duck_kit_mode(activeParameters) ? "BPM" : "TRIG"); break;
    case 2: snprintf(value, 17, "%u%%", duck_kit_shape(activeParameters)); break;
    case 3: {
        const int offset = duck_kit_offset(activeParameters);
        if (offset) snprintf(value, 17, "%+d", offset);
        else snprintf(value, 17, "0");
        break;
    }
    case 6:
        duck_displayed_bpm = menu_duckDisplayedBpm();
        if (duck_displayed_bpm) snprintf(value, 17, "%u", duck_displayed_bpm > 9999 ? 9999 : duck_displayed_bpm);
        else snprintf(value, 17, "---");
        break;
    case 7: {
        const unsigned voice = duck_kit_exclude(activeParameters);
        if (voice) snprintf(value, 17, "V%u", voice);
        else snprintf(value, 17, "None");
        break;
    }
    default: value[0] = 0; break;
    }
}

static void menu_repaintDuck(void)
{
    const unsigned selected = menuIndex & MASK_PARAMETER;
    const int bpmPage = menu_duckBpmPage();
    char value[17];
    if (editModeActive && duck_parameter_titles[selected]) {
        const char *label = duck_parameter_titles[selected];
        if (selected == 6) label = duck_kit_mode(activeParameters) ? "Manual BPM" : "Estimated BPM";
        menu_duckValueText(selected, value);
        menu_sceneLine(0, label);
        menu_sceneLine(1, value);
        return;
    }
    char labels[17], line[17] = "                ";
    memcpy(labels, bpmPage ? "duck    bpm excl" : "src time shp ofs", sizeof labels);
    const unsigned labelStart[] = {0, 4, 9, 13, 0, 0, 8, 12};
    for (unsigned col = labelStart[selected]; labels[col] && labels[col] != ' '; ++col)
        if (labels[col] >= 'a' && labels[col] <= 'z') labels[col] -= 'a' - 'A';
    for (unsigned i = bpmPage ? 6 : 0; i <= (bpmPage ? 7 : 3); ++i) {
        menu_duckValueText(i, value);
        const size_t width = strlen(value);
        memcpy(line + (i % 4) * 4 + 4 - width, value, width);
    }
    menu_sceneLine(0, labels);
    menu_sceneLine(1, line);
}

static uint8_t menu_adjustDuck(uint8_t pot, int diff, int reset)
{
    if (lxr_perf_editing()) return 0;
    int previous, min = 0, max = 100, initial = 0;
    const int bpmPage = menu_duckBpmPage();
    if (bpmPage) {
        if (pot == 3) {
            previous = duck_kit_exclude(activeParameters);
            max = 6;
        } else {
            if (pot != 2 || !duck_kit_mode(activeParameters)) return 0;
            previous = duck_kit_bpm(activeParameters);
            min = 30;
            max = 300;
            initial = DUCK_BPM_DEFAULT;
        }
    } else switch (pot) {
    case 0: previous = duck_kit_source(activeParameters); max = 12; break;
    case 1: previous = duck_kit_mode(activeParameters); max = 1; break;
    case 2: previous = duck_kit_shape(activeParameters); break;
    case 3: previous = duck_kit_offset(activeParameters); min = -DUCK_OFFSET_MAX; max = DUCK_OFFSET_MAX; break;
    default: return 0;
    }
    int value = reset ? initial : previous + diff;
    if (value < min) value = min;
    if (value > max) value = max;
    if (value == previous) return 0;
    if (bpmPage) {
        if (pot == 3) duck_kit_set_exclude(activeParameters, value);
        else duck_kit_set_bpm(activeParameters, value);
    } else switch (pot) {
    case 0: duck_kit_set_source(activeParameters, value); break;
    case 1: duck_kit_set_mode(activeParameters, value); break;
    case 2: duck_kit_set_shape(activeParameters, value); break;
    case 3: duck_kit_set_offset(activeParameters, value); break;
    }
    return 1;
}

static void menu_handleDuckEncoder(int increment, int clicked)
{
    if (clicked) editModeActive = !editModeActive;
    if (increment && editModeActive) {
        const unsigned field = menuIndex & MASK_PARAMETER;
        if (field == 2 || field == 3 || field == 6)
            increment = menu_dataDelta(increment, DATA_DUCK + field);
        menu_adjustDuck(menuIndex & 3u, increment, 0);
    } else if (increment) {
        const unsigned selected = menuIndex & MASK_PARAMETER;
        int next = (int)selected - (selected >= 6 ? 2 : 0) + increment;
        const int last = sizeof duck_parameter_order - 1;
        if (next < 0) next = 0;
        if (next > last) next = last;
        menuIndex = (FX_DUCK_PAGE << PAGE_SHIFT) | duck_parameter_order[next];
    }
    menu_repaint();
}

static uint8_t menu_sceneOccupied(unsigned index)
{
    const LxrScene *scene = &lxr_scene_current_bank()->scenes[index];
    return scene->count != 0 || scene->name[0] != 0;
}

static uint8_t menu_adjustSceneAmount(int increment)
{
    if (lxr_perf_source() || lxr_perf_legacy_active()) return 0;
    const unsigned previous = lxr_perf_internal_amount();
    int amount = (int)previous + increment * 10;
    if (amount < 0) amount = 0;
    if (amount > LXR_SCENE_FULL) amount = LXR_SCENE_FULL;
    if ((unsigned)amount == previous) return 0;
    lxr_perf_set_amount((unsigned)amount);
    perf_display_dirty = 1;
    return 1;
}

static void menu_repaintScenePerformance(void)
{
    char line[17];
    const unsigned active = lxr_perf_active();
    const unsigned pending = lxr_perf_pending();
    const unsigned percent = (lxr_perf_amount() + 5) / 10;
    const unsigned source = lxr_perf_source();
    const LxrScene *scene = &lxr_scene_current_bank()->scenes[active];
    const char *name = lxr_perf_legacy_active() ? "KitMorph" :
                       scene->name[0] ? scene->name : scene->count ? "Unnamed" : "Empty";
    snprintf(line, sizeof(line), "Scene %c %.8s", '1' + (char)active, name);
    menu_sceneLine(0, line);
    if (pending < LXR_SCENE_COUNT)
        snprintf(line, sizeof(line), "To S%c %3u%% %s", '1' + (char)pending,
                 percent, source ? perf_sources[source] : "INT");
    else
        snprintf(line, sizeof(line), "Morph %3u%% %s", percent, source ? perf_sources[source] : "INT");
    menu_sceneLine(1, line);
}

static const char *const randomTypes[] = {"VAR", "FUL", "RHY", "TON", "TEX"};
static const char *const randomLocks[] = {"OFF", "PCH", "TIM", "TEX", "P+T", "P+X", "T+X", "ALL"};
static const uint8_t randomLockMasks[] = {0, 2, 1, 4, 3, 6, 5, 7};
static volatile uint8_t randomizerPage, randomizerSplash;
static uint8_t randomCursor, randomDetail;
static uint8_t randomUndoChoice;
static const char *randomNotice;
static uint32_t randomNoticeAt;
static uint8_t randomAmount = 30, randomType, randomLock, randomUndo = LXR_RANDOM_KIT;
static uint8_t randomFlash, randomRevertLeds;
static uint32_t randomOpened, randomFlashAt, randomRevertAt;

int menu_randomizer_open(void) { return randomizerPage; }

void menu_randomizer_set_open(int open)
{
    if (lxr_perf_editing()) return;
    if (open) {
        randomCursor = randomDetail = 0;
        randomNotice = NULL;
        randomOpened = HAL_GetTick();
        randomizerSplash = 1;
        randomFlash = 0;
        randomRevertAt = randomOpened - 120;
    }
    randomizerPage = open;
    menu_repaintAll();
}

static int menu_randomizer_action(unsigned target, LxrRandomDeviceAction action)
{
    if (lxr_random_device_action(target, randomAmount, randomType, randomLockMasks[randomLock], action)) {
        randomFlash = 1u << target;
        randomFlashAt = HAL_GetTick();
        return 1;
    }
    return 0;
}

void menu_randomizer_pad(unsigned target, int shift)
{
    if (target > LXR_RANDOM_KIT) return;
    randomizerSplash = 0;
    randomNoticeAt = HAL_GetTick();
    if (lxr_random_device_busy()) {
        randomNotice = "Busy, try again";
    } else if (!shift && !randomAmount) {
        randomNotice = "AMT is zero";
    } else if (!shift && !lxr_randomizer_categories(randomType, randomLockMasks[randomLock])) {
        randomNotice = "Blocked by LCK";
    } else if (target < LXR_RANDOM_VOICES && rack_engine(activeParameters, target) == ASP_ENGINE) {
        randomNotice = "ASP: no random";
    } else if (menu_randomizer_action(target, shift ? LXR_DEVICE_RANDOM_REVERT : LXR_DEVICE_RANDOM_ROLL)) {
        static const char *const rolled[] = {
            "V1 changed", "V2 changed", "V3 changed", "V4 changed",
            "V5 changed", "V6 changed", "KIT changed"
        };
        if (!shift) {
            randomUndo = target;
            if (randomDetail && randomCursor == 3) randomUndoChoice = target;
        }
        randomNotice = shift ? "Reverted" : rolled[target];
    } else {
        randomNotice = shift ? "No revert" : "No change";
    }
    menu_repaintAll();
}

uint8_t menu_randomizer_leds(int shift)
{
    const uint32_t now = HAL_GetTick();
    if (randomNotice && now - randomNoticeAt >= 900) {
        randomNotice = NULL;
        menu_repaintAll();
    }
    if (randomizerSplash && now - randomOpened >= 380) {
        randomizerSplash = 0;
        menu_repaintAll();
    }
    if (randomFlash && now - randomFlashAt >= 140 && !lxr_random_device_busy()) {
        randomRevertAt = now - 120;
        randomFlash = 0;
    }
    if (shift && !randomFlash && now - randomRevertAt >= 120 && !lxr_random_device_busy()) {
        randomRevertLeds = lxr_random_device_revert_mask();
        randomRevertAt = now;
    }
    return (randomFlash ? randomFlash : shift ? randomRevertLeds : 0) << 1;
}

static void menu_repaintRandomizer(void)
{
    char line[17];
    if (randomizerSplash) {
        menu_sceneLine(0, "   RANDOMIZER");
        menu_sceneLine(1, "1-6 VOICE  7 KIT");
        return;
    }
    const unsigned selected = randomDetail && randomCursor == 3 ? randomUndoChoice : randomUndo;
    const char voice[] = {'V', '1' + (char)selected, 0};
    const char *target = selected == LXR_RANDOM_KIT ? "KIT" : voice;
    if (randomDetail) {
        static const char *const types[] = {"Variation", "Full", "Rhythm", "Pitch", "Texture"};
        static const char *const locks[] = {"Off", "Pitch", "Timing", "Texture", "Pitch + Timing",
                                            "Pitch + Texture", "Timing + Texture", "All"};
        if (randomCursor == 0) {
            menu_sceneLine(0, "Random amount");
            snprintf(line, sizeof(line), "%u%%", (unsigned)randomAmount);
            menu_sceneLine(1, line);
        } else if (randomCursor == 1) {
            menu_sceneLine(0, "Random type");
            menu_sceneLine(1, types[randomType]);
        } else if (randomCursor == 2) {
            menu_sceneLine(0, "Random lock");
            menu_sceneLine(1, locks[randomLock]);
        } else if (selected > LXR_RANDOM_KIT) {
            menu_sceneLine(0, "Cancel undo");
            menu_sceneLine(1, "DATA: back");
        } else {
            snprintf(line, sizeof(line), "Undo %s?", target);
            menu_sceneLine(0, line);
            const unsigned voices = selected == LXR_RANDOM_KIT ? lxr_random_device_kit_voices() : 0;
            if (voices) {
                memcpy(line, "DATA ", 5);
                unsigned n = 5;
                for (unsigned v = 0; v < LXR_RANDOM_VOICES; ++v) {
                    if (!(voices & (1u << v))) continue;
                    if (n > 5) line[n++] = ',';
                    line[n++] = '1' + v;
                }
                line[n] = 0;
                menu_sceneLine(1, line);
            } else {
                menu_sceneLine(1, "DATA: undo");
            }
        }
        if (randomNotice) menu_sceneLine(0, randomNotice);
        return;
    }
    char labels[17] = "amt typ lck undo";
    for (unsigned i = randomCursor * 4; labels[i] && labels[i] != ' '; ++i)
        labels[i] -= 'a' - 'A';
    menu_sceneLine(0, randomNotice ? randomNotice : labels);
    snprintf(line, sizeof(line), "%3u%%%4.3s%4.3s%4.3s", (unsigned)randomAmount,
             randomTypes[randomType], randomLocks[randomLock], target);
    menu_sceneLine(1, line);
}

static uint8_t menu_adjustRandomizer(uint8_t pot, int diff, int reset)
{
    uint8_t *const controls[] = {&randomAmount, &randomType, &randomLock, &randomUndo};
    static const uint8_t maxima[] = {100, LXR_RANDOM_TYPE_COUNT - 1, 7, LXR_RANDOM_KIT};
    static const uint8_t defaults[] = {30, LXR_RANDOM_VARIATION, 0, LXR_RANDOM_KIT};
    // Only the visible field may receive pot events during a DATA edit.
    if (pot >= 4 || (randomDetail && randomCursor != pot)) return 0;
    const int choosingUndo = randomDetail && randomCursor == 3 && pot == 3;
    uint8_t *const control = choosingUndo ? &randomUndoChoice : controls[pot];
    const int maximum = choosingUndo ? LXR_RANDOM_KIT + 1 : maxima[pot];
    int value = reset ? defaults[pot] : *control + diff;
    if (value < 0) value = 0;
    if (value > maximum) value = maximum;
    if (*control == value) return 0;
    randomNotice = NULL;
    randomCursor = pot;
    *control = value;
    randomizerSplash = 0;
    menu_repaintAll();
    return 1;
}

static void menu_handleRandomEncoder(int increment, int clicked)
{
    randomizerSplash = 0;
    randomNotice = NULL;
    if (clicked) {
        if (randomCursor == 3 && randomDetail) {
            if (randomUndoChoice <= LXR_RANDOM_KIT) {
                randomUndo = randomUndoChoice;
                randomNotice = lxr_random_device_busy() ? "Busy, try again" :
                    menu_randomizer_action(randomUndo, LXR_DEVICE_RANDOM_UNDO) ? "Undone" : "Nothing to undo";
                randomNoticeAt = HAL_GetTick();
            }
            randomDetail = 0;
        } else {
            if (randomCursor == 3) randomUndoChoice = randomUndo;
            randomDetail = !randomDetail;
        }
    } else if (randomDetail) {
        if (randomCursor == 0) increment = menu_dataDelta(increment, DATA_AMOUNT);
        menu_adjustRandomizer(randomCursor, increment, 0);
    } else {
        const int next = (int)randomCursor + increment;
        randomCursor = next < 0 ? 0 : next > 3 ? 3 : next;
    }
    menu_repaint();
}

static unsigned menu_masterFxValueId(unsigned slot)
{
    return MasterFxKit_has(activeParameters) ? PAR_MASTER_FX_VALUE + slot : PAR_PERF_FX_DJF + slot;
}

static unsigned menu_masterFxEditValue(unsigned slot)
{
    const unsigned id = menu_masterFxValueId(slot);
    const int live = lxr_perf_edit_value(id);
    if (live < 0) return MasterFxKit_value(activeParameters, slot);
    return (unsigned)live * (id > PAR_PERF_FX_DJF && id <= PAR_PERF_FX_CRS ? 2 : 1);
}

static unsigned fixedMasterEditValue(unsigned slot)
{
    const unsigned id = MasterFxKit_fixed_id(slot);
    const int live = lxr_perf_edit_value(id);
    return live < 0 ? MasterFxKit_fixed_get(activeParameters, id) : (unsigned)live;
}

/* The encoder follows visible columns. Scene and kit values always use the
   original slot IDs, including kits with gaps or reversed effect order. */
#ifdef FREAKIT_EURO_STANDARD
enum { MASTER_COLUMNS = 4, MASTER_SELECTIONS = 2 };
#else
enum { MASTER_COLUMNS = LXR_MASTER_SLOTS, MASTER_SELECTIONS = LXR_MASTER_SLOTS + 1 };
#endif

static void menu_repaintMasterFx(void)
{
    char labels[17], amounts[17];
#ifndef FREAKIT_EURO_STANDARD
    if (master_fx_slot == LXR_MASTER_SLOTS) {
#if defined(FREAKIT_SAFE) && FREAKIT_SAFE < 3
        menu_sceneLine(0, " DRV         FIX");
        snprintf(amounts, sizeof amounts, "%4u", fixedMasterEditValue(2));
#else
        menu_sceneLine(0, " DRV DCK     FIX");
        snprintf(amounts, sizeof(amounts), "%4u%3u%%", fixedMasterEditValue(2), fixedMasterEditValue(1));
#endif
        menu_sceneLine(1, amounts);
        return;
    }
#endif
    for (unsigned column = 0; column < MASTER_COLUMNS; ++column) {
#ifdef FREAKIT_EURO_STANDARD
        if (column == 1 || column == 3) {
            const int drive = column == 1;
            memcpy(labels + 4 * column, drive ? " DRV" : " DCK", 5);
            snprintf(amounts + 4 * column, 5, drive ? "%4u" : "%3u%%", fixedMasterEditValue(drive ? 2 : 1));
            continue;
        }
#endif
        const unsigned slot = MasterFxKit_panel_slot(activeParameters, column);
        const unsigned savedType = MasterFxKit_type(activeParameters, slot);
        const int editing = column == master_fx_slot && master_fx_editing_type;
        const unsigned type = editing ? master_fx_preview_type : savedType;
        const LxrMasterFxDefinition *effect = lxr_master_fx_definition(type);
        const char marker = editing ? '*' : column == master_fx_slot ? '>' : ' ';
        char *label = &labels[column * 4], *amount = &amounts[column * 4];
        if (!editing && MasterFxKit_duplicate(activeParameters, slot)) {
            snprintf(label, 5, "%cDUP", marker);
            memcpy(amount, "   -", 5);
            continue;
        }
        snprintf(label, 5, "%c%3.3s", marker, effect ? effect->shortName : "N/A");
        if (!effect || type == LXR_MASTER_OFF) {
            memcpy(amount, "   -", 5);
            continue;
        }
        const unsigned raw = type == savedType ? menu_masterFxEditValue(slot) : effect->neutral;
        const unsigned value = raw <= 200 ? raw : 200;
        if (lxr_master_fx_bipolar(type))
            snprintf(amount, 5, "%+4d", (int)value - 100);
        else if (value % 2)
            snprintf(amount, 5, "%2u.5", value / 2);
        else
            snprintf(amount, 5, "%4u", value / 2);
    }
    menu_sceneLine(0, labels);
    menu_sceneLine(1, amounts);
}

static uint8_t menu_adjustMasterFx(uint8_t column, int16_t increment, int reset)
{
    if (column >= 4) return 0;
#ifdef FREAKIT_EURO_STANDARD
    if (column == 1 || column == 3) {
        const unsigned fixed = column == 1 ? 2 : 1;
#else
    if (master_fx_slot == LXR_MASTER_SLOTS) {
        if (column > 1) return 0;
#if defined(FREAKIT_SAFE) && FREAKIT_SAFE < 3
        if (column) return 0;
#endif
        const unsigned fixed = column ? 1 : 2;
#endif
        const unsigned id = MasterFxKit_fixed_id(fixed);
        const int previous = fixedMasterEditValue(fixed);
        int value = reset ? 0 : previous + increment;
        if (value < 0) value = 0;
        if (value > 100) value = 100;
        if (value == previous) return 0;
        const int changed = lxr_perf_override_parameter(id, (uint8_t)value);
        if (changed >= 0) return (uint8_t)changed;
        MasterFxKit_fixed_set(activeParameters, id, value);
        return 1;
    }
    const unsigned slot = MasterFxKit_panel_slot(activeParameters, column);
    if (slot >= LXR_MASTER_SLOTS) return 0;
    const unsigned type = MasterFxKit_type(activeParameters, slot);
    const LxrMasterFxDefinition *effect = lxr_master_fx_definition(type);
    if (!effect || type == LXR_MASTER_OFF || MasterFxKit_duplicate(activeParameters, slot)) return 0;
    if (column == master_fx_slot && master_fx_editing_type && master_fx_preview_type != type) return 0;

    const int previous = (int)menu_masterFxEditValue(slot);
    int value = reset ? effect->neutral : previous + increment * (lxr_master_fx_bipolar(type) ? 1 : 2);
    if (value < 0) value = 0;
    if (value > 200) value = 200;
    if (value == previous) return 0;
    const unsigned id = menu_masterFxValueId(slot);
    const unsigned scale = id > PAR_PERF_FX_DJF && id <= PAR_PERF_FX_CRS ? 2 : 1;
    const int changed = lxr_perf_override_parameter(id, (uint8_t)(value / (int)scale));
    if (changed >= 0) return (uint8_t)changed;
    MasterFxKit_set_value(activeParameters, slot, (unsigned)value);
    return 1;
}

static unsigned menu_wrapMasterFx(int value, int count)
{
    const int wrapped = value % count;
    return (unsigned)(wrapped < 0 ? wrapped + count : wrapped);
}

static void menu_handleMasterFxEncoder(int8_t increment, uint8_t clicked)
{
    const unsigned slot = MasterFxKit_panel_slot(activeParameters, master_fx_slot);
    if (clicked) {
        if (lxr_perf_editing() || slot >= LXR_MASTER_SLOTS) return;
        const unsigned type = MasterFxKit_type(activeParameters, slot);
        if (!master_fx_editing_type) {
            master_fx_preview_type = type;
        } else if (master_fx_preview_type != type && lxr_master_fx_definition(master_fx_preview_type)) {
            MasterFxKit_set_type(activeParameters, slot, master_fx_preview_type);
        }
        master_fx_editing_type = !master_fx_editing_type;
    } else if (increment && master_fx_editing_type) {
        int type = master_fx_preview_type < LXR_MASTER_TYPE_COUNT ? (int)master_fx_preview_type :
                   increment > 0 ? -1 : LXR_MASTER_TYPE_COUNT;
        const int direction = increment > 0 ? 1 : -1;
        for (int remaining = increment; remaining; remaining -= direction) {
            do {
                type = menu_wrapMasterFx(type + direction, LXR_MASTER_TYPE_COUNT);
            } while (type == LXR_MASTER_DRIVE || !MasterFxKit_panel_can_assign(activeParameters, slot, type));
        }
        master_fx_preview_type = (uint8_t)type;
    } else if (increment) {
#ifdef FREAKIT_EURO_STANDARD
        master_fx_slot = 2 * menu_wrapMasterFx(master_fx_slot / 2 + increment, MASTER_SELECTIONS);
#else
        master_fx_slot = menu_wrapMasterFx((int)master_fx_slot + increment, MASTER_SELECTIONS);
#endif
    } else {
        return;
    }
    menu_repaintAll();
}

void menu_toggleMasterFx(void)
{
    master_fx_editing_type = 0;
    if (master_fx_slot == LXR_MASTER_SLOTS) master_fx_slot = 0;
    if (menu_activePage != PERF_PAGE) {
        menu_activePage = PERF_PAGE;
        perf_scene_view = 1;
        perf_fx_view = 1;
        menuIndex = 0;
        editModeActive = 0;
    } else {
        perf_fx_view = !perf_fx_view;
    }
    menu_repaintAll();
}

static void menu_repaintKitSceneIndicator(void)
{
    char *indicator = editModeActive ? &editDisplayBuffer[1][8] : &editDisplayBuffer[0][12];
    const unsigned pending = lxr_perf_pending();
    indicator[0] = lxr_perf_editing() ? 'E' : 'S';
    indicator[1] = '1' + (char)lxr_perf_active();
    indicator[2] = pending < LXR_SCENE_COUNT ? '>' : lxr_kit_dirty() ? '*' : ' ';
    indicator[3] = pending < LXR_SCENE_COUNT ? '1' + (char)pending : ' ';
}

static void menu_refreshScenePerformance(void)
{
    static uint32_t last_update;
    static unsigned shown_active = LXR_SCENE_COUNT;
    static unsigned shown_pending = LXR_SCENE_COUNT;
    static unsigned shown_amount = LXR_SCENE_FULL + 1;
    static uint8_t shown_kit_morph;
    const uint32_t now = systick_ticks;
    if (now - last_update < 100) return; // TIM14 ticks every 0.25 ms.
    last_update = now;
    if (menu_activePage == PERF_PAGE) buttonHandler_updatePerformanceLeds();
    if (screensaver_Active || randomizerPage || av_sample_browser_active() ||
        lxr_component_browser_active() || menu_duckPage() || menu_sendsPage()) return;
    if (!(menu_activePage == PERF_PAGE || menu_activePage <= VOICE7_PAGE ||
          menu_activePage == FX_MODE_PAGE)) return;

    const unsigned active = lxr_perf_active();
    const unsigned pending = lxr_perf_pending();
    const unsigned amount = lxr_perf_amount();
    const uint8_t kit_morph = lxr_perf_legacy_active();
    if (shown_active != active || shown_pending != pending ||
        shown_amount != amount || shown_kit_morph != kit_morph)
        perf_display_dirty = 1;
    /* Coalesce changes while the LCD is busy. Keep the final update even
       when the CV has stopped moving or returned to zero. */
    if (!perf_display_dirty || display_refresh_state || display_needs_refresh || display_needs_clear_all) return;
    menu_repaint();
    perf_display_dirty = 0;
    shown_active = active;
    shown_pending = pending;
    shown_amount = amount;
    shown_kit_morph = kit_morph;
}

#if LXR_CPU_PROFILE
#include "Soundengine/DiagnosticLog.h"
static DiagWarning cpuWarning;
void diag_menu(DiagEvent *e)
{
    e->page = menu_activePage;
    e->index = menuIndex;
    if (menu_activePage == MENU_MIDI_PAGE && perf_config_view && perf_config_item == CONFIG_INFO && editModeActive)
        e->info = infoPage + 1;
    e->lcd = display_refresh_state || display_needs_refresh || display_needs_clear_all;
}
#endif

static void menu_repaintSceneConfig(void)
{
#if LXR_CPU_PROFILE
    if (perf_config_item == CONFIG_INFO) {
        char first[17] = "CPU / RAM Info", second[17] = ">DATA to open";
        if (editModeActive) {
            const AvStreamStats stats = av_stream_stats();
            switch (infoPage) {
            case 5:
                snprintf(first, sizeof first, "ASP streams %u/%u", stats.active, ASP_STREAM_LIMIT);
                snprintf(second, sizeof second, "Cache %u/%u KiB", stats.usedBytes / 1024, ASP_PCM_BYTES / 1024);
                break;
            case 6:
                snprintf(first, sizeof first, "ASP SD read max");
                snprintf(second, sizeof second, "%u us", av_sample_sd_max_us());
                break;
            case 7:
                snprintf(first, sizeof first, "ASP buffer min");
                snprintf(second, sizeof second, "%u frames", stats.minimumFrames);
                break;
            case 8:
                snprintf(first, sizeof first, "ASP underruns");
                snprintf(second, sizeof second, "%lu cap %lu", (unsigned long)stats.underruns,
                         (unsigned long)stats.rejected);
                break;
            case 9:
                snprintf(first, sizeof first, "SD errors");
                snprintf(second, sizeof second, "WAV%u FS%u", av_sample_sd_errors(), av_disk_errors());
                break;
            default:
                soundengine_cpuInfo(infoPage, first, second);
                break;
            }
        }
        menu_sceneLine(0, first);
        menu_sceneLine(1, second);
        return;
    }
#endif
    static const char *const labels[] = { "Morph Source", "CV Range", "CV Invert", "PERF Button Mode" };
    const char *const values[] = {
        perf_sources[lxr_perf_source()], lxr_perf_range() ? "-5 to +5 V" : "0 to +5 V",
        lxr_perf_invert() ? "On" : "Off", lxr_perf_button_mode() ? "Mute Priority" : "Scene Priority"
    };
    char line[17];
    snprintf(line, sizeof(line), editModeActive ? "[%s]" : ">%s", values[perf_config_item]);
    menu_sceneLine(0, labels[perf_config_item]);
    menu_sceneLine(1, line);
}

static void menu_changeSceneConfig(int increment)
{
    if (lxr_perf_editing()) return;
    if (!increment) return;
#if LXR_CPU_PROFILE
    if (editModeActive && perf_config_item == CONFIG_INFO) {
        infoPage = (infoPage + (increment > 0 ? 1 : INFO_PAGES - 1)) % INFO_PAGES;
        menu_repaintAll();
        return;
    }
#endif
    const unsigned limits[] = { 5, 1, 1, 1 };
    unsigned values[] = {
        lxr_perf_source(), lxr_perf_range(), lxr_perf_invert(), lxr_perf_button_mode()
    };
    if (editModeActive) {
        const unsigned item = perf_config_item;
        int value = (int)values[item] + (increment > 0 ? 1 : -1);
        if (value < 0 || (unsigned)value > limits[item]) return;
        values[item] = (unsigned)value;
        lxr_perf_configure(values[0], values[1], values[2], values[3]);
    } else {
        int item = (int)perf_config_item + (increment > 0 ? 1 : -1);
        if (item < 0 || item > CONFIG_LAST) return;
        perf_config_item = (uint8_t)item;
    }
    menu_repaintAll();
}

static void menu_returnFromComponentPreset(void);
static unsigned editChoice;
static void menu_repaintSceneFiles(void)
{
    char line[17];
    if (lxr_perf_editing()) {
        const LxrScene *draft = lxr_perf_draft();
        snprintf(line, sizeof line, "Edit Scene %u", lxr_perf_active()+1);
        menu_sceneLine(0, line);
        if (editChoice < 3) menu_sceneLine(1, editChoice == 0 ? "DONE" :
                                                editChoice == 1 ? "CANCEL" : "Clear Scene");
        else {
            const LxrSceneEntry *item = &draft->entries[editChoice-3];
            snprintf(line, sizeof line, "Del P%03u = %u", item->parameter, item->target);
            menu_sceneLine(1, line);
        }
        return;
    }
    switch (scene_file_state) {
    case SCENE_FILE_CHOOSE:
        menu_sceneLine(0, lxr_kit_dirty() ? "Save / Load  *" : "Save / Load");
        menu_sceneLine(1, menu_sceneFileLabel());
        break;
    case SCENE_FILE_SLOT:
        menu_sceneLine(0, scene_file_labels[scene_file_action]);
        menu_sceneLine(1, "SELECT 1-7");
        break;
    case SCENE_FILE_CONFIRM:
        if (scene_file_action == SCENE_FILE_CLEAR_ALL)
            menu_sceneLine(0, "Clear 7 scenes?");
        else if (scene_file_action == SCENE_FILE_PASTE_ALL)
            menu_sceneLine(0, "Overwrite bank?");
        else {
            snprintf(line, sizeof(line), "%s Scene %c?",
                     scene_file_action == SCENE_FILE_CLEAR ? "Clear" : "Replace",
                     '1' + (char)scene_file_slot);
            menu_sceneLine(0, line);
        }
        menu_sceneLine(1, "Push=Yes Turn=No");
        break;
    case SCENE_FILE_RESULT:
        menu_sceneLine(0, menu_sceneFileLabel());
        menu_sceneLine(1, scene_file_result);
        break;
    }
}

static void menu_executeSceneFile(void)
{
    FRESULT result = FR_INVALID_PARAMETER;
    switch (scene_file_action) {
    case SCENE_FILE_COPY: result = lxr_scene_copy(scene_file_slot); break;
    case SCENE_FILE_PASTE: result = lxr_scene_paste(scene_file_slot); break;
    case SCENE_FILE_COPY_ALL: result = lxr_scene_copy_all(); break;
    case SCENE_FILE_PASTE_ALL: result = lxr_scene_paste_all(); break;
    case SCENE_FILE_CLEAR_ALL: result = lxr_scene_clear_all(); break;
    case SCENE_FILE_CLEAR: result = lxr_scene_clear(scene_file_slot); break;
    default: break;
    }
    scene_file_result = result == FR_OK ? "Done" : result == FR_NO_FILE ? "Clipboard empty" : "Empty scene";
    scene_file_state = SCENE_FILE_RESULT;
    menu_repaintAll();
}

uint8_t menu_sceneSelect(uint8_t index)
{
    if (menu_activePage != SCENE_FILE_PAGE) return 0;
    if (scene_file_state == SCENE_FILE_CONFIRM) return 1;
    if (scene_file_state != SCENE_FILE_SLOT || index >= LXR_SCENE_COUNT) return 0;
    scene_file_slot = index;
    if (scene_file_action == SCENE_FILE_EDIT) {
        if (lxr_random_device_busy() || !lxr_perf_begin_edit(index)) {
            scene_file_result = lxr_perf_legacy_active() ? "Kit Morph active" : "Busy";
            scene_file_state = SCENE_FILE_RESULT;
            menu_repaintAll();
        } else {
            master_fx_editing_type = 0;
            menu_returnFromComponentPreset();
        }
        return 1;
    }
    if (scene_file_action == SCENE_FILE_CLEAR ||
        ((scene_file_action == SCENE_FILE_PASTE) &&
         menu_sceneOccupied(index))) {
        scene_file_state = SCENE_FILE_CONFIRM;
        menu_repaintAll();
    } else {
        menu_executeSceneFile();
    }
    return 1;
}

void menu_preset_remember_origin(void)
{
    if (menu_activePage == SCENE_FILE_PAGE) return;
    preset_origin.page = menu_activePage;
    preset_origin.index = menuIndex;
    preset_origin.mode = buttonHandler_getMode();
    preset_origin.duck = menu_duckPage();
    preset_origin.fx = menu_activePage == FX_MODE_PAGE && !preset_origin.duck;
}

static int menu_beginComponentPreset(int saving, int quick)
{
    if (lxr_perf_editing() || preset_origin.duck) return 0;
    const LxrComponentKind kind = preset_origin.fx ? LXR_COMPONENT_FX : LXR_COMPONENT_SOUND;
    const unsigned slot = preset_origin.fx ? menu_activeSend() : menu_getActiveVoice();
    if (!lxr_component_browser_begin(kind, slot, saving, quick)) return 0;
    menu_repaintAll();
    return 1;
}

int menu_preset_quick(void)
{
    menu_preset_remember_origin();
    return menu_beginComponentPreset(0, 1);
}

static void menu_returnFromComponentPreset(void)
{
    menu_activePage = preset_origin.page;
    menuIndex = preset_origin.index;
    editModeActive = 0;
    buttonHandler_setMode(preset_origin.mode);
    led_clearLeds_1To8();
    led_setMode2(preset_origin.mode);
    if (preset_origin.fx || preset_origin.duck) led_setActiveSelectButton(menu_fxSelectButton());
    else if (preset_origin.mode == SELECT_MODE_PERF) buttonHandler_updatePerformanceLeds();
    else if (preset_origin.mode == SELECT_MODE_VOICE)
        led_setActiveSelectButton(menu_getSubPage() + 1);
    else if (preset_origin.mode == SELECT_MODE_MOD)
        led_setActiveSelectButton(menu_getActiveVoice() + 1);
    menu_repaintAll();
}

void menu_preset_cancel(void)
{
    lxr_component_browser_cancel();
    av_sample_browser_cancel();
    menu_returnFromComponentPreset();
}

void menu_preset_tick(void)
{
    menu_refreshScenePerformance();
#if LXR_CPU_PROFILE
    static uint32_t refreshed;
    if (menu_activePage == MENU_MIDI_PAGE && perf_config_view && perf_config_item == CONFIG_INFO &&
        editModeActive && !screensaver_Active && !lxr_component_browser_active() &&
        HAL_GetTick() - refreshed >= 500u && !display_refresh_state &&
        !display_needs_refresh && !display_needs_clear_all) {
        refreshed = HAL_GetTick();
        if (av_stream_can_browse()) {
            char previous[2][17];
            memcpy(previous, editDisplayBuffer, sizeof previous);
            menu_repaintSceneConfig();
            if (memcmp(previous, editDisplayBuffer, sizeof previous)) display_needs_refresh = 1;
        }
    }
#endif
    if (lxr_component_browser_tick(HAL_GetTick()) || av_sample_browser_tick(activeParameters, HAL_GetTick())) menu_repaintAll();
    static uint32_t duck_refreshed;
    const uint32_t now = HAL_GetTick();
    if (menu_duckPage() && menu_duckBpmPage() && (!editModeActive || (menuIndex & MASK_PARAMETER) == 6) &&
        !screensaver_Active && !display_needs_refresh &&
        !lxr_component_browser_active() && now - duck_refreshed >= 125u) {
        duck_refreshed = now;
        if (duck_displayed_bpm != menu_duckDisplayedBpm()) menu_repaint();
    }
}

static int menu_stepSceneFileAction(int direction)
{
    int action = (int)scene_file_action + direction;
    if (preset_origin.duck && (action == SCENE_FILE_COMPONENT_LOAD || action == SCENE_FILE_COMPONENT_SAVE))
        action = direction > 0 ? SCENE_FILE_COMPONENT_SAVE + 1 : SCENE_FILE_COMPONENT_LOAD - 1;
    return action;
}

void menu_openSceneFiles(void)
{
    editChoice = 0;
    if (menu_activePage == SCENE_FILE_PAGE && scene_file_state == SCENE_FILE_CHOOSE)
        scene_file_action = menu_stepSceneFileAction(1) % SCENE_FILE_ACTIONS;
    else if (menu_activePage != SCENE_FILE_PAGE)
        scene_file_action = SCENE_FILE_LOAD_KIT;
    scene_file_state = SCENE_FILE_CHOOSE;
    menu_switchPage(SCENE_FILE_PAGE);
}

static void menu_handleSceneFiles(int increment, uint8_t clicked)
{
    if (lxr_perf_editing()) {
        if (increment) editChoice = menu_wrapMasterFx((int)editChoice + increment, 3 + lxr_perf_draft()->count);
        if (clicked) {
            if (editChoice < 2) {
                lxr_perf_end_edit(!editChoice);
                menu_returnFromComponentPreset();
                return;
            }
            lxr_perf_remove(editChoice == 2 ? LXR_SCENE_MAX_ENTRIES : editChoice-3);
            editChoice = 0;
        }
        menu_repaintAll();
        return;
    }
    switch (scene_file_state) {
    case SCENE_FILE_CHOOSE:
        if (increment) {
            const int action = menu_stepSceneFileAction(increment > 0 ? 1 : -1);
            if (action >= 0 && action < SCENE_FILE_ACTIONS) scene_file_action = (enum SceneFileAction)action;
        }
        if (clicked) {
            switch (scene_file_action) {
#ifdef LXR_EMBEDDED_DEMO
            case SCENE_FILE_LOAD_DEMO:
                preset_loadEmbeddedDemoKit();
                buttonHandler_setMode(SELECT_MODE_PERF);
                led_setMode2(SELECT_MODE_PERF);
                led_clearLeds_1To8();
                menu_switchPage(PERF_PAGE);
                buttonHandler_updatePerformanceLeds();
                return;
            case SCENE_FILE_LOAD_START:
                preset_loadStartupKit();
                menu_selectedPresetNr[SAVE_TYPE_KIT] = LXR_STARTUP_KIT_SLOT;
                buttonHandler_setMode(SELECT_MODE_VOICE);
                led_setMode2(SELECT_MODE_VOICE);
                menu_switchPage(menu_getActiveVoice());
                return;
#endif
            case SCENE_FILE_LOAD_KIT:
            case SCENE_FILE_SAVE_KIT: {
                const uint8_t loading = scene_file_action == SCENE_FILE_LOAD_KIT;
                const uint8_t mode = loading ? SELECT_MODE_LOAD : SELECT_MODE_SAVE;
                buttonHandler_setMode(mode);
                led_setMode2(mode);
                menu_setLoadSaveCategory(SAVE_TYPE_KIT);
                menu_switchPage(loading ? LOAD_PAGE : SAVE_PAGE);
                return;
            }
            case SCENE_FILE_COMPONENT_LOAD:
            case SCENE_FILE_COMPONENT_SAVE:
                if (!menu_beginComponentPreset(scene_file_action == SCENE_FILE_COMPONENT_SAVE, 0)) {
                    scene_file_result = preset_origin.fx ? "Select an FX" : "Sound unavailable";
                    scene_file_state = SCENE_FILE_RESULT;
                    menu_repaintAll();
                }
                return;
#if LXR_CPU_PROFILE
            case SCENE_FILE_MARK:
            case SCENE_FILE_EXPORT:
                if (scene_file_action == SCENE_FILE_MARK) {
                    diag_mark();
                    scene_file_result = "Event marked";
                } else scene_file_result = diag_export();
                scene_file_state = SCENE_FILE_RESULT;
                break;
#endif
            case SCENE_FILE_COPY_ALL:
                menu_executeSceneFile();
                return;
            case SCENE_FILE_CLEAR_ALL:
                scene_file_state = SCENE_FILE_CONFIRM;
                break;
            case SCENE_FILE_PASTE_ALL:
                for (unsigned i = 0; i < LXR_SCENE_COUNT; ++i) {
                    if (menu_sceneOccupied(i)) {
                        scene_file_state = SCENE_FILE_CONFIRM;
                        menu_repaintAll();
                        return;
                    }
                }
                menu_executeSceneFile();
                return;
            default:
                scene_file_state = SCENE_FILE_SLOT;
                break;
            }
        }
        break;
    case SCENE_FILE_SLOT:
        if (clicked) scene_file_state = SCENE_FILE_CHOOSE;
        break;
    case SCENE_FILE_CONFIRM:
        if (increment) scene_file_state = SCENE_FILE_CHOOSE;
        else if (clicked) {
            menu_executeSceneFile();
            return;
        }
        break;
    case SCENE_FILE_RESULT:
        if (increment || clicked) scene_file_state = SCENE_FILE_CHOOSE;
        break;
    }
    if (increment || clicked) menu_repaintAll();
}
#endif

/** array holding all the available parameter values*/
uint8_t mainParameters[NUM_KIT_SLOTS][END_OF_SOUND_PARAMETERS];
//uint8_t abs_pot_Parameter_position[NUM_PARAMS];
uint8_t activeParameters[NUM_PARAMS];
//uint8_t morphParameters[END_OF_SOUND_PARAMETERS];/**< a second array for sound x-fade to another preset*/
//uint8_t *morphParameters;
//-----------------------------------------------------------------
void copyNameToEditBuffer(uint8_t presetNr, uint8_t nameType)
{
	for(int i=0;i<8;i++)
	{
		nameEditBuffer[i] = 0; //Make sure to use blank space if character is not found
		for(int j=0;j<NUM_CHARS;j++)
		{
			if(characterOrder[j] == savefileNames[presetNr][nameType][i])
			{
				nameEditBuffer[i] = j;
				break;
			}
		}
	}

}
//-----------------------------------------------------------------
void copyEditBufferToName(uint8_t presetNr, uint8_t nameType)
{
	for(int i=0;i<8;i++)
	{
		savefileNames[presetNr][nameType][i] = characterOrder[(uint8_t)nameEditBuffer[i]];
	}
}
//-----------------------------------------------------------------
void menu_setShownPattern(uint8_t patternNr)
{
	menu_shownPattern = patternNr;
	frontPanel_sendData(SEQ_CC,SEQ_SET_SHOWN_PATTERN,menu_shownPattern);
}

uint8_t menu_getViewedPattern()
{
	return menu_shownPattern;
}

//-----------------------------------------------------------------
void menu_init()
{
	lcd_clear();


	memset(menu_selectedPresetNr,0,sizeof(uint8_t) *NUM_PRESET_LOCATIONS );
	memset(menu_loadedPresetNr,0,sizeof(uint8_t) *NUM_CURRENT );

	memset(saveScreenPots,0,4*sizeof(uint8_t));

	memset(mainParameters, 0, sizeof(uint8_t) * END_OF_SOUND_PARAMETERS * NUM_KIT_SLOTS);


	activeParameters[PAR_EUKLID_LENGTH] = 16;
	activeParameters[PAR_EUKLID_STEPS] = 16;
	activeParameters[PAR_EUKLID_ROTATION] = 0;


	//initialize the roll value
	activeParameters[PAR_ROLL] = 5;
	//frontPanel_sendData(SEQ_CC,SEQ_ROLL_RATE,8); //value is initialized in cortex firmware

	activeParameters[PAR_BPM] = 120;


	// todo I tried to move everything below here to main.c before the call
	// to copyClear_clearCurrentPattern (see 7b0932f20b948ff29037bf6c2b1ecb7eba8bb89e)
	// but then the global data loaded from glo.cfg seemed like it was not being sent to the back.
	// need to figure out why as it's likely to crop up again at some point.

	//set voice 1 active
	menu_switchPage(0);
	frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,0);
	//the currently active button is lit
	led_setActiveVoice(0);

	//light up voice mode LED

	led_setMode2(0);


	//display start menu page
	menu_repaintAll();
}

//-----------------------------------------------------------------
/*
void menu_fastRefreshDisplay()
{
	// turn off the cursor
	lcd_turnOn(1,0);
	for(uint8_t i=0;i<2;i++)
	{
		for(uint8_t j=0;j<16;j++)
		{
			if(currentDisplayBuffer[i][j] != editDisplayBuffer[i][j])
			{
				//something has changed

				//we have to omit the zero termination sign
				if(editDisplayBuffer[i][j] == '\0')
				{
					//make a clear space out of zero termination
					editDisplayBuffer[i][j] = ' ';
				}

				//set cursor to current position
				lcd_setcursor(j,(uint8_t)(i+1));
				//send the new character
				lcd_data(editDisplayBuffer[i][j]);
				//update currentDisplayBuffer
				currentDisplayBuffer[i][j] = editDisplayBuffer[i][j];
			}
		}

	}

	// set cursor position and make visible or not
	lcd_setcursor((uint8_t)(visibleCursor >> 2), (uint8_t)(((visibleCursor & 2) >> 1)+1));
	lcd_turnOn(1,(visibleCursor & 1));
}
*/
//-----------------------------------------------------------------
/** compare the currentDisplayBuffer with the editDisplayBuffer and send all differences to the display*/

static volatile uint8_t refresh_i, refresh_j;
static char refresh_character;

uint8_t sendDisplayBuffer()
{
#if 0
	// turn off the cursor
	lcd_turnOn(1,0);
	for(uint8_t i=0;i<2;i++)
	{
		for(uint8_t j=0;j<16;j++)
		{
			if(currentDisplayBuffer[i][j] != editDisplayBuffer[i][j])
			{
				//something has changed

				//we have to omit the zero termination sign
				if(editDisplayBuffer[i][j] == '\0')
				{
					//make a clear space out of zero termination
					editDisplayBuffer[i][j] = ' ';
				}

				//set cursor to current position
				lcd_setcursor(j,(uint8_t)(i+1));
				//send the new character
				lcd_data(editDisplayBuffer[i][j]);
				//update currentDisplayBuffer
				currentDisplayBuffer[i][j] = editDisplayBuffer[i][j];
			}	
		}

	}

	// set cursor position and make visible or not
	lcd_setcursor((uint8_t)(visibleCursor >> 2), (uint8_t)(((visibleCursor & 2) >> 1)+1));
	lcd_turnOn(1,(visibleCursor & 1));
#else
	switch(display_refresh_state)
	{
	case 0:
		if(display_needs_refresh)
		{
			display_refresh_state++;
			display_needs_refresh = 0;


		}
		//do nothing
		break;

	case 1:
		// turn off the cursor
		if(lcd_turnOn_nonblock(1,0))
		{
			display_refresh_state++;
			refresh_i = refresh_j = 0;
		}
		break;

	case 2:
		/* The LCD takes two nibbles over several ticks. Latch one byte for
		   both transfers and the shadow buffer, even if a knob repaints. */
		refresh_character = editDisplayBuffer[refresh_i][refresh_j];
#if EURORACK_MODULE && LXR_CPU_PROFILE
        if (cpuWarning.visible) {
            static const char warning[2][17] = {"  CPU OVERLOAD  ", " Reduce FX load "};
            refresh_character = warning[refresh_i][refresh_j];
        }
#endif
		if (!refresh_character) refresh_character = ' ';
		if (currentDisplayBuffer[refresh_i][refresh_j] != refresh_character)
		{
			display_refresh_state++;
		}
		else
		{
			refresh_j++;
			if(refresh_j>=16)
			{
				refresh_j=0;

				refresh_i++;
				if(refresh_i>=2)
				{
					display_refresh_state = 5;
					break;
				}
			}
		}

/*
		//set cursor to current position
		if(lcd_setcursor_nonBlock(refresh_j,(uint8_t)(refresh_i+1)))
		{
			//IS PROBABLY NEVER REACHED HERE
			//set cursor block only called to speed up state machine
			display_refresh_state++;
		}
*/
		break;


	case 3:
		//set cursor to current position
		if(lcd_setcursor_nonBlock(refresh_j,(uint8_t)(refresh_i+1)))
		{
			display_refresh_state++;
		}
		break;

	case 4:
		//send the new character
		if (lcd_data_nonBlock(refresh_character))
		{
			currentDisplayBuffer[refresh_i][refresh_j] = refresh_character;

			refresh_j++;
			if(refresh_j>=16)
			{
				refresh_j=0;

				refresh_i++;
				if(refresh_i>=2)
				{
					display_refresh_state = 5;
					break;
				}
			}


			display_refresh_state = 2;


		}

		break;

	case 5:
		if(lcd_setcursor_nonBlock((uint8_t)(visibleCursor >> 2), (uint8_t)(((visibleCursor & 2) >> 1)+1)))
		{
			display_refresh_state++;
		}
		break;

	case 6:
		if(	lcd_turnOn_nonblock(1,(visibleCursor & 1)) )
		{
			display_refresh_state = 0;
		}
		break;
	}
#endif

	return display_refresh_state;
}
//-----------------------------------------------------------------
void menu_tick()
{
#if EURORACK_MODULE
    const int normalPage = !randomizerPage;
#if LXR_CPU_PROFILE
    static uint8_t divider;
    if (!(++divider & 63u)) {
        const int show = normalPage && !screensaver_Active && !av_sample_browser_active() &&
            !lxr_component_browser_active() && menu_activePage != SCENE_FILE_PAGE &&
            menu_activePage != SAVE_PAGE && menu_activePage != LOAD_PAGE &&
            menu_activePage != KIT_SAVE_PAGE_OK && menu_activePage != PATTERN_SAVE_PAGE_OK;
        if (diag_warning_tick(&cpuWarning, HAL_GetTick(), audioCpuProfile.overBudget, show))
            display_needs_refresh = 1;
    }
#endif
#else
    const int normalPage = 1;
#endif

	if(normalPage && ((menu_activePage == PATTERN_SAVE_PAGE_OK) || (menu_activePage == KIT_SAVE_PAGE_OK)))
	{
		if(systick_ticks - sucessTimer > 4000)
		{

			buttonHandler_setMode(SELECT_MODE_VOICE);
			led_clearAllBlinkLeds();


			//update the status LED
			led_setMode2(SELECT_MODE_VOICE);
			//set menu to voice page mode
			menu_switchPage(menu_getActiveVoice());
			led_setActiveSelectButton(menu_getSubPage()+1);
			menu_resetActiveParameter();
		}
	}


	if(display_needs_clear_all && (display_refresh_state == 0))
	{
		//handled here, since a direct all clear could overwrite the display buffers while another repaint is in progress

		display_needs_clear_all = 0;
		memset(editDisplayBuffer,' ',2*17);
		memset(currentDisplayBuffer,127,2*16);
		menu_repaint();

		display_needs_refresh = 1;

		//TODO could possibly be sped up by aborting and restarting running transfer instead of queing a new one
	}


	sendDisplayBuffer();
}
//-----------------------------------------------------------------
void menu_repaintAll()
{

	//if(copyClear_Mode == MODE_NONE)
	{
		display_needs_clear_all = 1;


		//move memset to nonblocking routine to not overwrite while in progress
		//memset(editDisplayBuffer,' ',2*17);
		//memset(currentDisplayBuffer,127,2*16);

		//menu_repaint();
	}		
}
//-----------------------------------------------------------------
static void menu_repaintSimplePage()
{
#if !EURORACK_MODULE
	if(copyClear_showClearMenu == 1)
	{
		strcpy(&editDisplayBuffer[0][0], "clear [");
		switch(copyClear_clearTarget)
		{
			default:

			case CLEAR_KIT:
				strcpy(&editDisplayBuffer[0][7], "kit]?");
				break;

			case CLEAR_TRACK:
				strcpy(&editDisplayBuffer[0][7], "track]?");
			break;

			case CLEAR_PATTERN:
				strcpy(&editDisplayBuffer[0][7], "pattern]?");
			break;

			case CLEAR_AUTOMATION1:
				strcpy(&editDisplayBuffer[0][7], "autom. 1]?");
			break;

			case CLEAR_AUTOMATION2:
				strcpy(&editDisplayBuffer[0][7], "autom. 2]?");
			break;
		}


	}
	else
#endif
		if(menu_activePage == PATTERN_LOAD_PAGE)
	{
		strcpy(&editDisplayBuffer[0][0], "Select Pattern");
		strcpy(&editDisplayBuffer[1][0], "Current: ");
		numtostrps(&editDisplayBuffer[1][9],menu_playedPattern+1);
	}
	else if(menu_activePage == PATTERN_SAVE_PAGE)
	{
		strcpy(&editDisplayBuffer[0][0], "Save Pattern");
		strcpy(&editDisplayBuffer[1][0], "Current: ");
		numtostrps(&editDisplayBuffer[1][9],menu_playedPattern+1);
	}
	else if(menu_activePage == PATTERN_SAVE_PAGE_OK)
	{
		memset(&editDisplayBuffer[1][0], ' ', 16);
		strcpy(&editDisplayBuffer[0][0], "Save Pattern");
		strcpy(&editDisplayBuffer[1][0], "success!");

	}
	else if(menu_activePage == KIT_SAVE_PAGE_OK)
	{
		memset(&editDisplayBuffer[1][0], ' ', 16);
		strcpy(&editDisplayBuffer[0][0], "Save Kit");
		strcpy(&editDisplayBuffer[1][0], "success!");
	}
#if !EURORACK_MODULE
	else if(menu_activePage == MENU_LAST_STEP_PAGE)
	{
		strcpy(&editDisplayBuffer[0][0], "Last Step ");
		uint8_t voice = menu_getActiveVoice();
		if(buttonHandler_getMode() == SELECT_MODE_LAST_STEP_TRACK) //track
		{
			strcpy(&editDisplayBuffer[0][10], "Trk: ");
			char trackNr[4];
			sprintf(trackNr, "%d", voice+1);
			strcpy(&editDisplayBuffer[0][15], trackNr);

			strcpy(&editDisplayBuffer[1][0], "Current: ");
			numtostrps(&editDisplayBuffer[1][9],seq_getTrackLength(menu_activeVoice));
		}


		else //all
		{
			strcpy(&editDisplayBuffer[0][10], "All");
			strcpy(&editDisplayBuffer[1][0], "Current: ");
			numtostrps(&editDisplayBuffer[1][9],seq_getTrackLength(menu_activeVoice));
		}



	}
#endif
#if !EURORACK_MODULE
	else if(menu_activePage == SONG_MODE_PAGE)
	{
		//show list of chained patterns
		//0123456789..
		// [002] | p05 ↑
		//> 003  | p01 ↓


		uint8_t pos = seq_songPositionPointer;
		/*if(pos==255) pos = 0;
		else if(pos>MAX_SONG_LENGTH) pos = MAX_SONG_LENGTH;
		*/


		//song position pointer if visible
		if(pos == menu_songMenuPosition)
		{
			editDisplayBuffer[0][0] = '>';
		}
		else if(pos == menu_songMenuPosition+1)
		{
			editDisplayBuffer[1][0] = '>';
		}

		//----- line 1 -----
		if(editModeActive)
		{

			numtostrpu(&editDisplayBuffer[0][2], menu_songMenuPosition, '0');

			editDisplayBuffer[0][8] = '[';
			editDisplayBuffer[0][12] = ']';
		}
		else
		{
			editDisplayBuffer[0][1] = '[';
			numtostrpu(&editDisplayBuffer[0][2], menu_songMenuPosition, '0');
			editDisplayBuffer[0][5] = ']';
		}
		editDisplayBuffer[0][7] = '|';

		if(seq_activeSong[menu_songMenuPosition] < SONG_END)
		{
			//show pattern number
			numtostrpu(&editDisplayBuffer[0][9], seq_activeSong[menu_songMenuPosition], '0');
			editDisplayBuffer[0][9] = 'p'; //overwrites the first zero... we only have 64 patterns

		}
		else if(seq_activeSong[menu_songMenuPosition] == SONG_LOOP)
		{
			strcpy(&editDisplayBuffer[0][9], "LOOP");
			if(editModeActive) editDisplayBuffer[0][13] = ']';
		}
		else if(seq_activeSong[menu_songMenuPosition] == SONG_END)
		{
			strcpy(&editDisplayBuffer[0][9], "END");
			if(editModeActive) editDisplayBuffer[0][12] = ']';
		}

		if( (menu_songMenuPosition) > 0)
			editDisplayBuffer[0][15] = ARROW_UP;


		//----- line 2 -----
		if( (menu_songMenuPosition+1) < MAX_SONG_LENGTH)
		{
			numtostrpu(&editDisplayBuffer[1][2], menu_songMenuPosition+1, '0');

			editDisplayBuffer[1][7] = '|';

			if(seq_activeSong[menu_songMenuPosition+1] < SONG_END)
			{
				//show pattern number
				numtostrpu(&editDisplayBuffer[1][9], seq_activeSong[menu_songMenuPosition + 1], '0');
				editDisplayBuffer[1][9] = 'p'; //overwrites the first zero... we only have 64 patterns

			}
			else if(seq_activeSong[menu_songMenuPosition+1] == SONG_LOOP)
			{
				strcpy(&editDisplayBuffer[1][9], "LOOP");
			}
			else if(seq_activeSong[menu_songMenuPosition+1] == SONG_END)
			{
				strcpy(&editDisplayBuffer[1][9], "END");
			}


			if( (menu_songMenuPosition+2) < MAX_SONG_LENGTH)
				editDisplayBuffer[1][15] = ARROW_DOWN;
		}

	}
#endif
}
//-----------------------------------------------------------------
/* Both Kit and component presets use the same name field and confirmation. */
int menu_saveNameCursor(char line[17], unsigned cursor, int editing)
{
    memcpy(line + 14, menuText_ok, 2);
    if (cursor >= MENU_SAVE_NAME_LENGTH) {
        line[13] = ARROW_SIGN;
        return -1;
    }
    if (editing) {
        line[4 + cursor] = '[';
        line[6 + cursor] = ']';
        return -1;
    }
    return 5 + cursor;
}

uint8_t menu_saveNameGlyphIndex(char letter)
{
    for (unsigned i = 0; i < NUM_CHARS; ++i)
        if (characterOrder[i] == letter) return i;
    return 0;
}

char menu_saveNameGlyph(uint8_t glyph)
{
    return characterOrder[glyph < NUM_CHARS ? glyph : 0];
}

uint8_t menu_stepSaveNameGlyph(uint8_t glyph, int increment)
{
    int next = glyph + increment;
    return next < 0 ? 0 : next >= NUM_CHARS ? NUM_CHARS - 1 : next;
}

static void menu_repaintLoadSavePage()
{
#if EURORACK_MODULE
    if (menu_activePage == SAVE_PAGE && menu_saveOptions.state == SAVE_STATE_REPLACE) {
        char label[17];
        snprintf(label, sizeof label, "Replace Kit %u?", (unsigned)menu_selectedPresetNr[menu_saveOptions.category]);
        menu_sceneLine(0, label);
        menu_sceneLine(1, "Push=Yes Turn=No");
        return;
    }
#endif


	const char *toptxt=0;
	//Top row
	strcpy(&editDisplayBuffer[0][0],
			menu_activePage == SAVE_PAGE ?
					PSTR("Save:") :
					PSTR("Load:"));



	switch(menu_saveOptions.category) {
	default:
	case SAVE_TYPE_KIT:
		toptxt=PSTR("Kit     ");
		break;
#if !EURORACK_MODULE
	case SAVE_TYPE_PATTERN:
		toptxt=PSTR("Pattern ");
		break;
#endif
	case LOAD_TYPE_MORPH:
		toptxt=PSTR("MorphKit");
		break;
#if !EURORACK_MODULE
	case SAVE_TYPE_SONG:
		toptxt=PSTR("Song    ");
		break;
#endif
	case SAVE_TYPE_GLO:
		toptxt=PSTR("Settings");
		break;
#if !EURORACK_MODULE
	case SAVE_TYPE_PROJECT:
		toptxt=PSTR("Project ");
		break;
	case SAVE_TYPE_ALL:
		toptxt=PSTR("All     ");
		break;
#endif
	//case SAVE_TYPE_SAMPLES:     toptxt=PSTR("Samples "); break;
	}

	strcpy(&editDisplayBuffer[0][6],toptxt);
	/*
	if(menu_saveOptions.state == SAVE_STATE_EDIT_TYPE) {
		if(editModeActive) {
			editDisplayBuffer[0][5]='[';
			editDisplayBuffer[0][14]=']';
		} else {
			//arrow before parameter
			editDisplayBuffer[0][5]= ARROW_SIGN;
		}
	}
	*/
/*
	if(menu_saveOptions.category == SAVE_TYPE_PATTERN)
	{
		if(menu_activePage == SAVE_PAGE)
		{
			if (menu_saveOptions.state == SAVE_STATE_CHANGE_NAME_DIALOG_N)
			{
				strcpy(&editDisplayBuffer[1][0], "to SD? [y/N]");
			}
			else if (menu_saveOptions.state == SAVE_STATE_CHANGE_NAME_DIALOG_Y)
			{
				strcpy(&editDisplayBuffer[1][0], "to SD? [Y/n]");
			}
		}
		else
		{
			if (menu_saveOptions.state == SAVE_STATE_CHANGE_NAME_DIALOG_N)
			{
				strcpy(&editDisplayBuffer[1][0], "from SD? [y/N]");
			}
			else if (menu_saveOptions.state == SAVE_STATE_CHANGE_NAME_DIALOG_Y)
			{
				strcpy(&editDisplayBuffer[1][0], "from SD? [Y/n]");
			}
		}
	}
	else
		*/
	{

		//Bottom row - name and number if applicable
		if( menu_saveOptions.category < SAVE_TYPE_GLO) { //no name and number for global settings or samples
			//the preset number
			numtostrpu(&editDisplayBuffer[1][1], menu_selectedPresetNr[menu_saveOptions.category],' ');

			if(menu_saveOptions.state == SAVE_STATE_EDIT_PRESET_NR)
			{
				//if(dummyEditMode) {
					editDisplayBuffer[1][0]='[';
					editDisplayBuffer[1][4]=']';
					/*
				} else {
					//arrow before parameter
					editDisplayBuffer[1][0]= ARROW_SIGN;
					//visibleCursor = VIS_CURS(1,1,1);
				}
				*/
			}
			// write the full preset name
#if EURORACK_MODULE
            if (menu_saveOptions.state == SAVE_STATE_EDIT_PRESET_NR &&
                !preset_kitPresent(menu_selectedPresetNr[menu_saveOptions.category]))
                memcpy(&editDisplayBuffer[1][5], "Empty   ", 8);
            else
#endif
			for(int i=0; i<8;i++)
			{
				editDisplayBuffer[1][5+i] = characterOrder[(uint8_t)nameEditBuffer[i]];
			}

		}

		// bottom row - for save page, we show editing box or underline cursor as applicable
		if(menu_activePage == SAVE_PAGE)
		{
			//the preset number
			if( menu_saveOptions.category < SAVE_TYPE_GLO) //not saving global settings, so print name and number
			{
				// if we are editing the name
				if( (menu_saveOptions.state >= SAVE_STATE_EDIT_NAME1) && (menu_saveOptions.state <= SAVE_STATE_EDIT_NAME8) )
				{
                    const int cursor = menu_saveNameCursor(editDisplayBuffer[1],
                        menu_saveOptions.state - SAVE_STATE_EDIT_NAME1, editModeActive);
                    if (cursor >= 0) visibleCursor = VIS_CURS(1, cursor, 1);
				}
				else if (menu_saveOptions.state == SAVE_STATE_CHANGE_NAME_DIALOG_N)
				{
					strcpy(&editDisplayBuffer[1][0], "Edit Name? [y/N]");
				}
				else if (menu_saveOptions.state == SAVE_STATE_CHANGE_NAME_DIALOG_Y)
				{
					strcpy(&editDisplayBuffer[1][0], "Edit Name? [Y/n]");
				}
			} // not saving global settings


			if((menu_saveOptions.state==SAVE_STATE_OK) ||
					(menu_saveOptions.category >= SAVE_TYPE_GLO && menu_saveOptions.state >= SAVE_STATE_EDIT_PRESET_NR))
			{
                menu_saveNameCursor(editDisplayBuffer[1], MENU_SAVE_NAME_LENGTH, 0);
			}
		} else { // bottom row - Load page is active
			//ok button shown for none
			/*
			if(menu_saveOptions.category != SAVE_TYPE_KIT) {
				memcpy(&editDisplayBuffer[1][14],menuText_ok,2);

				if((menu_saveOptions.state==SAVE_STATE_OK) ||
						(menu_saveOptions.category >= SAVE_TYPE_GLO && menu_saveOptions.state > SAVE_STATE_EDIT_TYPE)) {
					//arrow before parameter
					editDisplayBuffer[1][13]= ARROW_SIGN;
					//visibleCursor = VIS_CURS(1,14,1);
				}
			} else { //clear ok text
				*/
				editDisplayBuffer[1][14] = 0;
				editDisplayBuffer[1][15] = 0;
			//}
		}
	}
}
//-----------------------------------------------------------------
static uint8_t has2ndPage(uint8_t menuPage)
{
	uint8_t textType;
	//if in mod matrix, use modMatrixPages instead of menuPages
	if(buttonHandler_getMode() == SELECT_MODE_MOD)
	{
		if (menuPage >= 2) return 0;
		textType = pgm_read_byte(&modMatrixPages[menu_activePage][menuPage].top1 + 4);
	}
	else
	{
		// the active page
		textType = pgm_read_byte(&(*rack_page(menu_activePage, menuPage)).top1 + 4);
	}

//	const uint8_t textType = pgm_read_byte(&(*rack_page(menu_activePage, menuPage)).top1 + 4);
	if(textType != TEXT_EMPTY)
	{
		return 1;
	}
	else return 0;	

}
//-----------------------------------------------------------------
static uint8_t checkScrollSign(uint8_t activePage, uint8_t activeParameter)
{
	const uint8_t is2ndPage = (uint8_t)(activeParameter>3);

#if 1
	if(buttonHandler_getMode() == SELECT_MODE_MOD)
	{
		if(is2ndPage) {
			//if we are on 2nd screen, and there are more sub-pages after this show "*" to signify both ways are available
			if((activePage < 2-1) && (pgm_read_byte(&modMatrixPages[MENU_MIDI_PAGE][activePage+1].top1) != TEXT_EMPTY))
				return '*';
			else // on 2nd screen, no sub-pages after this
				return '<';
		} else { // on 1st screen
			if(has2ndPage(activePage)) { // have a second screen
				if(activePage > 0)  // on first screen and there are sub-pages before this and a second screen after
					return '*';
				else
					return '>';
			} else { // don't have a second screen
				if(activePage > 0) // on first screen and have sub-pages before this but not second screen after
					return '<';
				else // on first screen, no sub-pages before... would not happen
					return 0;
			}
		}
	}
	else
#endif
	{

		//**GMENU show '*' when both left and right movement are possible in the global settings menu
		// show > or < as appropriate
	#if 1
		if(menu_activePage==MENU_MIDI_PAGE) {
			if(is2ndPage) {
				//if we are on 2nd screen, and there are more sub-pages after this show "*" to signify both ways are available
				if((activePage < NUM_SUB_PAGES-1) && (pgm_read_byte(&menuPages[MENU_MIDI_PAGE][activePage+1].top1) != TEXT_EMPTY))
					return '*';
				else // on 2nd screen, no sub-pages after this
					return '<';
			} else { // on 1st screen
				if(has2ndPage(activePage)) { // have a second screen
					if(activePage > 0)  // on first screen and there are sub-pages before this and a second screen after
						return '*';
					else
						return '>';
				} else { // don't have a second screen
					if(activePage > 0) // on first screen and have sub-pages before this but not second screen after
						return '<';
					else // on first screen, no sub-pages before... would not happen
						return 0;
				}
			}
		}
		else if(menu_activePage==SEQ_PAGE) {
			if(is2ndPage) {
				//if we are on 2nd screen, and there are more sub-pages after this show "*" to signify both ways are available
				if((activePage < NUM_SUB_PAGES-1) && (pgm_read_byte(&menuPages[SEQ_PAGE][activePage+1].top1) != TEXT_EMPTY))
					return '*';
				else // on 2nd screen, no sub-pages after this
					return '<';
			} else { // on 1st screen
				if(has2ndPage(activePage)) { // have a second screen
					if(activePage > 0)  // on first screen and there are sub-pages before this and a second screen after
						return '*';
					else
						return '>';
				} else { // don't have a second screen
					if(activePage > 0) // on first screen and have sub-pages before this but not second screen after
						return '<';
					else // on first screen, no sub-pages before... would not happen
						return 0;
				}
			}
		}
#endif
	}

	if (menu_activePage <= VOICE7_PAGE && buttonHandler_getMode() != SELECT_MODE_MOD &&
        activePage == MIX_PAGE && is2ndPage) return '*';

	// normal handling for other menus
	if(has2ndPage(activePage))
		return is2ndPage?'<':'>';
	else
		return 0;

}
//-----------------------------------------------------------------
void menu_setNumSamples(uint8_t num)
{
	menu_numSamples = num;
}
//-----------------------------------------------------------------

#ifdef FREAKIT_EURO_STANDARD
static int menu_signedControl(unsigned id, unsigned raw, int *value)
{
    if (FilterEnvKit_control(id) && FilterEnvKit_max(id) == 200) {
        *value = (int)raw - 100;
        return 1;
    }
    if (id < PAR_RACK_VALUES || id >= PAR_FX_KIT_TAG) return 0;
    unsigned slot = id - PAR_RACK_VALUES, index = slot % 32;
    unsigned engine = rack_engine(activeParameters, slot / 32);
    if ((engine == ASB_ENGINE && index == TK_TUNE) || (engine == MH_ENGINE && index == MH_PITCH))
        *value = (int)raw - 64;
    else if (engine == ASP_ENGINE && (index == ASP_PITCH || index == ASP_PITCH_AMOUNT))
        *value = (int)lroundf(((int)raw - 64) * .375f);
    else if (engine == ACP_ENGINE && index < ACP_COUNT && acp_control(index)->bipolar)
        *value = (int)lroundf(acp_value(index, raw));
    else if (engine == TKC_ENGINE && (index == TK_TRANSIENT || index == TK_ATTACK_TUNE))
        *value = (int)lroundf(techno_kick_value(index, raw));
    else if (engine == ASB_ENGINE && index == ASB_SUB)
        *value = (int)lroundf(techno_kick_value(ASB_SUB_DISPLAY, raw));
    else return 0;
    return 1;
}
static int menu_bassDetail(unsigned id, unsigned raw, char *line)
{
    if (id < PAR_RACK_VALUES || id >= PAR_FX_KIT_TAG ||
        rack_engine(activeParameters, (id - PAR_RACK_VALUES) / 32) != ASB_ENGINE) return 0;
    int index = rack_techno_index(id);
    if (index < 0 || techno_kick_option(index, raw)) return 0;
    const TechnoKickControl *control = techno_kick_control(index);
    float value = techno_kick_value(index, raw);
    if (index == ASB_SUB_DISPLAY) {
        const int tenth = (int)lroundf(value*10.f);
        const int magnitude = tenth < 0 ? -tenth : tenth;
        snprintf(line, 17, "%s%d.%d dB", tenth < 0 ? "-" : tenth > 0 ? "+" : "", magnitude/10, magnitude%10);
    }
    else if (index == ASB_CURVE_DISPLAY || index == ASB_BEND_DISPLAY)
        snprintf(line, 17, "%d.%02d %s", (int)value, (int)lroundf(value*100) % 100, control->unit);
    else snprintf(line, 17, "%d %s", (int)lroundf(value), control->unit);
    return 1;
}
#endif

static int menu_delayTimeText(unsigned id, char *out)
{
    const int bus = FxKit_delayBus(activeParameters, id);
    if (bus < 0) return 0;
    const unsigned mode = rack_edit_value(FxKit_busId(bus, PAR_FX_DELAY_TYPE));
    const unsigned ms = (unsigned)(Delay_panelMs(mode, rack_edit_value(id), rack_edit_value(id + 1)) + .5f);
    out[0] = ms >= 100 ? '0' + ms / 100 : ' ';
    out[1] = ms >= 10 ? '0' + ms / 10 % 10 : ' ';
    out[2] = '0' + ms % 10;
    return 1;
}

static void menu_displayModTargetFull(uint8_t curParmVal)
{

	//**AUTOM **VELO - determine the full name to display for edit mode
	// a letters for the category and 8 letters for the name

	if( pgm_read_word(&modTargets[curParmVal].param)==PAR_NONE ) {
		strcpy(&editDisplayBuffer[1][0],menuText_off);
		return;
	}

	uint8_t nameidx = pgm_read_byte(&modTargets[curParmVal].nameIdx);

	strcpy(&editDisplayBuffer[1][0],
		(const char PROGMEM *)(&catNames[
					 pgm_read_byte(&valueNames[nameidx].category)
										]));
	strcpy(&editDisplayBuffer[1][8],
		(const char PROGMEM *)(&longNames[
					pgm_read_byte(&valueNames[nameidx].longName)
										 ]));
}

static void menu_displayModTargetShort(uint8_t curParmVal, char *valueAsText, char inclVoice)
{
	//**AUTOM **VELO - render a short name for non edit mode (encoder mode)

	if( pgm_read_word(&modTargets[curParmVal].param)==PAR_NONE ) {
		memcpy(valueAsText,menuText_off,3);
	} else {
		uint8_t off=0;
		if(inclVoice){
			// first digit is voice #, subsequent two letters are part of short name
			// remember that curParmVal is our index into modTargets, not an actual parameter number
			valueAsText[off++]=(char)(voiceFromModTargValue(curParmVal) + '0');
		}

		const uint8_t name = pgm_read_byte(&modTargets[curParmVal].nameIdx);
		memcpy(&valueAsText[off],shortNames[pgm_read_byte(&valueNames[name].shortName)],(size_t)(3-off));

	}
}

//-----------------------------------------------------------------
// paint the screen when in normal parameter edit mode
// (as opposed to repainting the load save screen)
void menu_repaintGeneric()
{
	//first get the active sub-page and parameter from the menuIndex
	const uint8_t activeParameter	= menuIndex & MASK_PARAMETER; // this will be 0 to 7 for the 4 columns
	const uint8_t activePage		= (menuIndex&MASK_PAGE)>>PAGE_SHIFT; // this is the active sub page
	uint8_t curParmVal;

	const Page *ap;
	//if in mod matrix, use modMatrixPages instead of menuPages
	if(buttonHandler_getMode() == SELECT_MODE_MOD)
	{
		ap=&modMatrixPages[menu_activePage][activePage];
	}
	else
	{
		// the active page
		ap = rack_page(menu_activePage, activePage);
#if EURORACK_MODULE
        static const char *const voicePages[] = { "OSC", "AEG", "MOD", "FM", "CLICK", "FILTER", "MIX" };
        if (menu_activePage <= VOICE7_PAGE && activePage < sizeof(voicePages) / sizeof(*voicePages)) {
            unsigned item = 0;
            while (item < 8 && pgm_read_byte(&ap->top1 + item) == TEXT_EMPTY) ++item;
            if (item == 8) {
                editModeActive = 0;
                menu_sceneLine(0, voicePages[activePage]);
                menu_sceneLine(1, "*** EMPTY ***");
                return;
            }
        }
#endif
	}
	if(editModeActive) //show single parameter with full name
	{
		//get address from top1-4 from activeParameter (base adress top1 + offset)
		uint8_t parName = pgm_read_byte(&ap->top1 + activeParameter);
		uint16_t parNr = pgm_read_word(&ap->bot1 + activeParameter);

		curParmVal = rack_edit_value(parNr);

		// just clear the whole thing
		memset(&editDisplayBuffer[0][0],' ',16);
		memset(&editDisplayBuffer[1][0],' ',16);

#if !EURORACK_MODULE
		if((rack_display_type(parNr) & 0xff) == DTYPE_AUTOM_TARGET)
		{
			//**AUTOM this is an index into modTargets now
			//Top row (which destination (1 or 2) and which voice it's targeting)
			memcpy(&editDisplayBuffer[0][0],PSTR("AutDst"),6);
			numtostru(&editDisplayBuffer[0][7],(uint8_t)( parNr - PAR_P1_DEST + 1));

			// bottom row is the category and long name for the parameter being targeted
			if( pgm_read_word(&modTargets[curParmVal].param)==PAR_NONE ) {
				//  OFF
				strcpy(&editDisplayBuffer[1][0], menuText_off);
			} else {
				memcpy(&editDisplayBuffer[0][9],PSTR("Voice"),5);
				//**AUTOM - determine voice number to display for edit mode
				// remember that curParmVal is our index into modTargets, not an actual parameter number
				numtostru(&editDisplayBuffer[0][15], voiceFromModTargValue(curParmVal));
				// display the full mod target
				menu_displayModTargetFull(curParmVal);

			}

		} // parameter type is automation target

		else // parameter type is not automation target
#endif
		{
            const char *name = longNames[pgm_read_byte(&valueNames[parName].longName)];
#if EURORACK_MODULE
            if (menu_activePage == FX_MODE_PAGE && activePage != FX_MIX_PAGE) {
                memcpy(editDisplayBuffer[1], name, strnlen(name, 12));
            } else
#endif
            {
                strcpy(editDisplayBuffer[0], catNames[pgm_read_byte(&valueNames[parName].category)]);
                strcpy(&editDisplayBuffer[0][8], name);
            }

			//Bottom row -> parameter value (set below)
#ifdef FREAKIT_EURO_STANDARD
            int signedValue;
            if (rack_techno_index(parNr) != ASB_SUB_DISPLAY && menu_signedControl(parNr, curParmVal, &signedValue)) {
                snprintf(editDisplayBuffer[1], 17, signedValue ? "%+d" : "%d", signedValue);
            } else if (menu_bassDetail(parNr, curParmVal, editDisplayBuffer[1])) {
                /* Detail uses engineering units; the overview shows encoder values. */
            } else
#endif
            if (menu_delayTimeText(parNr, &editDisplayBuffer[1][13])) {
                /* The three LCD cells already contain the effective time. */
            } else if (FilterEnvKit_control(parNr) && FilterEnvKit_max(parNr) == 200) {
                snprintf(&editDisplayBuffer[1][11], 6, "%4d%%", (int)curParmVal - 100);
            } else if (rack_techno_index(parNr) == TK_TRANSIENT) {
                int percent = (int)lroundf(techno_kick_value(TK_TRANSIENT, curParmVal));
                snprintf(&editDisplayBuffer[1][11], 6, "%4d%%", percent);
            } else if (rack_techno_index(parNr) == TK_ATTACK_TUNE) {
                int semitones = (int)lroundf(techno_kick_value(TK_ATTACK_TUNE, curParmVal));
                snprintf(&editDisplayBuffer[1][10], 7, "%3d st", semitones);
            } else switch(rack_display_type(parNr) & 0xFF)
			{
			case DTYPE_TARGET_SELECTION_CV: {
				const char *label = matrix_destination_label(matrix_destination_slot(parNr), curParmVal);
				if (label) memcpy(editDisplayBuffer[1], label, strnlen(label, 16));
				break;
			}
			case DTYPE_TARGET_SELECTION_VELO: //switch(parameters_dtypes[parNr] & 0x0F)
			case DTYPE_TARGET_SELECTION_LFO:
				//**LFO **VELO edit mode - display the full target (Cat and long name)
				// curParmVal is an index into modTargets
				menu_displayModTargetFull(curParmVal);
				break;
				/*
			case DTYPE_MIX_FM: //switch(parameters_dtypes[parNr] & 0x0F)
				if(curParmVal == 1)
					memcpy(&editDisplayBuffer[1][13], menuText_mix, 3);
				else
					memcpy(&editDisplayBuffer[1][13],menuText_fm,3);
				break;
				*/
			case DTYPE_ON_OFF: //switch(parameters_dtypes[parNr] & 0x0F)
				if(curParmVal == 1)
					memcpy(&editDisplayBuffer[1][13],menuText_on,3);
				else
					memcpy(&editDisplayBuffer[1][13],menuText_off,3);
				break;

			case DTYPE_MENU: //switch(parameters_dtypes[parNr] & 0x0F)
			{
				//get the used menu (upper 4 bit)
				const uint8_t menuId = (rack_display_type(parNr) >> 8);
				// get the value name
				getMenuItemNameForValue(menuId, curParmVal, &editDisplayBuffer[1][13]);
			}
				break; // switch(parameters[parNr].dtype&0x0F) case DTYPE_MENU

			case DTYPE_PM63: //switch(parameters_dtypes[parNr] & 0x0F)
				// -63 to +63
				if( (parNr == PAR_COARSE1) || (parNr == PAR_COARSE2) || (parNr == PAR_COARSE3) || (parNr == PAR_COARSE4) || (parNr == PAR_COARSE5) || (parNr == PAR_COARSE6)  || (parNr == PAR_FM_FREQ1) || (parNr == PAR_FM_FREQ2) || (parNr == PAR_FM_FREQ3) || (parNr == PAR_MOD_OSC_F1_CYM)  || (parNr == PAR_MOD_OSC_F2_CYM) || (parNr == PAR_MOD_OSC_F1) || (parNr == PAR_MOD_OSC_F2) )
				{
					numtostrps(&editDisplayBuffer[1][13],(int8_t)(curParmVal - 60));
                    if (curParmVal > 60 && curParmVal - 60 < 100) (&editDisplayBuffer[1][13])[0] = '+';
				}
				else
				{
					numtostrps(&editDisplayBuffer[1][13],(int8_t)(curParmVal - 63));
                    if (curParmVal > 63 && curParmVal - 63 < 100) (&editDisplayBuffer[1][13])[0] = '+';
				}

				break;

			case DTYPE_PM100:
				numtostrps(&editDisplayBuffer[1][13],(int8_t)(curParmVal - 100));
                    if (curParmVal > 100 && curParmVal - 100 < 100) (&editDisplayBuffer[1][13])[0] = '+';
				break;

			case DTYPE_NOTE_NAME: //switch(parameters_dtypes[parNr] & 0x0F)
				// note names TODO we could create another dtype but we don't want to waste them
				if(parNr >= PAR_MIDI_NOTE1 && parNr <= PAR_MIDI_NOTE7 && curParmVal==0)
					memcpy(&editDisplayBuffer[1][13],menuText_any,3);
				else
					setNoteName(curParmVal, &editDisplayBuffer[1][13]);
				break;

			case DTYPE_0b1: // the only 0/1 is automation track, make it look 1 based
				numtostrpu(&editDisplayBuffer[1][13],(uint8_t)(curParmVal+1),' ');
				break;
			default: //switch(parameters_dtypes[parNr] & 0x0F)
				// unsigned numeric value: just print the value
			case DTYPE_0B127:
			case DTYPE_0B100:
			case DTYPE_0B255:
			case DTYPE_1B16:
			case DTYPE_0B15:
			case DTYPE_1B64:
			case DTYPE_VOICE_LFO:

				if(parNr == PAR_BPM)
				{
					if(curParmVal == 0)
					{
						editDisplayBuffer[1][13] = 'E';
						editDisplayBuffer[1][14] = 'X';
						editDisplayBuffer[1][15] = 'T';
					}
					else
					{
						numtostrpu(&editDisplayBuffer[1][13],(uint8_t)(curParmVal),' ');
					}
				}
				if(parNr == PAR_MORPH_TARGET)
				{
					memcpy(&editDisplayBuffer[1][0], savefileNames[curParmVal][KIT_NAMES], 8);
					numtostrpu(&editDisplayBuffer[1][13],(uint8_t)(curParmVal),' ');
				}
				else
				{
					numtostrpu(&editDisplayBuffer[1][13],(uint8_t)(curParmVal),' ');
				}
				break;


			} //switch(parameters_dtypes[parNr] & 0x0F) end

		} // parameter type is not automation target

	} // if editmode active
	else
	{ // editmode not active - show regular menu parameters

		//check if parameters 1-4 or 5-8 are shown
		const uint8_t is2ndPage = (activeParameter>3) * 4;

		// top texts
		memcpy(&editDisplayBuffer[0][0],
			&shortNames[pgm_read_byte(&valueNames[pgm_read_byte(&ap->top1+is2ndPage)].shortName)],3);
		memcpy(&editDisplayBuffer[0][4],
			&shortNames[pgm_read_byte(&valueNames[pgm_read_byte(&ap->top2+is2ndPage)].shortName)],3);
		memcpy(&editDisplayBuffer[0][8],
			&shortNames[pgm_read_byte(&valueNames[pgm_read_byte(&ap->top3+is2ndPage)].shortName)],3);
		memcpy(&editDisplayBuffer[0][12],
			&shortNames[pgm_read_byte(&valueNames[pgm_read_byte(&ap->top4+is2ndPage)].shortName)],3);

        if (!is2ndPage && menu_activePage <= VOICE7_PAGE && ap->bot3 >= PAR_RACK_VALUES &&
            ap->bot3 < PAR_FX_KIT_TAG && (ap->bot3-PAR_RACK_VALUES)%32 == MH_OPEN_DECAY &&
            rack_hat_control(ap->bot3)) memcpy(&editDisplayBuffer[0][8], "oDc", 3);
        if (menu_activePage == FX_MODE_PAGE) {
            for (unsigned i = 0; i < 15; ++i) {
                if (editDisplayBuffer[0][i] >= 'A' && editDisplayBuffer[0][i] <= 'Z')
                    editDisplayBuffer[0][i] += 'a' - 'A';
            }
        }

		// capitalize selected item
		upr_three(&editDisplayBuffer[0][(activeParameter%4)*4]);

		//check if scroll sign needs to be shown
		uint8_t showScrollSign = checkScrollSign(activePage, activeParameter);
		editDisplayBuffer[0][15] = showScrollSign;

		// bottom values

		// some place to store the parameter value as text
		char valueAsText[4];

		for(uint8_t i=0;i<4;i++) { // for each of the four columns of values
			const uint16_t parNr = pgm_read_word(&ap->bot1 + i +is2ndPage);

			curParmVal = rack_edit_value(parNr);

			//convert the parameter uint8_t value to a 3 place char
#ifdef FREAKIT_EURO_STANDARD
            int signedValue;
            if (menu_signedControl(parNr, curParmVal, &signedValue)) {
                if (signedValue <= -100) memcpy(valueAsText, "Min", 3);
                else if (signedValue >= 100) memcpy(valueAsText, "Max", 3);
                else {
                    numtostrps(valueAsText, signedValue);
                    if (signedValue > 0) valueAsText[0] = '+';
                }
            } else
#endif
            if (menu_delayTimeText(parNr, valueAsText)) {
                /* Keep the same readout in the overview and in detail. */
            } else if (pgm_read_byte(&ap->top1 + i + is2ndPage) == TEXT_ASP_WAV) {
                memcpy(valueAsText, av_sample_sd_status(activeParameters, menu_sampleVoice()), 3);
            } else if (parNr == PAR_NONE) {
                memcpy(valueAsText, menuText_blank, 3);
			} else if (FilterEnvKit_control(parNr) && FilterEnvKit_max(parNr) == 200 && curParmVal == 0) {
                memcpy(valueAsText, "Min", 3);
            } else if (rack_techno_index(parNr) == TK_TRANSIENT) {
                int percent = (int)lroundf(techno_kick_value(TK_TRANSIENT, curParmVal));
                if (percent == -100) memcpy(valueAsText, "Min", 3);
                else if (percent < 0) numtostrps(valueAsText, percent);
                else numtostrpu(valueAsText, percent, ' ');
            } else if (rack_techno_index(parNr) == TK_ATTACK_TUNE) {
                int semitones = (int)lroundf(techno_kick_value(TK_ATTACK_TUNE, curParmVal));
                if (semitones < 0) numtostrps(valueAsText, semitones);
                else numtostrpu(valueAsText, semitones, ' ');
            } else { //not if(parNr==PAR_NONE)

                switch(rack_display_type(parNr) & 0xFF) {
				case DTYPE_TARGET_SELECTION_CV: {
					const char *label = NULL;
					switch (curParmVal) {
						case MATRIX_ENV_ATTACK: label = "EAt"; break;
						case MATRIX_ENV_DECAY: label = "EDc"; break;
						case MATRIX_ENV_AMOUNT: label = "EAm"; break;
						case MATRIX_SEND_A: label = "SnA"; break;
						case MATRIX_SEND_B: label = "SnB"; break;
						case MATRIX_SEND_C: label = "SnC"; break;
						default: label = matrix_destination_label(matrix_destination_slot(parNr), curParmVal); break;
					}
					if (label) memcpy(valueAsText, label, strnlen(label, 3));
					break;
				}
				case DTYPE_TARGET_SELECTION_VELO: //switch(parameters[parNr].dtype&0x0F)
				case DTYPE_TARGET_SELECTION_LFO: //switch(parameters[parNr].dtype&0x0F)
					//**LFO **VELO non-edit mode display short name with no numeric prefix
					menu_displayModTargetShort(curParmVal,valueAsText,0 /*dont include voice number */);
					break;
					/*
				case DTYPE_AUTOM_TARGET: //switch(parameters[parNr].dtype&0x0F)
					//AUTOM - determine the name to display for non-edit mode
					menu_displayModTargetShort(curParmVal,valueAsText,1 //include voice number );
					break;
					*/
				case DTYPE_PM63: //switch(parameters[parNr].dtype&0x0F)
					// -63 to 64
					if( (parNr == PAR_COARSE1) || (parNr == PAR_COARSE2) || (parNr == PAR_COARSE3) || (parNr == PAR_COARSE4) || (parNr == PAR_COARSE5) || (parNr == PAR_COARSE6)  || (parNr == PAR_FM_FREQ1) || (parNr == PAR_FM_FREQ2) || (parNr == PAR_FM_FREQ3) || (parNr == PAR_MOD_OSC_F1_CYM)  || (parNr == PAR_MOD_OSC_F2_CYM) || (parNr == PAR_MOD_OSC_F1) || (parNr == PAR_MOD_OSC_F2) )
					{
						numtostrps(valueAsText,(int8_t)(curParmVal - 60));
                    if (curParmVal > 60 && curParmVal - 60 < 100) (valueAsText)[0] = '+';
					}
					else
					{
						numtostrps(valueAsText,(int8_t)(curParmVal - 63));
                    if (curParmVal > 63 && curParmVal - 63 < 100) (valueAsText)[0] = '+';
					}
					break;

				case DTYPE_PM100:
					numtostrps(valueAsText,(int8_t)(curParmVal - 100));
                    if (curParmVal > 100 && curParmVal - 100 < 100) (valueAsText)[0] = '+';
					break;

				case DTYPE_NOTE_NAME: //switch(parameters[parNr].dtype&0x0F)
					// note names
					if(parNr >= PAR_MIDI_NOTE1 && parNr <= PAR_MIDI_NOTE7 && curParmVal==0)
						// for the voice note setting, the value 0 designates Any, whereas for the
						// step note name it does not. (Any means that the step note value is sent, as opposed to
						// the voice note being sent for all triggered notes)
						memcpy(valueAsText,menuText_any,3);
					else
						setNoteName(curParmVal, valueAsText);
					break;
/*
				case DTYPE_MIX_FM: //switch(parameters[parNr].dtype&0x0F)
					if(curParmVal == 1)
						memcpy(valueAsText,menuText_mix,3);
					else
						memcpy(valueAsText,menuText_fm,3);
					break;
					*/
				case DTYPE_ON_OFF: //switch(parameters[parNr].dtype&0x0F)
					if(curParmVal == 1)
						memcpy(valueAsText,menuText_on,3);
					else
						memcpy(valueAsText,menuText_off,3);
					break;
				case DTYPE_MENU: //switch(parameters[parNr].dtype&0x0F)
				{
					//get the used menu (upper 4 bit)
					const uint8_t menuId = rack_display_type(parNr) >> 8;
					getMenuItemNameForValue(menuId, curParmVal, valueAsText);
				}
					break;

				case DTYPE_0b1: // switch(parameters[parNr].dtype&0x0F)
					//automation track 0/1 value, make it look 1 based
					numtostrpu(valueAsText,(uint8_t)(curParmVal+1),' ');
					break;
				default: //switch(parameters[parNr].dtype&0x0F)
				case DTYPE_0B127:
				case DTYPE_0B100:
				case DTYPE_0B255:
				case DTYPE_1B16:
				case DTYPE_0B15:
				case DTYPE_1B64:
				case DTYPE_VOICE_LFO:
					if(parNr == PAR_BPM)
					{
						if(curParmVal == 0)
						{
							valueAsText[0] = 'E';
							valueAsText[1] = 'X';
							valueAsText[2] = 'T';
						}
						else
						{
							numtostrpu(valueAsText,curParmVal,' ');
						}
					}
					else
					{
						// fallthrough for the rest of the unsigned values
						numtostrpu(valueAsText,curParmVal,' ');
					}
					break;


				} //switch(parameters[parNr].dtype&0x0F) end

			} // if(parNr==PAR_NONE)

			//write the text to the edit buffer
			memcpy(&editDisplayBuffer[1][4*i],valueAsText,3);

		}	// for 1 to 4 .. each menu item
	} // if editmode not active
}

//-----------------------------------------------------------------
void menu_debugPrint(char* c)
{
	// just clear the whole thing
	memset(&editDisplayBuffer[0][0],' ',16);
	memset(&editDisplayBuffer[1][0],' ',16);

	//Top row left -> category
	strcpy(&editDisplayBuffer[0][0], c);


	display_needs_refresh = 1;
}
//-----------------------------------------------------------------
// repaint the screen
void menu_repaint()
{
	if(screensaver_Active) return;

	visibleCursor = 0;
#if EURORACK_MODULE
    if (av_sample_browser_active()) {
        char first[17], second[17];
        av_sample_browser_lines(first, second);
        menu_sceneLine(0, first);
        menu_sceneLine(1, second);
    } else if (lxr_component_browser_active()) {
        char first[17], second[17];
        lxr_component_browser_lines(first, second);
        menu_sceneLine(0, first);
        menu_sceneLine(1, second);
        const int cursor = lxr_component_browser_name_cursor();
        if (cursor >= 0) visibleCursor = VIS_CURS(1, cursor, 1);
    } else if (randomizerPage)
        menu_repaintRandomizer();
    else if (menu_sendsPage())
        menu_repaintSends();
    else if (menu_duckPage())
        menu_repaintDuck();
    else if (menu_activePage == SCENE_FILE_PAGE)
        menu_repaintSceneFiles();
    else if (menu_activePage == PERF_PAGE && perf_fx_view)
        menu_repaintMasterFx();
    else if (menu_activePage == PERF_PAGE && perf_scene_view)
        menu_repaintScenePerformance();
    else if (menu_activePage == MENU_MIDI_PAGE && perf_config_view)
        menu_repaintSceneConfig();
    else
#endif
	if(menu_activePage == LOAD_PAGE || menu_activePage==SAVE_PAGE)
	{
		//this is a special case because the load/save page differs from all the other pages
		menu_repaintLoadSavePage();

	}
	else if((menu_activePage >= PATTERN_LOAD_PAGE  && menu_activePage <= SONG_MODE_PAGE))
	{
		menu_repaintSimplePage();
	}
	else if(buttonHandler_getDrumButton() && menu_activePage != PERF_PAGE)
	{
		strcpy(&editDisplayBuffer[0][0], "Selected Drum ");

		strcpy(&editDisplayBuffer[1][0], "Voice: ");
		const unsigned slot = menu_activeVoice == 6 ? 5 : menu_activeVoice;
		const unsigned engine = rack_engine(activeParameters, slot);
		if (techno_kick_is_engine(engine) || engine == MH_ENGINE || engine == ACP_ENGINE || engine == ASP_ENGINE) {
			snprintf(&editDisplayBuffer[1][7], sizeof(editDisplayBuffer[1]) - 7, "%s%s",
			         rack_safe_profile() && engine == ACP_ENGINE ? ((rack_flexible_layout() || slot == 3) && rack_choice(activeParameters, slot) == ACP_ENGINE ? "AV Snare" : "AV Clap") :
                     rack_instrument(engine)->shortName, menu_activeVoice == 6 ? " Open" : "");
		} else switch(menu_activeVoice)
		{
		case 0:
		case 1:
		case 2:
			sprintf(&editDisplayBuffer[1][7], "Drum %d", menu_activeVoice+1);
			break;

		case 3:
			sprintf(&editDisplayBuffer[1][7], "Snare");
			break;

		case 4:
			sprintf(&editDisplayBuffer[1][7], "Clp/Cym");
			break;

		case 5:
			sprintf(&editDisplayBuffer[1][7], "Cl HH");
			break;

		case 6:
			sprintf(&editDisplayBuffer[1][7], "Op HH");
			break;

		default:
			numtostrps(&editDisplayBuffer[1][7],menu_activeVoice+1);
			break;

		}

	}
	else {
		menu_repaintGeneric();
#if EURORACK_MODULE
        if (menu_activePage == PERF_PAGE) menu_repaintKitSceneIndicator();
        if (menu_activePage == FX_MODE_PAGE && menu_getSubPage() != FX_MIX_PAGE && editModeActive) {
            const FxModule *module = FxBus_module(fx_page_type(activeSend));
            snprintf(editDisplayBuffer[0], sizeof(editDisplayBuffer[0]), "%c : %-12.12s",
                     (int)('A' + activeSend), module->name);
        }
#endif
	}

    if (lxr_perf_editing() && menu_activePage != SCENE_FILE_PAGE) {
        /* Use two blank cells so compact four-column values stay legible. */
        int pos = 14;
        while (pos && (editDisplayBuffer[0][pos] != ' ' || editDisplayBuffer[0][pos+1] != ' ')) --pos;
        char *row = editDisplayBuffer[0];
        if (row[pos] == ' ' && row[pos+1] == ' ') {
            row[pos] = 'E';
            row[pos+1] = '1' + lxr_perf_active();
        } else {
            /* Full four-column labels have only single-cell separators. */
            unsigned marker = 0;
            for (int i = 0; i < 16 && marker < 2; ++i)
                if (row[i] == ' ') row[i] = marker++ ? '1' + lxr_perf_active() : 'E';
        }
    }
    //now send the changes from the edit buffer to the display
	//sendDisplayBuffer();
	display_needs_refresh = 1;
};
//-----------------------------------------------------------------
char toUpperCase(char c)
{
	if(c >= 27 && c <= 52) // Lower case letters
	{
		return c-26;
	}
	return c;
}
//-----------------------------------------------------------------
char toLowerCase(char c)
{
	if(c >= 1 && c <= 26) // upper case letters
	{
		return c+26;
	}
	return c;
}
//-----------------------------------------------------------------
unsigned menu_saveNameKnob(unsigned cursor, uint8_t *glyph, unsigned pot, unsigned position)
{
    if (pot == 0) {
        const unsigned next = position / (127 / (MENU_SAVE_NAME_LENGTH - 1));
        return next < MENU_SAVE_NAME_LENGTH ? next : MENU_SAVE_NAME_LENGTH - 1;
    }
    if (pot == 1) *glyph = position > 127 / 2 ? toLowerCase(*glyph) : toUpperCase(*glyph);
    if (pot == 2) *glyph = position * (NUM_CHARS - 1) / 127;
    return cursor;
}

void menu_handleSaveScreenKnobValue(uint8_t potNr, uint8_t value)
{
    if (menu_saveOptions.state < SAVE_STATE_EDIT_NAME1 || menu_saveOptions.state > SAVE_STATE_EDIT_NAME8) return;
    const unsigned cursor = menu_saveOptions.state - SAVE_STATE_EDIT_NAME1;
    uint8_t glyph = nameEditBuffer[cursor];
    const unsigned next = menu_saveNameKnob(cursor, &glyph, potNr, value);
    nameEditBuffer[cursor] = glyph;
    if (next != cursor) {
        menu_saveOptions.state = SAVE_STATE_EDIT_NAME1 + next;
        menu_repaintAll();
    } else if (potNr < 3) menu_repaint();
}

//-----------------------------------------------------------------
void menu_showSdError(uint8_t res)
{

#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Start_IT(&htim2);	//calc sample interrupt - prio 1
#else

#endif

	lcd_process_display_interrupt = 0;
	while(sendDisplayBuffer() != 0);

	lcd_clear();
	lcd_home();
	lcd_string(res == LXR_KIT_LIMIT ? "Kit limit" : PSTR("SD Card error:"));
	lcd_setcursor(0,2);
	switch(res)
	{
		// There is no valid FAT volume on the drive or wrong lower layer implementation.
		case FR_NO_FILESYSTEM:
			lcd_string("No FS found!");
			break;

		// The lower layer, disk_read, disk_write or disk_ioctl function, reported that an unrecoverable hard error occured.
		case FR_DISK_ERR:

			lcd_string("Disk error!");
			break;

		/*The lower layer, disk_initialize function, reported that the storage device could not be got ready to work. One of the following possibilities is suspected.

		No medium in the drive.
		Wrong lower layer implementation.
		Wrong hardware configuration.
		The storage device has broken.
		*/
		case FR_NOT_READY:
			lcd_string("No Card!");
			break;

		case FR_DENIED:
			lcd_string("SD write denied");
            break;
        case LXR_SLOT_COLLISION:
            lcd_string("Slot conflict");
            break;
        case LXR_KIT_LIMIT:
#ifdef FREAKIT_EURO_STANDARD
            lcd_string("Unsupported kit");
#elif defined(FREAKIT_SAFE)
            lcd_string("Not SAFE kit");
#else
            lcd_string("2/Eng 1/Del Rev");
#endif
            break;
        case FR_INVALID_OBJECT:
            lcd_string("Invalid kit");
			break;
		case FR_NO_FILE:
			lcd_string("File not found!");
			break;

		default:
			lcd_string("unknown!");
			break;

	}
	HAL_Delay(2000);
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Stop_IT(&htim2);	//calc sample interrupt - prio 1
#else

#endif
	lcd_process_display_interrupt = 1;
}
//-----------------------------------------------------------------
void menu_handleLoadSaveMenu(int8_t inc, uint8_t btnClicked)
{
#if EURORACK_MODULE
    if (menu_activePage == SAVE_PAGE && menu_saveOptions.state == SAVE_STATE_REPLACE && inc) {
        /* Turning cancels even if a click arrives in the same scan. */
        copyNameToEditBuffer(menu_selectedPresetNr[menu_saveOptions.category], KIT_NAMES);
        menu_resetSaveParameters();
        return;
    }
#endif
	//this is a special case because the load/save page differs from all the other pages
	// when this is called, edit mode will have already been set or cleared. this is only
	// called when something has changed

	//---- handle the button ----
	if(btnClicked) {
		//if the ok button is active or we are in global save and ok is active, save/load the preset on click
	//	if( (editModeActive && menu_saveOptions.state == SAVE_STATE_OK) ||
		//	(menu_saveOptions.category >= SAVE_TYPE_GLO && menu_saveOptions.state >= SAVE_STATE_EDIT_PRESET_NR) ) {


		// Save Page
		//----------
		//
		// click confirms slot
		// -> change name? (y/N)
		// ...

		//Load Page
		//----------
		//
		// click confirms load/save

			if(menu_activePage == SAVE_PAGE) {

				/**< 0=edit kit/pat, 1=edit preset nr, 2-9 = edit name, 10=ok*/
				switch(menu_saveOptions.state)
				{
				case SAVE_STATE_EDIT_PRESET_NR:
#if EURORACK_MODULE
                    if (!preset_kitPresent(menu_selectedPresetNr[menu_saveOptions.category])) {
                        copyNameToEditBuffer(menu_loadedPresetNr[CURRENT_KIT], KIT_NAMES);
                        menu_saveOptions.state = SAVE_STATE_EDIT_NAME1;
                        break;
                    }
                    menu_saveOptions.state = SAVE_STATE_CHANGE_NAME_DIALOG_N;
#else
					//click -> change name [y/N]
					if(preset_isNameEmpty(savefileNames[menu_selectedPresetNr[menu_saveOptions.category]][menu_saveOptions.nameBuffer]))
					{
						menu_saveOptions.state = SAVE_STATE_EDIT_NAME1;
						sprintf(savefileNames[menu_selectedPresetNr[menu_saveOptions.category]][menu_saveOptions.nameBuffer], "Unnamed");
					}
					else
					{
						menu_saveOptions.state = SAVE_STATE_CHANGE_NAME_DIALOG_N;
					}
#endif
					break;

                case SAVE_STATE_REPLACE:
				case SAVE_STATE_OK:
				case SAVE_STATE_CHANGE_NAME_DIALOG_N:
					//click -> save

#if EURORACK_MODULE
                    if (menu_saveOptions.category == SAVE_TYPE_KIT) {
                        const uint8_t slot = menu_selectedPresetNr[menu_saveOptions.category];
                        const int confirmed = menu_saveOptions.state == SAVE_STATE_REPLACE;
                        char name[8];
                        for (unsigned i = 0; i < sizeof name; ++i)
                            name[i] = menu_saveNameGlyph(nameEditBuffer[i]);
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
                        HAL_TIM_Base_Start_IT(&htim2);
#endif
                        FRESULT result = preset_savePanelKit(slot, name, confirmed);
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
                        HAL_TIM_Base_Stop_IT(&htim2);
#endif
                        if (result == FR_EXIST && !confirmed) {
                            menu_saveOptions.state = SAVE_STATE_REPLACE;
                            editModeActive = 1;
                            menu_repaintAll();
                            return;
                        }
                        if (result != FR_OK) {
                            menu_showSdError(result);
                            copyNameToEditBuffer(slot, KIT_NAMES);
                            menu_resetSaveParameters();
                            return;
                        }
                        menu_loadedPresetNr[CURRENT_KIT] = slot;
                        menu_activePage = KIT_SAVE_PAGE_OK;
                        sucessTimer = systick_ticks;
                        menu_resetSaveParameters();
                        return;
                    }
#endif
					copyEditBufferToName(menu_selectedPresetNr[menu_saveOptions.category] ,menu_saveOptions.nameBuffer );
					switch(menu_saveOptions.category)
					{
#if !EURORACK_MODULE
						case SAVE_TYPE_SONG:
							//nothing to do here
							break;
						case SAVE_TYPE_PATTERN:
							preset_savePatternRAM(menu_selectedPresetNr[SAVE_TYPE_PATTERN]);
							break;
#endif
#if !EURORACK_MODULE
						case SAVE_TYPE_KIT:
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Start_IT(&htim2);	//calc sample interrupt - prio 1
#endif
#if EURORACK_MODULE
							FRESULT kitResult = preset_saveDrumsetSD(menu_selectedPresetNr[SAVE_TYPE_KIT]);
#else
							preset_saveDrumsetRam(menu_selectedPresetNr[SAVE_TYPE_KIT]);
#endif
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Stop_IT(&htim2);	//calc sample interrupt - prio 1
#endif

#if EURORACK_MODULE
							if (kitResult != FR_OK) { menu_showSdError(kitResult); menu_repaintAll(); return; }
#endif
							menu_loadedPresetNr[CURRENT_KIT] = menu_selectedPresetNr[SAVE_TYPE_KIT];
							menu_activePage = KIT_SAVE_PAGE_OK;
							sucessTimer = systick_ticks;
							menu_repaint();

							break;

#endif
						case SAVE_TYPE_GLO:
						{
							FRESULT res;
							res = preset_saveGlobals();
							if(res != FR_OK) menu_showSdError(res);
						}
							break;
#if !EURORACK_MODULE
						case SAVE_TYPE_PROJECT:
						{
							FRESULT res;
							if(!seq_isRunning())
							{
								HAL_TIM_Base_Stop(&htim2);	//calc sample interrupt - prio 1
							}

							res = preset_saveProject(menu_selectedPresetNr[SAVE_TYPE_PROJECT]);
							if(!seq_isRunning())
							{
								  HAL_TIM_Base_Start_IT(&htim2);	//calc sample interrupt - prio 1
							}

							if(res != FR_OK) menu_showSdError(res);
						}
							break;


						case SAVE_TYPE_ALL:
							//preset_saveProject(menu_currentPresetNr[SAVE_TYPE_ALL],1);
							break;
#endif
					}
					menu_resetSaveParameters();
					break;

				case SAVE_STATE_CHANGE_NAME_DIALOG_Y:
#if !EURORACK_MODULE
					if(menu_saveOptions.category == SAVE_TYPE_PATTERN)
					{
						for(uint8_t i=0;i<NUM_PATTERN;i++)
						{
							preset_savePatternRAM(i);

						}
						menu_activePage = PATTERN_SAVE_PAGE_OK;
						sucessTimer = systick_ticks;
						menu_repaint();
					}
					else
#endif
					{
						//click -> edit name
						menu_saveOptions.state = SAVE_STATE_EDIT_NAME1;
						//copy current preset name to target slot
						uint8_t type = NUM_CURRENT;
						switch(menu_saveOptions.category)
						{
							case SAVE_TYPE_KIT:
								type = CURRENT_KIT;
								break;

#if !EURORACK_MODULE
							case SAVE_TYPE_SONG:
								type = CURRENT_SONG;
								break;
#endif
							case LOAD_TYPE_MORPH:
								type = CURRENT_MORPH;
								break;
#if !EURORACK_MODULE
							case SAVE_TYPE_PROJECT:
								type = CURRENT_PROJECT;
								break;
#endif

							default:
#if !EURORACK_MODULE
							case SAVE_TYPE_PATTERN:
							case SAVE_TYPE_ALL:
#endif
							case SAVE_TYPE_GLO:

								break;
						}
						if(type != NUM_CURRENT)
						{
							//TODO: check naming here!
							copyNameToEditBuffer(menu_loadedPresetNr[type],menu_saveOptions.nameBuffer );
							//memcpy((void*)savefileNames[menu_selectedPresetNr[menu_saveOptions.category]][menu_saveOptions.nameBuffer], (const void*)savefileNames[menu_loadedPresetNr[type]][menu_saveOptions.nameBuffer],8);
						}
					}
					break;
				case SAVE_STATE_EDIT_NAME1:
				case SAVE_STATE_EDIT_NAME2:
				case SAVE_STATE_EDIT_NAME3:
				case SAVE_STATE_EDIT_NAME4:
				case SAVE_STATE_EDIT_NAME5:
				case SAVE_STATE_EDIT_NAME6:
				case SAVE_STATE_EDIT_NAME7:
				case SAVE_STATE_EDIT_NAME8:
					break;

				}



			} else { //menu_activePage != SAVE_PAGE

				//load page 
				switch(menu_saveOptions.category) {

				case SAVE_TYPE_KIT: ;
#if 1
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Start_IT(&htim2);	//calc sample interrupt - prio 1
#endif
					FRESULT loaded = preset_loadDrumsetRam(menu_selectedPresetNr[menu_saveOptions.category],0, 0);
                    if (loaded != FR_OK) {
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
                        HAL_TIM_Base_Stop_IT(&htim2);
#endif
                        menu_showSdError(loaded); menu_repaintAll(); return;
                    }
					menu_TargetVoiceGapIndex = getModTargetGapIndex(activeParameters[PAR_TARGET_LFO1 + menu_activeVoice]);

					menu_loadedPresetNr[CURRENT_KIT] = menu_selectedPresetNr[menu_saveOptions.category];



#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Stop_IT(&htim2);	//calc sample interrupt - prio 1
#endif
					//store selected kit in current pattern
#if USE_PATTERN_EDIT_BUFFER
					patternBackupBuffer.kitNr = menu_loadedPresetNr[CURRENT_KIT];

#else
#if !EURORACK_MODULE
					seq_patternSet.kitNr[seq_activePattern] = menu_loadedPresetNr[CURRENT_KIT];
#endif
#endif

#else
					preset_loadDrumset(menu_selectedPresetNr[menu_saveOptions.category],0);
					// **LFOTARGFIX - save the gap index
					menu_TargetVoiceGapIndex = getModTargetGapIndex(activeParameters[PAR_TARGET_LFO1 + menu_activeVoice]);
#endif
					break;

				case LOAD_TYPE_MORPH:
#if 1
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Start_IT(&htim2);	//calc sample interrupt - prio 1
#endif
					preset_loadDrumsetRam(menu_selectedPresetNr[menu_saveOptions.category],1, 0);
					activeParameters[PAR_MORPH_KIT_DEST] = menu_selectedPresetNr[menu_saveOptions.category];
					menu_loadedPresetNr[CURRENT_MORPH] = menu_selectedPresetNr[menu_saveOptions.category];
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
	HAL_TIM_Base_Stop_IT(&htim2);	//calc sample interrupt - prio 1
#endif
#else
					//load to morph buffer
					preset_loadDrumset(menu_selectedPresetNr[menu_saveOptions.category],1);
#endif
					break;
#if !EURORACK_MODULE
				case SAVE_TYPE_SONG:
					//just set pointer to other song
					seq_activeSong = seq_songData[menu_selectedPresetNr[menu_saveOptions.category]];
					menu_loadedPresetNr[CURRENT_SONG] = menu_selectedPresetNr[menu_saveOptions.category];
					break;
#endif
#if !EURORACK_MODULE
				case SAVE_TYPE_PATTERN:
					//if(preset_loadPatternSD(menu_currentPresetNr[SAVE_TYPE_PATTERN]))
						//menu_resetSaveParameters();

					switch(menu_saveOptions.state)
					{
						case SAVE_STATE_CHANGE_NAME_DIALOG_Y:
							for(uint8_t i=0;i<NUM_PATTERN;i++)
							{
								preset_loadPatternRAM(i);
								menu_resetSaveParameters();
							}
							//editModeActive = 1; //to prevent confirmation encoder click from setting edit mode active (toggle)
							//buttonHandler_buttonPressed(BUT_MODE1); //return to main menu
							menu_saveOptions.state = SAVE_STATE_CHANGE_NAME_DIALOG_N;
							break;

						default:
						case SAVE_STATE_CHANGE_NAME_DIALOG_N:
							break;
					}
					break;
#endif


#if !EURORACK_MODULE
				case SAVE_TYPE_PROJECT:
				{

					FRESULT res;


					res = preset_loadProject(menu_selectedPresetNr[SAVE_TYPE_PROJECT]);

					if(res == FR_NO_FILE)
					{
						res = preset_createProject(menu_selectedPresetNr[SAVE_TYPE_PROJECT]);
					}

					if(res != FR_OK)
					{
						menu_showSdError(res);
					}
					else
					{
						menu_loadedPresetNr[CURRENT_PROJECT] = menu_selectedPresetNr[SAVE_TYPE_PROJECT];
						menu_resetSaveParameters();
					}
				}
					break;
#endif
/*
				case SAVE_TYPE_ALL:
					preset_loadAll(menu_currentPresetNr[SAVE_TYPE_ALL],1);
					menu_resetSaveParameters();
					break;
*/
				case SAVE_TYPE_GLO:
					preset_loadGlobals();
					menu_resetSaveParameters();						
					break;
#if USE_SAMPLES
				case SAVE_TYPE_SAMPLES:

					//spi_deInit();
					//send load sample command to mainboard
					frontPanel_sendData(SAMPLE_CC,SAMPLE_START_UPLOAD,0x00);

					//Display load message
					lcd_clear();
					lcd_home();
					lcd_string(PSTR("Sample upload"));
					lcd_setcursor(0,2);
					lcd_string(PSTR("Started"));
					//wait for ack
					{
						uint8_t ret = uart_waitAck();
						if(ret == ACK)
						{

						}
						else
						{

						}
					}
					//re-initialize SD-Card
					preset_init();
					//redraw screen
					// menu_repaintAll(); screen will be repainted later, relax!

					frontPanel_sendData(SAMPLE_CC,SAMPLE_COUNT,0x00);

					break;
#endif

				default:
					break;
				}
			} // menu_activePage == or != SAVE_PAGE
		//} // if ok button active
	} // btnClicked

	//if not in name edit mode, always set edit mode active true. (is this a dirty hack?!?)
	if(!((menu_saveOptions.state >= SAVE_STATE_EDIT_NAME1) && (menu_saveOptions.state <= SAVE_STATE_OK))) editModeActive = 1;


//####### handle the encoder #######
	if(editModeActive)
	{
		//encoder changes value
		///**< 0=edit kit/pat, 1=edit preset nr, 2 = edit name*/
		switch(menu_saveOptions.state) {

/*
		case 0: //switch(menu_saveOptions.state) - edit kit/Pat

			//No more category change with encoder or pots


			if(inc<0) {
				if(menu_saveOptions.category!=0) {
					menu_saveOptions.category--;
				}
			} else if(inc>0) {
				if(menu_saveOptions.category < NUM_SAVE_TYPES-1) {
					menu_saveOptions.category++;
				}
			}

			preset_loadName(menu_currentPresetNr[menu_saveOptions.category],menu_saveOptions.category);

			break;
			*/

        case SAVE_STATE_EDIT_PRESET_NR: {
            int slot = menu_selectedPresetNr[menu_saveOptions.category] + inc;
            if (slot < 0) slot = 0;
            if (slot >= NUM_KIT_SLOTS) slot = NUM_KIT_SLOTS - 1;
            menu_selectedPresetNr[menu_saveOptions.category] = slot;
        }
			copyNameToEditBuffer(menu_selectedPresetNr[menu_saveOptions.category],menu_saveOptions.nameBuffer );
			break; //switch(menu_saveOptions.state) - edit preset nr
		case SAVE_STATE_CHANGE_NAME_DIALOG_N:
		case SAVE_STATE_CHANGE_NAME_DIALOG_Y:
			if(inc<0)
			{
				if(menu_saveOptions.state > SAVE_STATE_CHANGE_NAME_DIALOG_Y) menu_saveOptions.state--;

			}
			else if(inc>0)
			{
				if(menu_saveOptions.state < SAVE_STATE_CHANGE_NAME_DIALOG_N) menu_saveOptions.state++;

			}
			break;
		//edit name
		case SAVE_STATE_EDIT_NAME1: // switch(menu_saveOptions.state) char 1
		case SAVE_STATE_EDIT_NAME2: // switch(menu_saveOptions.state) char 2
		case SAVE_STATE_EDIT_NAME3: // switch(menu_saveOptions.state) char 3
		case SAVE_STATE_EDIT_NAME4: // switch(menu_saveOptions.state) char 4
		case SAVE_STATE_EDIT_NAME5: // switch(menu_saveOptions.state) char 5
		case SAVE_STATE_EDIT_NAME6: // switch(menu_saveOptions.state) char 6
		case SAVE_STATE_EDIT_NAME7: // switch(menu_saveOptions.state) char 7
		case SAVE_STATE_EDIT_NAME8: // switch(menu_saveOptions.state) char 8
            {
                const unsigned cursor = menu_saveOptions.state - SAVE_STATE_EDIT_NAME1;
                nameEditBuffer[cursor] = menu_stepSaveNameGlyph(nameEditBuffer[cursor], inc);
            }
			break;

		case SAVE_STATE_OK:

			break;

		default: //switch(menu_saveOptions.state)
			break;
		} //switch(menu_saveOptions.state)
	}

	else { //editModeActive is false


		//encoder selects value to change
		if(inc<0) {
			//encoder no longer selects category/type
			if(menu_saveOptions.state > SAVE_STATE_EDIT_NAME1) {
				menu_saveOptions.state --;
				//no name edit on load page
				if(menu_activePage == LOAD_PAGE && menu_saveOptions.state >= SAVE_STATE_EDIT_NAME1) {
					menu_saveOptions.state = SAVE_STATE_EDIT_PRESET_NR;
				}
			}
		} else if(inc>0) {
			if(menu_saveOptions.state < SAVE_STATE_OK) {
				menu_saveOptions.state ++;

				if(menu_activePage == LOAD_PAGE)
				{
					//no name edit on load page
					if(menu_saveOptions.state >= SAVE_STATE_EDIT_NAME1 ) {
						menu_saveOptions.state = SAVE_STATE_OK;
					}

					//ok button only for load pattern
					//if( (menu_saveOptions.what != SAVE_TYPE_PATTERN) &&
					//	(menu_saveOptions.what >= SAVE_TYPE_GLO)  && menu_saveOptions.state == SAVE_STATE_OK ) {
					//	menu_saveOptions.state = SAVE_STATE_EDIT_PRESET_NR;
					//}
				}
			}
		} // inc<0

	} //editModeActive

}

#if !EURORACK_MODULE
void menu_handleSongMenu(int8_t inc, uint8_t btnClicked)
{
	if(editModeActive)
	{
#define SONG_END MAX_PATTERN
#define SONG_LOOP SONG_END+1
		if(inc>0)
		{
			 if(seq_activeSong[menu_songMenuPosition] < SONG_LOOP) seq_activeSong[menu_songMenuPosition]++;
		}
		else if(inc<0)
		{
			if(seq_activeSong[menu_songMenuPosition] > 0)seq_activeSong[menu_songMenuPosition]--;
		}
	}
	else
	{
		if(inc>0)
		{
			if(menu_songMenuPosition > MAX_SONG_LENGTH) menu_songMenuPosition = 0;
			if(menu_songMenuPosition < (MAX_SONG_LENGTH-1) ) menu_songMenuPosition++;
		}
		else if(inc<0)
		{
			if(menu_songMenuPosition > 0) menu_songMenuPosition--;
		}
	}
	//repaint handled in base encoder function
	//if(btnClicked) menu_repaintAll();
	//else menu_repaint();

}
#endif
// given a menu id returns the number of entries
static uint8_t getMaxEntriesForMenu(uint8_t menuId)
{
    if (menuId == MENU_DELAY_STEREO) return DELAY_STEREO_MAX_MS + 1;
    if (menuId == MENU_REVERB_LOW_CUT) return 6;
    if (menuId == MENU_MODULAR_HAT_SOURCE) return 2;
    if (menuId >= MENU_TECHNO_KICK) {
        const TechnoKickControl *control = techno_kick_control(menuId - MENU_TECHNO_KICK);
        return control ? control->maximum + 1 : 0;
    }
	switch(menuId) // clever GCC. no need to use pgm_read_byte
	{
	case MENU_TRANS:
		return transientNames[0][0];
	case MENU_ENGINE: return MENU_ENGINE_COUNT;
	case MENU_AUDIO_OUT:
		return outputNames[0][0];
	case MENU_AUDIO_OUT_FX:
		return outputNamesFx[0][0];
	case MENU_FILTER:
		return filterTypes[0][0];
	case MENU_SYNC_RATES:
		return syncRateNames[0][0];
	case MENU_LFO_WAVES:
		return lfoWaveNames[0][0];
	case MENU_RETRIGGER:
		return retriggerNames[0][0];
	case MENU_FOLLOW:
		return followNames[0][0];
		break;
	case MENU_SEQ_QUANT:
		return quantisationNames[0][0];
	case MENU_MIDI:
		return midiModes[0][0];
	case MENU_NEXT_PATTERN:
		return nextPatternNames[0][0];
	case MENU_WAVEFORM:
		return (uint8_t)(waveformNames[0][0] + menu_numSamples);
	case MENU_ROLL_RATES:
		return rollRateNames[0][0];
	case MENU_MIDI_ROUTING:
		return midiRoutingNames[0][0];
	case MENU_MIDI_FILTERING:
		return midiFilterNames[0][0];
	case MENU_PPQ_OUT:
		return ppqOutNames[0][0];
	case MENU_PPQ_IN:
		return ppqInNames[0][0];
	case MENU_MIX_FM:
		return mixFmNames[0][0];

	case MENU_FX:
		return fxNames[0][0];

	case MENU_DIST:
		return distNames[0][0];

	case MENU_RATIO:
		return ratioNames[0][0];

	case MENU_DELAY:
		return delayNames[0][0];

	case MENU_REVERB:
		return reverbNames[0][0];

	case MENU_PAT_MODE:
		return patModeNames[0][0];

	case MENU_STEP_FLAM:
		return stepFlamNames[0][0];

	case MENU_STEP_SHIFT:
			return stepShiftNames[0][0];

	case MENU_CV_SRC:
			return cvSrcNames[0][0];

	case MENU_CV_SAVE:
		return cvSaveNames[0][0];

	default:
		return 0;
	}
}

// given a menu id, and a value returns the name from PROGMEM
static void getMenuItemNameForValue(const uint8_t menuId, const uint8_t curParmVal, char *buf)
{
	const void *p=0;
    if (menuId == MENU_DELAY_STEREO) {
        const unsigned ms = curParmVal <= DELAY_STEREO_MAX_MS ? curParmVal : 0;
        buf[0] = ' ';
        buf[1] = ms < 10 ? ' ' : '0' + ms / 10;
        buf[2] = '0' + ms % 10;
        return;
    }
    if (menuId == MENU_REVERB_LOW_CUT) {
        static const char hz[][4] = {"Off", " 80", "120", "180", "250", "400"};
        memcpy(buf, hz[curParmVal < 6 ? curParmVal : 0], 3);
        return;
    }
    if (menuId == MENU_MODULAR_HAT_SOURCE) {
        memcpy(buf, curParmVal == 0 ? "808" : "909", 3);
        return;
    }
    if (menuId >= MENU_TECHNO_KICK) {
        const char *name = techno_kick_option(menuId - MENU_TECHNO_KICK, curParmVal);
        memset(buf, ' ', 3);
        if (name) memcpy(buf, name, strlen(name) < 3 ? strlen(name) : 3);
        return;
    }
	switch(menuId)
	{
	case MENU_TRANS:
		p = transientNames[curParmVal + 1];
		break;
	case MENU_ENGINE: {
		const RackInstrument *instrument = rack_instrument(rack_engine_from_menu(curParmVal));
		p = instrument ? instrument->shortName : "N/A";
#ifdef FREAKIT_SAFE5
        /* The compact parameter cell copies exactly three characters. */
        if (curParmVal == MENU_ENGINE_CLAP) p = (rack_flexible_layout() || menu_activeVoice == 3) ? "ASN" : "ACP";
        if (curParmVal == MENU_ENGINE_CLAP4) p = "ACP";
#elif defined(FREAKIT_SAFE)
        if (curParmVal == MENU_ENGINE_CLAP) p = menu_activeVoice == 3 ? "AV Snare" : "AV Clap";
#endif
		break;
	}
	case MENU_AUDIO_OUT:
        if (curParmVal >= MIXER_ROUTING_FX_BUS && curParmVal <= MIXER_ROUTING_FX_C) {
            buf[0] = 'F';
            buf[1] = 'X';
            buf[2] = 'A' + curParmVal - MIXER_ROUTING_FX_BUS;
            return;
        }
		p = outputNames[(curParmVal < outputNames[0][0] ? curParmVal : 0) + 1];
		break;
	case MENU_AUDIO_OUT_FX:
		p = outputNamesFx[curParmVal + 1];
		break;
	case MENU_FILTER:
		p = filterTypes[curParmVal + 1];
		break;
	case MENU_WAVEFORM:
		if(curParmVal < waveformNames[0][0])
			p=waveformNames[curParmVal + 1];
		else
		{
			buf[0]='s';
			buf[2]=' ';
			numtostru(&buf[1],(uint8_t)(curParmVal - waveformNames[0][0]));
			return;
		}
		break;

	case MENU_SYNC_RATES:
		p=syncRateNames[curParmVal + 1];
		break;
	case MENU_LFO_WAVES:
		p=lfoWaveNames[curParmVal+1];
		break;
	case MENU_RETRIGGER:
		p=retriggerNames[curParmVal+1];
		break;
	case MENU_FOLLOW:
		p=followNames[curParmVal+1];
		break;
	case MENU_SEQ_QUANT:
		p=quantisationNames[curParmVal+1];
		break;
	case MENU_MIDI:
		p=midiModes[curParmVal+1];
		break;
	case MENU_NEXT_PATTERN:
		p=nextPatternNames[curParmVal+1];
		break;
	case MENU_ROLL_RATES:
		p=rollRateNames[curParmVal+1];
		break;
	case MENU_MIDI_ROUTING:
		p=midiRoutingNames[curParmVal+1];
		break;
	case MENU_MIDI_FILTERING:
		p=midiFilterNames[curParmVal+1];
		break;
	case MENU_PPQ_IN:
		p=ppqInNames[curParmVal+1];
		break;
	case MENU_PPQ_OUT:
		p=ppqOutNames[curParmVal+1];
		break;
	case MENU_MIX_FM:
		p=mixFmNames[curParmVal+1];
		break;

	case MENU_FX:
		p=fxNames[curParmVal+1];
		break;

	case MENU_DIST:
		p=distNames[curParmVal+1];
		break;

	case MENU_RATIO:
		p=ratioNames[curParmVal+1];
		break;

	case MENU_DELAY:
		p=delayNames[curParmVal+1];
		break;

	case MENU_REVERB:
		p=reverbNames[curParmVal+1];
		break;

	case MENU_PAT_MODE:
		p=patModeNames[curParmVal+1];
		break;

	case MENU_STEP_FLAM:
		p=stepFlamNames[curParmVal+1];
		break;

	case MENU_STEP_SHIFT:
		p=stepShiftNames[curParmVal+1];
		break;

	case MENU_CV_SRC:
		p=cvSrcNames[curParmVal+1];
		break;

	case MENU_CV_SAVE:
		p=cvSaveNames[curParmVal+1];
			break;


	default:
		p=menuText_dash;
		break;
	}
	memcpy(buf,p,3);

}

//-----------------------------------------------------------------
// called when either the encoder is rotated, or the encoder button is clicked
// inc - the number of clicks the encoder has moved
// button - 1 if the button is depressed, 0 if its not
static void menu_dispatchEncoder(int8_t inc, uint8_t button);

void menu_parseEncoder(int8_t inc, uint8_t button)
{
#if EURORACK_MODULE
    if (button || lastEncoderButton) dataDirection = 0;
    /* The encoder driver already debounces both edges. Delay only the
       detail toggle. A turn while held requests fine editing immediately. */
    static uint8_t waiting, consumed, originPage, originMode;
    static uint32_t started;
    if (consumed) {
        if (!button) consumed = 0;
        return;
    }
    const uint8_t mode = buttonHandler_getMode();
    const int eligible = !randomizerPage && !lxr_component_browser_active() && !av_sample_browser_active() &&
        !(menu_activePage <= VOICE7_PAGE && mode == SELECT_MODE_VOICE && menuIndex == 0 &&
          rack_engine(activeParameters, menu_sampleVoice()) == ASP_ENGINE) &&
        !buttonHandler_getShiftButton() && !screensaver_Active &&
        ((menu_activePage <= VOICE7_PAGE && mode == SELECT_MODE_VOICE) ||
          (menu_activePage == FX_MODE_PAGE && !menu_duckPage() && !menu_sendsPage()));
    if (waiting) {
        if (!eligible || originPage != menu_activePage || originMode != mode) {
            waiting = 0;
            consumed = button;
            return;
        }
        if (HAL_GetTick() - started >= 400u) {
            waiting = 0;
            consumed = button;
            if (menu_preset_quick()) return;
            consumed = 0;
        } else if (button && !inc) return;
        waiting = 0;
        menu_dispatchEncoder(0, 1);
        if (button && !inc) return;
    } else if (eligible && button && !lastEncoderButton && !inc) {
        waiting = 1;
        started = HAL_GetTick();
        originPage = menu_activePage;
        originMode = mode;
        screensaver_touch();
        return;
    }
#endif
    menu_dispatchEncoder(inc, button);
}

static void menu_dispatchEncoder(int8_t inc, uint8_t button)
{
#if EURORACK_MODULE
    if (av_sample_browser_active()) {
        const uint8_t clicked = button && !lastEncoderButton;
        lastEncoderButton = button;
        if (inc || clicked) {
            screensaver_touch();
            av_sample_browser_encoder(activeParameters, inc, clicked, HAL_GetTick());
            menu_repaintAll();
        }
        return;
    }
    if (!randomizerPage && !lxr_perf_editing() && button && !lastEncoderButton && !screensaver_Active && menu_activePage <= VOICE7_PAGE &&
        buttonHandler_getMode() == SELECT_MODE_VOICE && menuIndex == 0 &&
        rack_engine(activeParameters, menu_sampleVoice()) == ASP_ENGINE) {
        lastEncoderButton = button;
        menu_preset_remember_origin();
        av_sample_browser_begin(menu_sampleVoice(), activeParameters, HAL_GetTick());
        menu_repaintAll();
        return;
    }
    if (lxr_component_browser_active()) {
        const uint8_t clicked = button && !lastEncoderButton;
        lastEncoderButton = button;
        if (inc || clicked) {
            screensaver_touch();
            lxr_component_browser_encoder(inc, clicked);
            if (lxr_component_browser_active()) menu_repaintAll();
            else menu_returnFromComponentPreset();
        }
        return;
    }
    if (randomizerPage) {
        const uint8_t clicked = button && !lastEncoderButton;
        lastEncoderButton = button;
        if (inc || clicked) {
            const uint8_t asleep = screensaver_Active;
            screensaver_touch();
            if (!asleep) menu_handleRandomEncoder(inc, clicked);
        }
        return;
    }
    if (menu_duckPage() || menu_sendsPage()) {
        const uint8_t clicked = button && !lastEncoderButton;
        lastEncoderButton = button;
        if (inc || clicked) {
            const uint8_t asleep = screensaver_Active;
            screensaver_touch();
            if (!asleep) {
                if (menu_sendsPage()) menu_handleSendEncoder(inc, clicked);
                else menu_handleDuckEncoder(inc, clicked);
            }
        }
        return;
    }
    if (menu_activePage == SCENE_FILE_PAGE || (menu_activePage == PERF_PAGE && (perf_scene_view || perf_fx_view))) {
        const uint8_t clicked = button && !lastEncoderButton;
        const uint8_t changed = button != lastEncoderButton;
        lastEncoderButton = button;
        if (!inc && !changed) return;
        const uint8_t asleep = screensaver_Active;
        screensaver_touch();
        if (asleep) return;
        if (menu_activePage == SCENE_FILE_PAGE) {
            menu_handleSceneFiles(inc, clicked);
        } else if (perf_fx_view) {
            menu_handleMasterFxEncoder(inc, clicked);
        } else if (clicked) {
            if (!lxr_perf_source()) {
                lxr_perf_set_amount(0);
                perf_display_dirty = 1;
            }
        } else {
            if (inc) menu_adjustSceneAmount(menu_dataDelta(inc, DATA_MORPH));
        }
        return;
    }
#endif
	uint8_t btnClicked=0;
	// handle the button being clicked or released
	if(button != lastEncoderButton) { // was the button clicked?
		btnClicked=button;
		if(btnClicked)
		{

#if !EURORACK_MODULE
			if (copyClear_Mode == MODE_CLEAR)
			{
				//execute
				copyClear_executeClear();
			}
			else
#endif
			{
			// toggle edit mode
				if(!screensaver_Active)
					editModeActive = (uint8_t)(1-editModeActive);
			}
		}
		lastEncoderButton = button;
		if(!screensaver_Active)
			menu_repaintAll();
	} else if(inc==0)
		return; // nothing has changed. do nothing

	screensaver_touch();

	//invert encoder
	//inc = (int8_t)(inc * -1);

#if EURORACK_MODULE
    if (menu_activePage == MENU_MIDI_PAGE && perf_config_view) {
        menu_changeSceneConfig(inc);
        return;
    }
#endif
	if(menu_activePage == LOAD_PAGE || menu_activePage == SAVE_PAGE) {
		menu_handleLoadSaveMenu(inc, btnClicked);
	}
#if !EURORACK_MODULE
	else if(menu_activePage == SONG_MODE_PAGE)
	{
		menu_handleSongMenu(inc, btnClicked);
	}
#endif
#if !EURORACK_MODULE
	else if (menu_activePage == MENU_LAST_STEP_PAGE)
	{
		uint8_t mode = buttonHandler_getMode();
		uint8_t l = seq_getTrackLength(menu_activeVoice);
		if(inc < 0)
		{
			if(l!=1)
				l += inc;
		}
		else
		{
			l += inc;
			if(l > 64) l = 64;
		}

		if(mode == SELECT_MODE_LAST_STEP_TRACK)
		{
			seq_setTrackLength(menu_activeVoice, l);
		}
		else if (mode == SELECT_MODE_LAST_STEP_ALL)
		{
			for(int i=0;i<7;i++)
			{
				seq_setTrackLength(i, l);
			}
		}

	}
#endif
	else if(inc!=0) {
		//============================= handle encoder change ==============================
#if !EURORACK_MODULE
		if(copyClear_isClearModeActive()) {
			//encoder selects clear target
			uint8_t target = copyClear_getClearTarget();
			if(inc<0) {
				if(target!=0) {
					target--;
				}
			} else if(inc>0) {
				if(target!=CLEAR_AUTOMATION2) {
					target++;
				}
			}
			copyClear_setClearTarget(target);
			return;

		} else
#endif
			if(editModeActive) {
			// edit mode is active so change the value of the current parameter
			menu_encoderChangeParameter(inc);
			//re-enable editMode, since switch sub page turns it off while switching fx menu
			editModeActive=1;
			menu_repaint();
			return;
		} else {
			//edit mode not active so encoder selects active parameter
			menu_moveToMenuItem(inc);
		}

	}
	menu_repaintAll();

}

//-----------------------------------------------------------------
// called when edit mode is active
// encoder controls parameter value
// given a delta, will apply that to the current parameter
static uint8_t menu_applyRackParameter(uint16_t id, uint8_t value)
{
#ifdef FREAKIT_SAFE
    if (!rack_value_allowed(activeParameters, id, value)) return 1;
#endif
    if (id == PAR_FX_TYPE || id == PAR_FX_B_TYPE || id == PAR_FX_C_TYPE) {
        if (rack_edit_value(id) != value && FxKit_assign(activeParameters, id, value)) {
            if (id == PAR_FX_TYPE) preset_sendDrumsetParametersImmediate();
            menu_repaintAll();
        }
        return 1;
    }
    if (duck_depth_parameter(id)) {
        duck_kit_set_depth(activeParameters, id - PAR_DUCK_DEPTH, value);
        return 1;
    }
    if (FilterEnvKit_control(id)) {
        FilterEnvKit_set(activeParameters, id, value);
        return 1;
    }
    if (id >= PAR_RACK_ENGINE && id < PAR_RACK_ENGINE + 6) {
        unsigned channel = id - PAR_RACK_ENGINE;
        if (value >= MENU_ENGINE_MISSING) return 1;
        const unsigned engine = rack_engine_from_menu(value);
        if (rack_choice(activeParameters, channel) == engine ||
            !rack_can_assign(activeParameters, channel, engine)) return 1;
#if EURORACK_MODULE
        if (lxr_random_device_busy()) return 1;
        lxr_random_device_forget_voice(channel);
#endif
        rack_assign(activeParameters, channel, engine);
        preset_sendDrumsetParametersImmediate();
        menu_repaintAll();
        return 1;
    }
    FxKit_markDirectOutput(activeParameters, id, value);
    if (FxKit_control(id)) {
        FxKit_set(activeParameters, id, value);
        if (id == PAR_FX_B_TYPE || id == PAR_FX_C_TYPE) menu_repaintAll();
        return 1;
    }
    if (id >= PAR_RACK_VALUES && id < PAR_FX_KIT_TAG) {
        const ModularHatControl *hat = rack_hat_control(id);
        if (rack_clap_control(id) && value > 100) value = 100;
        if (hat && value > hat->maximum) value = hat->maximum;
        if (hat && activeParameters[id] != value) {
            const unsigned index = (id - PAR_RACK_VALUES) % 32;
            uint8_t *eq = &activeParameters[id - index + MH_EQ_BYTE];
            if (index == MH_LOW_CUT) *eq = MH_EQ_CONTINUOUS;
            else if (index == MH_LOW && *eq != MH_EQ_CONTINUOUS) *eq = MH_EQ_FULL;
        }
        activeParameters[id] = value;
        return 1;
    }
    return 0;
}

#if EURORACK_MODULE
static int menu_adjustSceneParameter(uint16_t id, int16_t diff, int factory);
#endif

static void menu_encoderChangeParameter(int8_t inc)
{

	const uint8_t activeParameter	= menuIndex & MASK_PARAMETER;
	const uint8_t activePage		= (menuIndex&MASK_PAGE)>>PAGE_SHIFT;

	//get address from top1-8 from activeParameter (base adress top1 + offset)
	uint16_t paramNr;
	if(buttonHandler_getMode() == SELECT_MODE_MOD)
	{
		paramNr		= pgm_read_word(&modMatrixPages[menu_activePage][activePage].bot1 + activeParameter);
	}
	else
	{
		paramNr		= pgm_read_word(&(*rack_page(menu_activePage, activePage)).bot1 + activeParameter);
	}
    if (lxr_perf_editing() && lxr_perf_edit_value(paramNr) < 0) return;
    if (menu_adjust_matrix_destination(paramNr, inc) >= 0) return;
#if EURORACK_MODULE
    if (paramNr == PAR_NONE) return;
    if (paramNr != PAR_MORPH_KIT_DEST && menu_numericType(rack_display_type(paramNr)))
        inc = menu_dataDelta(inc, paramNr);
    if (menu_adjustSceneParameter(paramNr, inc, -1) >= 0) return;
#endif
    int changed = rack_adjust_techno_parameter(activeParameters, paramNr, inc);
    if (changed >= 0) {
        return;
    }
    if (paramNr == PAR_NONE) return;
	//uint8_t *paramValue = &mainParameters[paramNr];
	uint8_t *paramValue;

	uint8_t value = rack_edit_value(paramNr);
    paramValue = &activeParameters[paramNr];
    if (paramNr == PAR_FX_TYPE || (paramNr >= PAR_RACK_ENGINE && paramNr < END_OF_SOUND_PARAMETERS)) paramValue = &value;

    /* Clamp before narrowing so a fast turn cannot wrap at either end. */
    const unsigned outputs = menu_choice_mask(paramNr);
    const int adjusted = outputs == ~0u ? (int)*paramValue + inc :
                         FxKit_stepChoice(outputs, *paramValue, inc);
    *paramValue = adjusted < 0 ? 0 : adjusted > 255 ? 255 : (uint8_t)adjusted;

	switch(rack_display_type(paramNr) & 0xFF)
	{
	case DTYPE_TARGET_SELECTION_VELO: //rack_display_type(paramNr) & 0x0F
	{
		//**VELO encoder value limit to start and end of range for this voice
		// get voice, and figure valid range, translate to param number before sending
		uint8_t voiceNr=(uint8_t)(paramNr - PAR_VEL_DEST_1);
		if(*paramValue < pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start)) {
			if(inc < 0) // going down, allow 0
				*paramValue=0;
			else // going up fix to start
				*paramValue = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start);
		} else if (*paramValue > pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end)) {
			*paramValue = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end);
		}

		// determine the parameter id to send across
		uint8_t value = (uint8_t)pgm_read_word(&modTargets[*paramValue].param);
		uint8_t upper,lower;
		/*
		 *  upper: rightmost bit is 1 if the parameter we are targeting is in the "above 127" range
		 *         next 6 bits are the voice number (0 to 5) of which voice is being dealt with here
		 *  lower: the (0-127) value representing which parameter is being modulated
		 */
		upper = (uint8_t)( (uint8_t)((value&0x80)>>7) | ((voiceNr&0x3f)<<1) );
		lower = value&0x7f;
		frontPanel_sendData(CC_VELO_TARGET,upper,lower);
		//return;
	}
		break;

	case DTYPE_VOICE_LFO://rack_display_type(paramNr) & 0x0F
	{
		//**LFO - limit voice number to 1-6 range. determine target selection so we can send it with voice #
		if(*paramValue < 1)
			*paramValue = 1;
		else if(*paramValue > 6)
			*paramValue = 6;

		// **LFOTARGFIX - ensure that the lfo mod target is pointing to the same type of modulation
		// on the new voice
		const uint8_t newTargVal=getModTargetIdxFromGapIdx((uint8_t)(*paramValue-1),menu_TargetVoiceGapIndex);
		// update the lfo mod target
		activeParameters[PAR_TARGET_LFO1 + (paramNr - PAR_VOICE_LFO1)] = newTargVal;

		// determine the real param value given the index into modTargets
		uint8_t value =  (uint8_t)pgm_read_word(&modTargets[newTargVal].param);

		/*  upper: rightmost bit is 1 if the parameter we are targeting is in the "above 127" range
		 *         next 6 bits are the voice number (0 to 5) of which voice is being dealt with here
		 *  lower: the (0-127) value representing which parameter is being modulated
		 */
		uint8_t upper,lower;
		upper = (uint8_t)(((value&0x80)>>7) | ((((uint8_t)(paramNr - PAR_VOICE_LFO1))&0x3f)<<1));
		lower = value&0x7f;
		frontPanel_sendData(CC_LFO_TARGET,upper,lower);
		//return;
	}
		break;
	case DTYPE_TARGET_SELECTION_LFO://rack_display_type(paramNr) & 0x0F
	{
		//**LFO - limit encoder start and end to range for the target voice (not the lfo number)
		// this is a value from 1 to 6, so we adjust to be 0 based
		uint8_t voiceNr =  (uint8_t)(activeParameters[PAR_VOICE_LFO1+(paramNr - PAR_TARGET_LFO1)]-1);
		if(*paramValue < pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start)) {
			if(inc < 0) // going down, allow 0
				*paramValue=0;
			else // going up fix to start
				*paramValue = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start);
		} else if (*paramValue > pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end)) {
			*paramValue = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end);
		}

		// **LFOTARGFIX - save the gap index
		menu_TargetVoiceGapIndex = getModTargetGapIndex(*paramValue);

		uint8_t value =  (uint8_t)pgm_read_word(&modTargets[*paramValue].param);
		uint8_t upper,lower;
		upper = (uint8_t)((uint8_t)((value&0x80)>>7) | (((paramNr - PAR_TARGET_LFO1)&0x3f)<<1));
		lower = value&0x7f;
		frontPanel_sendData(CC_LFO_TARGET,upper,lower);
		// fall thru to update display
	}
		break;

/*
	case DTYPE_AUTOM_TARGET: {//rack_display_type(paramNr) & 0x0F
		const uint8_t nmt=getNumModTargets();
		//AUTOM - limit to valid range for encoder
		if(*paramValue >= nmt)
			*paramValue = (uint8_t)(nmt-1);
		break;

	}
*/

	case DTYPE_0B255:
		//if(*paramValue > 255)
		//	*paramValue = 255;
		break;



	case DTYPE_1B16://rack_display_type(paramNr) & 0x0F
		if(*paramValue < 1)
			*paramValue = 1;
		else if(*paramValue > 16)
			*paramValue = 16;
		break;



	case DTYPE_1B64:
		if(*paramValue < 1)
			*paramValue = 1;
		else if(*paramValue > 64)
			*paramValue = 64;
		break;
		break;
	case DTYPE_0B15:
		if(*paramValue>15)
			*paramValue = 15;
		break;
	//case DTYPE_MIX_FM://rack_display_type(paramNr) & 0x0F
	case DTYPE_ON_OFF:
	case DTYPE_0b1:
		if(*paramValue > 1)
			*paramValue = 1;
		break;



	case DTYPE_MENU://rack_display_type(paramNr) & 0x0F
	{
		//get the used menu (upper 4 bit)
		const uint8_t menuId = rack_display_type(paramNr) >> 8;
		//get the number of entries
		uint8_t numEntries = getMaxEntriesForMenu(menuId);
		if(*paramValue >= numEntries)
			*paramValue = (uint8_t)(numEntries-1);

	} // rack_display_type(paramNr) & 0x0F case DTYPE_MENU
		break;

	default://rack_display_type(paramNr) & 0x0F

	case DTYPE_0B100:
		if(*paramValue > 100)
			*paramValue = 100;
		break;

	case DTYPE_PM100:
		if(*paramValue > 200)
			*paramValue = 200;
		break;

	case DTYPE_PM63:
	case DTYPE_0B127:
		if(*paramValue > 127)
			*paramValue = 127;
		break;
	} //rack_display_type(paramNr) & 0x0F


	if (menu_applyRackParameter(paramNr, *paramValue)) return;
	// TODO this will also send MIDI_CC or CC_2 for the above items that have already been sent. is this desired?
	//send parameter change to uart tx
	if(paramNr < 128) // => Sound Parameter
		frontPanel_sendData(MIDI_CC,(uint8_t)paramNr,*paramValue);
	//else if(paramNr > 127 && (paramNr < END_OF_SOUND_PARAMETERS)) // => Sound Parameter above 127
	else if(paramNr > 127 && (paramNr <= 255)) // => Sound Parameter above 127
		frontPanel_sendData(CC_2,(uint8_t)(paramNr-128),*paramValue);
	else if (paramNr>=255 && (paramNr < END_OF_SOUND_PARAMETERS)) // => Sound Parameter above 255
	{
		frontPanel_sendData(CC3,(uint8_t)(paramNr-255),*paramValue);
	}
	else // non sound parameters (ie current step data, etc)
		menu_parseGlobalParam(paramNr,activeParameters[paramNr]);

	//frontPanel_sendData(0xb0,paramNr,*paramValue);
}

//-----------------------------------------------------------------
// given an encoder wheel change, will set the menu item to the correct new one
// or not change it if boundaries are reached
static void menu_moveToMenuItem(int8_t inc)
{

	int8_t activeParameter	= menuIndex & MASK_PARAMETER; // will be 0 to 7
	int8_t activePage		= (int8_t)(menuIndex >> PAGE_SHIFT); // will be 0 to 31

#ifdef FREAKIT_EURO_STANDARD
    /* DATA browses both halves of the selected effect, then its mix/routing.
       Off, Ring and the two-send mixer all contain holes in different slots. */
    if (menu_activePage == FX_MODE_PAGE && !menu_duckPage() && !menu_sendsPage()) {
        const unsigned effect = menu_sendPage(activeSend);
        const int step = inc > 0 ? 1 : -1;
        int pos = (activePage == FX_MIX_PAGE ? 8 : 0) + activeParameter;
        for (pos += step; pos >= 0 && pos < 16; pos += step) {
            unsigned page = pos < 8 ? effect : FX_MIX_PAGE;
            uint8_t label = pgm_read_byte(&fx_page(page)->top1 + (pos % 8));
            if (label != TEXT_EMPTY && label != TEXT_SKIP) {
                menuIndex = (page << PAGE_SHIFT) | (pos % 8);
                break;
            }
        }
        return;
    }
#endif
	uint8_t param;
	uint8_t allowedSkips	=3; //how many skip items do we allow in a row

	// clamp encoder to +/- 1 to make logic simpler
	inc = inc>0?1:-1;

checkvalid:
	DISABLE_CONV_WARNING
	activeParameter+=inc; // set new desired active parameter value
	END_DISABLE_CONV_WARNING
	if(inc > 0) {
		if(activeParameter == 4) { // move to 2nd section of sub-page

		} else if(activeParameter == 8) { // moved past end of 2nd sub-page

			/* The third MIX screen is a virtual page outside menuPages. */
			if (menu_activePage <= VOICE7_PAGE && activePage == MIX_PAGE &&
			    buttonHandler_getMode() != SELECT_MODE_MOD) {
				activePage = MIX_SEND_C_PAGE;
				activeParameter = 0;
			} else if((menu_activePage==MENU_MIDI_PAGE) || (menu_activePage==SEQ_PAGE) || (buttonHandler_getMode() == SELECT_MODE_MOD)){ // in global menu, we can move to next sub-page

				activeParameter=0; // set to par 0 of next sub page
				activePage++; // and change page
				if(activePage >=NUM_SUB_PAGES)
					activePage=0; // wrap around to 1st (would only happen if we fill all 8. unlikely)
			} else
				return; // moved past last param on section 2. not allowed in most modes
		}
	} else { // inc == -1
		if(activeParameter == 3) { // move to first section of sub-page

		} else if(activeParameter==-1) { // if we went past 0
			if (menu_activePage <= VOICE7_PAGE && activePage == MIX_SEND_C_PAGE &&
			    buttonHandler_getMode() != SELECT_MODE_MOD) {
				activePage = MIX_PAGE;
				activeParameter = 7;
			} else if((menu_activePage==MENU_MIDI_PAGE) || (menu_activePage==SEQ_PAGE) || (buttonHandler_getMode() == SELECT_MODE_MOD)){ // in global menu, we can move to previous sub-page

				activeParameter=7; // put us on the last param of the previous sub-page
				activePage--; // and change page
				if(activePage < 0)
				{
					//do not wrap to last page
					activeParameter = 0;
					activePage=0;//NUM_SUB_PAGES-1; //wrap around to last page (would only happen if we fill all 8. unlikely)
				}
			} else
				return; // move past first param on section 1. not allowed in most modes
		}
	}

	// read the new param
	if(buttonHandler_getMode() == SELECT_MODE_MOD)
	{
		param = pgm_read_byte(&modMatrixPages[menu_activePage][activePage].top1 + activeParameter);
	}
	else
	{
		param = pgm_read_byte(&(*rack_page(menu_activePage, activePage)).top1 + activeParameter);
	}
	if(param == TEXT_SKIP ||
        (param == TEXT_EMPTY && menu_activePage <= VOICE7_PAGE &&
        activePage == FILTER_PAGE && activeParameter == 3 && buttonHandler_getMode() != SELECT_MODE_MOD)) {
		if(allowedSkips--) // skip this one and check the next
			goto checkvalid;
		else
			return; // would never happen unless we have > 3 skips in a row
	}

	if(param == TEXT_EMPTY) // disallow the change
		return;

	// set the change
	menuIndex = (uint8_t)( (activePage << PAGE_SHIFT) | activeParameter);

}

//-----------------------------------------------------------------
void menu_setLoadSaveCategory(uint8_t cat)
{
	menu_saveOptions.category = cat;

	switch(menu_saveOptions.category) {
		default:
		case SAVE_TYPE_KIT:
		case LOAD_TYPE_MORPH:
			menu_saveOptions.nameBuffer = KIT_NAMES;
			break;
#if !EURORACK_MODULE
		case SAVE_TYPE_PATTERN:
			menu_saveOptions.nameBuffer = PATTERN_NAMES;
			menu_saveOptions.state = SAVE_STATE_CHANGE_NAME_DIALOG_N;
			break;

		case SAVE_TYPE_SONG:
			menu_saveOptions.nameBuffer = SONG_NAMES;
			break;

		case SAVE_TYPE_PROJECT:
			menu_saveOptions.nameBuffer = PROJECT_NAMES;
			break;
#endif
		case SAVE_TYPE_GLO:
#if !EURORACK_MODULE
		case SAVE_TYPE_ALL:
#endif
			menu_saveOptions.nameBuffer = UNUSED_NAMES;
			break;
		//case SAVE_TYPE_SAMPLES:     toptxt=PSTR("Samples "); break;
		}
}
//-----------------------------------------------------------------
// this is called when we need to reset the load/save page to it's default
// state
void menu_resetSaveParameters()
{

	//globals are autosaved now, samples don't exist no more
/*
	//reset save params
	if(menu_saveOptions.category >= SAVE_TYPE_GLO) // global and samples only have one choice - hit ok.
	{
		// return to the load/save kit page with "type" selected
		menu_saveOptions.state = SAVE_STATE_EDIT_PRESET_NR;
		menu_saveOptions.category = SAVE_TYPE_KIT;
	}
	else
	{
		*/
		// return to the state where preset number is selected
		editModeActive = 1;
		menu_saveOptions.state	= SAVE_STATE_EDIT_PRESET_NR;//SAVE_STATE_EDIT_TYPE;
	//}

	menu_repaintAll();

}
//-----------------------------------------------------------------
// switches us to a different menu sub page. If that page is already active
// and has multiple screens, will toggle to the other screen
// if its the global menu, and there are multiple pages will toggle to the next page
void menu_switchSubPage(uint8_t subPageNr, uint8_t toggle)
{
	//leave edit mode if active
	editModeActive = 0;

	//get current position
	uint8_t activeParameter	= menuIndex & MASK_PARAMETER;
	uint8_t activePage		= (menuIndex&MASK_PAGE)>>PAGE_SHIFT;

    if (toggle && menu_activePage <= VOICE7_PAGE &&
        buttonHandler_getMode() != SELECT_MODE_MOD && subPageNr == MIX_PAGE &&
        activePage == MIX_PAGE && activeParameter >= 4) {
        activePage = MIX_SEND_C_PAGE;
        activeParameter = 0;
    } else if((toggle) && (subPageNr == activePage)) { // toggle only
		// we are toggling to next screen, or back to first
		if(activeParameter < 4) {
			// toggle to next if possible
			if(has2ndPage(activePage))
				activeParameter=4;
			else if((menu_activePage==MENU_MIDI_PAGE) || (menu_activePage==SEQ_PAGE)){ // special case for global - wrap around to first
				activePage=0;
				activeParameter=0;
			}
		} else { // we are on 2nd screen

			if(buttonHandler_getMode() == SELECT_MODE_MOD)
			{
				if(activePage < NUM_SUB_PAGES-1 &&
				   pgm_read_byte(&modMatrixPages[menu_activePage][activePage+1].top1) != TEXT_EMPTY) {
					activePage++;
				} else {
					activePage=0;
				}
			}
			else if((menu_activePage==MENU_MIDI_PAGE) || (menu_activePage==SEQ_PAGE)){
				// in global mode, we move to next page if possible (or wrap to first)
				if(activePage < NUM_SUB_PAGES-1 &&
				   pgm_read_byte(&(*rack_page(menu_activePage, activePage+1)).top1) != TEXT_EMPTY) {
					activePage++;
				} else {
					activePage=0;
				}
			}

			activeParameter=0;
		}
	} else { // move to different sub page

#if MOD_MATRIX_4_PAGE
		if(buttonHandler_getMode() == SELECT_MODE_MOD)
		{
			if(toggle)
			{

				if((activeParameter < 4)  && (has2ndPage(activePage))) {
					activeParameter=4;
				} else {
					activePage=0;
					activeParameter=0;
				}
			}
		}
		else
#endif
		{
		// we are moving to a different (specific) subpage
		activePage=subPageNr;
		if(activeParameter > 3 && has2ndPage(activePage))
			activeParameter = 4;
		else
			activeParameter = 0;
		}
	}

	menuIndex = (uint8_t)( (activePage << PAGE_SHIFT) | activeParameter);
}

//-----------------------------------------------------------------
void menu_resetActiveParameter()
{
	uint8_t activePage		= (menuIndex&MASK_PAGE)>>PAGE_SHIFT;
	if(!has2ndPage(activePage))
	{
		DISABLE_CONV_WARNING
		menuIndex &= ~MASK_PARAMETER;
		END_DISABLE_CONV_WARNING
	}		
};
//-----------------------------------------------------------------
uint8_t menu_getSubPage()
{
	const uint8_t page = (menuIndex & MASK_PAGE) >> PAGE_SHIFT;
    return menu_activePage <= VOICE7_PAGE && page == MIX_SEND_C_PAGE ? MIX_PAGE : page;
};
//-----------------------------------------------------------------
#if EURORACK_MODULE
static uint8_t menu_sendPage(unsigned bus)
{
    static const uint8_t pages[] = {0, FX_B_PAGE, FX_C_PAGE};
    return pages[bus];
}

static void menu_setFxPage(uint8_t page, uint8_t item)
{
    menu_activePage = FX_MODE_PAGE;
    menuIndex = (uint8_t)((page << PAGE_SHIFT) | item);
    editModeActive = 0;
    menu_repaintAll();
}

unsigned menu_activeSend(void)
{
    return activeSend;
}

void menu_selectSend(unsigned bus)
{
#ifdef FREAKIT_SAFE
    if (bus >= 2 || (FREAKIT_SAFE == 1 && bus == 1 && rack_engine(activeParameters, 2) == 2)) bus = 0;
#endif
    if (bus >= 3) return;
    activeSend = (uint8_t)bus;
    menu_setFxPage(menu_sendPage(bus), 0);
}

void menu_selectDuck(void)
{
    menu_setFxPage(FX_DUCK_PAGE, 0);
}

uint8_t menu_fxSelectButton(void)
{
    return menu_duckPage() ? MENU_DUCK_BUTTON : activeSend + 1;
}

void menu_switchSendMix(void)
{
    if (menu_activePage == FX_MODE_PAGE && menu_getSubPage() == FX_MIX_PAGE) {
        if ((menuIndex & MASK_PARAMETER) < 4) menu_setFxPage(FX_MIX_PAGE, 4);
        else menu_setFxPage(FX_SENDS_PAGE, rack_safe_profile() ? 3 : 0);
    } else menu_setFxPage(FX_MIX_PAGE, 0);
}
#endif

void menu_switchPage(uint8_t pageNr)
{
	//autosave config page settings
	/*
	if(menu_activePage == MENU_MIDI_PAGE)
	{
		if(pageNr != MENU_MIDI_PAGE)
		{
			preset_saveGlobals();
		}
	}
	*/

	//clear all sequencer buttons
#if !EURORACK_MODULE
	led_clearSequencerLeds();
#endif

	switch(pageNr) {
#if EURORACK_MODULE
    case SCENE_FILE_PAGE:
        menu_activePage = SCENE_FILE_PAGE;
        menuIndex = 0;
        editModeActive = 0;
        menu_repaintAll();
        return;
#endif
	case MENU_MIDI_PAGE:
		{ // global settings page
			uint8_t toggle = (menu_activePage == MENU_MIDI_PAGE);
#if EURORACK_MODULE
            perf_config_view = toggle && !perf_config_view;
            perf_config_item = 0;
#if LXR_CPU_PROFILE
            infoPage = 0;
#endif
            toggle = 0;
#endif
			menu_activePage=MENU_MIDI_PAGE;
			// leave edit mode if active
			editModeActive = 0;

			// **GMENU TODO do we need to clear any leds?
			if (toggle) // if we are on the settings page already, toggle between all pages
			{
				menu_switchSubPage(menu_getSubPage(),1);
			}
			else
			{
				//if we enter the cfg menu from somewhere else, start on page 0
				menu_switchSubPage(0,0);
			}
		}

		break;

	case FX_MODE_PAGE: {
#if EURORACK_MODULE
        if (menu_duckPage()) {
            menu_setFxPage(FX_DUCK_PAGE, menu_duckBpmPage() ? 0 : 6);
            return;
        }
        const uint8_t page = menu_sendPage(activeSend);
        if (menu_activePage != FX_MODE_PAGE || menu_getSubPage() != page) {
            menu_selectSend(activeSend);
        } else {
            const int first = (menuIndex & MASK_PARAMETER) < 4;
            if (first && has2ndPage(page)) menu_setFxPage(page, 4);
            else menu_setFxPage(page, 0);
        }
        return;
#else
		unsigned page = fx_page_type(0), item = 0;
		if (menu_activePage == FX_MODE_PAGE) {
			const unsigned previous = menu_getSubPage();
			const int first = (menuIndex & MASK_PARAMETER) < 4;
			if (previous == FX_MIX_PAGE) {
                if (first) { page = FX_MIX_PAGE; item = 4; }
                else page = FX_B_PAGE;
            }
			else if (first && has2ndPage(previous)) { page = previous; item = 4; }
#ifdef FREAKIT_SAFE
			else if (previous == FX_B_PAGE) page = FX_MIX_PAGE;
#else
			else if (previous == FX_B_PAGE) page = FX_C_PAGE;
#endif
			else if (previous != FX_C_PAGE) page = FX_MIX_PAGE;
		}
		menu_activePage = FX_MODE_PAGE;
		menuIndex = (page << PAGE_SHIFT) | item;
		editModeActive = 0;
		break;
#endif
	}
#if !EURORACK_MODULE
	case SONG_MODE_PAGE:
		editModeActive = 0;
		menu_activePage=SONG_MODE_PAGE;
		led_initPatternSelectLeds(); //to show proper menu bank bar buttons
		break;

	case PATTERN_LOAD_PAGE:
	{
		// leave edit mode if active
		editModeActive = 0;
		menu_activePage=PATTERN_LOAD_PAGE;
		led_initPatternSelectLeds();

	}
	break;

	case PATTERN_SAVE_PAGE:
	{

		// leave edit mode if active
		editModeActive = 0;
		menu_activePage=PATTERN_SAVE_PAGE;
		led_initPatternSelectLeds();

	}
	break;

	case EUKLID_PAGE:
	{
		uint8_t toggle = (menu_activePage == EUKLID_PAGE);
		menu_activePage=EUKLID_PAGE;
		// leave edit mode if active
		editModeActive = 0;

		// **GMENU TODO do we need to clear any leds?
		if (toggle) // if we are on the settings page already, toggle between all pages
			menu_switchSubPage(menu_getSubPage(), 1);
		else menu_switchSubPage(0,0);

		led_updateSeqLeds();
	}
		break;
#endif
	case PERF_PAGE:
	{
#if EURORACK_MODULE
        if (menu_activePage == PERF_PAGE && perf_fx_view) {
            menu_toggleMasterFx();
            return;
        }
        perf_fx_view = 0;
        perf_scene_view = menu_activePage != PERF_PAGE || !perf_scene_view;
        menu_activePage = PERF_PAGE;
        menuIndex = 0;
        editModeActive = 0;
        break;
#else
		uint8_t toggle = (menu_activePage == PERF_PAGE);

		// **GMENU TODO do we need to clear any leds?
		if (toggle) // if we are on the settings page already, toggle between all pages
		{
			menu_switchSubPage(menu_getSubPage(),1);
		}
		else menu_switchSubPage(0,0);
#endif
	}

	case MENU_LAST_STEP_PAGE:
	case PATTERN_SETTINGS_PAGE:
	case SEQ_PAGE:

		menu_activePage = pageNr;
		//leave edit mode if active
		editModeActive = 0;
		break;


	case SAVE_PAGE:
		{

			//re-init the save page variables
			menu_resetSaveParameters();

			if((menu_activePage != LOAD_PAGE) && (menu_activePage != SAVE_PAGE))
			{
				//when coming from another page, do a complete reset and show the sound select page
				menu_resetSaveParameters();
				//menu_saveOptions.what	= SAVE_TYPE_SOUND;
			}

			menu_activePage = SAVE_PAGE;

			// load the name of the current preset
			copyNameToEditBuffer(menu_selectedPresetNr[menu_saveOptions.category],menu_saveOptions.nameBuffer );
			//preset_loadName(menu_currentPresetNr[menu_saveOptions.category], menu_saveOptions.nameBuffer, menu_saveOptions.category);
		}
		break;
	case LOAD_PAGE:
		{
			//re-init the save page variables
			menu_resetSaveParameters();

			if((menu_activePage != LOAD_PAGE) && (menu_activePage != SAVE_PAGE))
			{
				//when coming from another page, do a complete reset and show the sound select page
				menu_resetSaveParameters();
				//menu_saveOptions.what	= SAVE_TYPE_SOUND;
			}

			menu_activePage = LOAD_PAGE;
			// load the name of the current preset from disk
			copyNameToEditBuffer(menu_selectedPresetNr[menu_saveOptions.category],menu_saveOptions.nameBuffer );
			//preset_loadName(menu_currentPresetNr[menu_saveOptions.category], menu_saveOptions.nameBuffer, menu_saveOptions.category);
		}
		break;

	default: //voice pages etc
    {
#if EURORACK_MODULE
        if (menu_duckPage() || menu_sendsPage()) menuIndex = 0;
#endif
        menu_activePage = pageNr;
		if(pageNr<7) {
			menu_setActiveVoice(pageNr);
		}
		//leave edit mode if active
		editModeActive = 0;

		//query current sequencer step states and light up the corresponding leds
#if 0
		uint8_t trackNr = menu_getActiveVoice(); //max 6 => 0x6 = 0b110
		uint8_t patternNr = menu_shownPattern; //max 7 => 0x07 = 0b111
		uint8_t value = (uint8_t)((trackNr<<4) | (patternNr&0x7));
		frontPanel_sendData(LED_CC,LED_QUERY_SEQ_TRACK,value);
#else

#if !EURORACK_MODULE
		led_updateSeqLeds();
#endif
#endif
		}
		break;
	}		


	//re initialize the voice LEDs
	if(pageNr==PERF_PAGE)
	{
		//light up mute leds
	//	buttonHandler_showMuteLEDs();
	} else
	{

		//led_setActiveVoiceLeds((uint8_t)(1<<(menu_getActiveVoice())));
		//menu_muteModeActive = 0;
	}

	//go to 1st parameter on sub page
	menu_resetActiveParameter();

	//force complete repaint
	menu_repaintAll();
};
//-----------------------------------------------------------------
void menu_sendAllGlobals()
{
	uint16_t i;
	for(i=PAR_BEGINNING_OF_GLOBALS;(i<NUM_PARAMS);i++)
	{
		menu_parseGlobalParam(i,activeParameters[i]);
	}
};
//-----------------------------------------------------------------
// This is used to send a global (non voice specific) parameter to the back.
// This includes values for the currently active step in the sequencer
void menu_parseGlobalParam(uint16_t paramNr, uint8_t value)
{
	switch(paramNr)
	{

	// midi mode is not used anymore
	//case PAR_MIDI_MODE:
	//	frontPanel_sendData(SEQ_CC,SEQ_MIDI_MODE,parameter_values[PAR_MIDI_MODE]);
	//	break;

	case PAR_MORPH_TARGET:
		preset_morph(preset_morphValue, 1);
		break;

	case PAR_MIDI_CHAN_7:
		paramNr -= 5; //because they are not after one another in the param list
	case PAR_MIDI_CHAN_1:
	case PAR_MIDI_CHAN_2:
	case PAR_MIDI_CHAN_3:
	case PAR_MIDI_CHAN_4:
	case PAR_MIDI_CHAN_5:
	case PAR_MIDI_CHAN_6:
	case PAR_MIDI_CHAN_GLOBAL:
	{
		uint8_t voice;
		uint8_t channel = (uint8_t)(value-1);
		if(paramNr==PAR_MIDI_CHAN_GLOBAL)
			voice= 7; // will be 7 for global channel
		else
			voice=(uint8_t)(paramNr - PAR_MIDI_CHAN_1); // will be 0-6 for voice channels
		frontPanel_sendData(SEQ_CC,SEQ_MIDI_CHAN,(uint8_t)((voice<<4) | channel ));
	}
	break;


	case UNUSED_PAR_GLO_SAT:

		break;

	case PAR_POS_Y:
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,menu_getActiveVoice());
		frontPanel_sendData(SEQ_CC,SEQ_POSY,value);
		break;

	case PAR_FLUX:
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,menu_getActiveVoice());
		frontPanel_sendData(SEQ_CC,SEQ_FLUX,value);
		break;

	case PAR_SOM_FREQ:
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,menu_getActiveVoice());
		frontPanel_sendData(SEQ_CC,SEQ_SOM_FREQ,value);
		break;

	case PAR_TRACK_LENGTH:
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,menu_getActiveVoice());
		frontPanel_sendData(SEQ_CC,SEQ_TRACK_LENGTH,value);
		break;

	case PAR_SHUFFLE:
		frontPanel_sendData(SEQ_CC,SEQ_SHUFFLE,value);
		break;

	case PAR_AUTOM_TRACK:
		frontPanel_sendData(SEQ_CC,SEQ_SET_AUTOM_TRACK,value);
		break;

	case PAR_P1_DEST:
	case PAR_P2_DEST:
	{ //step range 0-127 value range 0-255!
		//**AUTOM - translate back into a parameter when sending value to cortex
		uint8_t tmp=(uint8_t)pgm_read_word(&modTargets[value].param);
		frontPanel_sendData(SEQ_CC, SEQ_SELECT_ACTIVE_STEP,activeParameters[PAR_ACTIVE_STEP]);
		frontPanel_sendData((uint8_t)
				(paramNr==PAR_P1_DEST ? SET_P1_DEST : SET_P2_DEST),tmp>>7,tmp&0x7f);
		break;
	}

	case PAR_P1_VAL:
		frontPanel_sendData(SET_P1_VAL,activeParameters[PAR_ACTIVE_STEP],value);
		break;

	case PAR_P2_VAL:
		frontPanel_sendData(SET_P2_VAL,activeParameters[PAR_ACTIVE_STEP],value);
		break;
/*
	case PAR_QUANTISATION:
		frontPanel_sendData(SEQ_CC,SEQ_SET_QUANT,value);
		break;
		*/

	case PAR_SCREENSAVER_ON_OFF:

		break;

	case PAR_BPM:
		frontPanel_sendData(SET_BPM,value&0x7f,(value>>7)&0x7f);
		break;
	case PAR_MORPH:
	{
		//value += (value==127)*1;
		preset_morph(value, 1);
	}
	break;

	case PAR_CV_SAVE:

		break;


	case PAR_VOICE_DECIMATION1:
	case PAR_VOICE_DECIMATION2:
	case PAR_VOICE_DECIMATION3:
	case PAR_VOICE_DECIMATION4:
	case PAR_VOICE_DECIMATION5:
	case PAR_VOICE_DECIMATION6:
	case PAR_VOICE_DECIMATION_ALL:
		//select the track nr
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,((uint8_t)(paramNr-PAR_VOICE_DECIMATION1)));
		//send the new output channel
		frontPanel_sendData(VOICE_CC,VOICE_DECIMATION,value);
		break;

		/*
		case PAR_AUDIO_OUT1:
		case PAR_AUDIO_OUT2:
		case PAR_AUDIO_OUT3:
		case PAR_AUDIO_OUT4:
		case PAR_AUDIO_OUT5:
		case PAR_AUDIO_OUT6:
		//select the track nr
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,paramNr-PAR_AUDIO_OUT1);
		//send the new output channel
		frontPanel_sendData(VOICE_CC,VOICE_AUDIO_OUT,value);
		break;
		 */

	case PAR_ROLL:
	{
		/*roll rates
			0 - one shot immediate trigger
			1 - 1/1
			2 - 1/2
			3 - 1/3
			4 - 1/4
			5 - 1/6
			6 - 1/8
			7 - 1/12
			8 - 1/16
			9 - 1/24
			10 - 1/32
			11 - 1/48
			12 - 1/64
			13 - 1/96
			14 - 1/128
		 */
		frontPanel_sendData(SEQ_CC,SEQ_ROLL_RATE,value);
	}
	break;



#if !EURORACK_MODULE
	case PAR_EUKLID_LENGTH: {
		// set the length of the currently active track
		uint8_t length = (uint8_t)(value-1);
		uint8_t pattern = menu_shownPattern;
	//	uint8_t msg = (uint8_t)((pattern&0x7) | (length<<3));
		//select the track nr
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,menu_getActiveVoice());
	//	frontPanel_sendData(SEQ_CC,SEQ_EUKLID_LENGTH,msg);

		//uint8_t length 	= cortex_midiMsg.data2 >> 3;
		//length += 1;
		euklid_setLength(menu_getActiveVoice(), length+1);


		uint8_t steps = (uint8_t)(activeParameters[PAR_EUKLID_STEPS]); // max 16
		//uint8_t pattern = menu_shownPattern; //max 7
		//msg = (uint8_t)((pattern&0x7) | (steps<<3));
		//frontPanel_sendData(SEQ_CC,SEQ_EUKLID_STEPS,msg);

		euklid_setSteps(menu_getActiveVoice(),steps,pattern);
		led_updateSeqLeds();
	}
	break;

	case PAR_EUKLID_STEPS:	{
		uint8_t steps =(uint8_t)( value);
		uint8_t pattern = menu_shownPattern;
		//uint8_t msg =(uint8_t)( (pattern&0x7) | (steps<<3));

		//select the track nr
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,menu_getActiveVoice());


		//activeParameters[PAR_EUKLID_STEPS] = frontParser_midiMsg.data2;
		//							menu_repaint();
		//frontPanel_sendData(SEQ_CC,SEQ_EUKLID_STEPS,msg);
		euklid_setSteps(menu_getActiveVoice(),steps,pattern);
		led_updateSeqLeds();
	}
	break;
	case PAR_EUKLID_ROTATION:	{
		uint8_t rotation =(uint8_t)(value);
		uint8_t pattern = menu_shownPattern;
		//uint8_t msg =(uint8_t)( (pattern&0x7) | (rotation<<3));

		//select the track nr
		frontPanel_sendData(SEQ_CC,SEQ_SET_ACTIVE_TRACK,menu_getActiveVoice());

		//frontPanel_sendData(SEQ_CC,SEQ_EUKLID_ROTATION,msg);
		euklid_setRotation(menu_getActiveVoice(),rotation,pattern);
		//frontParser_updateTrackLeds(frontParser_activeTrack, pattern);
		led_updateSeqLeds();
	}
	break;
#endif
/*
	case PAR_PATTERN_BEAT:
		frontPanel_sendData(SEQ_CC,SEQ_SET_PAT_BEAT,value);
		break;

	case PAR_PATTERN_NEXT:
		frontPanel_sendData(SEQ_CC,SEQ_SET_PAT_NEXT,value);
		break;
*/


	case PAR_ACTIVE_STEP:
		frontPanel_sendData(SEQ_CC,SEQ_REQUEST_STEP_PARAMS,value);
		break;

	case PAR_STEP_PROB:
		frontPanel_sendData(SEQ_CC,SEQ_PROB,value);
		break;

	case PAR_STEP_NOTE:
		frontPanel_sendData(SEQ_CC,SEQ_NOTE,value);
		break;

	case PAR_STEP_FLAM:
		frontPanel_sendData(SEQ_CC,SEQ_FLAM,value);
		break;

	case PAR_STEP_SHIFT:
		frontPanel_sendData(SEQ_CC,SEQ_SHIFT,value);
		break;

	case PAR_STEP_VOLUME:
		frontPanel_sendData(SEQ_CC,SEQ_VOLUME,value);
		break;
	case PAR_MIDI_ROUTING:
		frontPanel_sendData(SEQ_CC, SEQ_MIDI_ROUTING, value);
		break;
	case PAR_MIDI_FILT_TX:
		frontPanel_sendData(SEQ_CC, SEQ_MIDI_FILT_TX, value);
		break;
	case PAR_MIDI_FILT_RX:
		frontPanel_sendData(SEQ_CC, SEQ_MIDI_FILT_RX, value);
		break;
	case PAR_PRESCALER_CLOCK_IN:
			frontPanel_sendData(SEQ_CC, SEQ_TRIGGER_IN_PPQ, value);
			break;
	case PAR_PRESCALER_CLOCK_OUT1:
			frontPanel_sendData(SEQ_CC, SEQ_TRIGGER_OUT1_PPQ, value);
			break;
	case PAR_PRESCALER_CLOCK_OUT2:
			frontPanel_sendData(SEQ_CC, SEQ_TRIGGER_OUT2_PPQ, value);
			break;
	case PAR_TRIG_GATE_MODE:
			frontPanel_sendData(SEQ_CC, SEQ_TRIGGER_GATE_MODE, value);
			break;
	case PAR_BAR_RESET_MODE:
		frontPanel_sendData(SEQ_CC, SEQ_BAR_RESET_MODE, value);
		break;

	}
}
//-----------------------------------------------------------------
#if !EURORACK_MODULE
static void menu_processSpecialCaseValues(uint16_t paramNr/*, const uint8_t *value*/)
{
	//To see the generated pattern we have to update the step view
	if( (paramNr == PAR_EUKLID_LENGTH) || (paramNr == PAR_EUKLID_STEPS) || (paramNr == PAR_EUKLID_ROTATION) )
	{
		//query current sequencer step states and light up the corresponding leds 
		//frontPanel_sendData(LED_CC,LED_QUERY_SEQ_TRACK,menu_activePage);
		led_clearSequencerLeds();
	}
}
#endif
//-----------------------------------------------------------------
static uint8_t limitPotValue(int16_t diff, uint16_t paramNr, uint8_t originalValue)
{
    const int adjusted = originalValue + diff;
    uint8_t newValue = adjusted < 0 ? 0 : adjusted > 255 ? 255 : (uint8_t)adjusted;

	//limit to range

	switch(rack_display_type(paramNr) & 0xFF)
	{
	case DTYPE_TARGET_SELECTION_CV:
	case DTYPE_TARGET_SELECTION_VELO:
	case DTYPE_TARGET_SELECTION_LFO: {


#if 0
		//**VELO **LFO limit range to start and end for the applicable voice, but allow a setting of 0 (for off)
		uint8_t voiceNr=0;
		uint8_t s, e, rng;
		if(paramNr >= PAR_VEL_DEST_1 && paramNr <= PAR_VEL_DEST_6 )
			voiceNr=(uint8_t)(paramNr-PAR_VEL_DEST_1);
		else if(paramNr >= PAR_TARGET_LFO1 && paramNr <= PAR_TARGET_LFO6) {
			// this is the voice being targeted, not the lfo number
			voiceNr=(uint8_t)(mainParameters[PAR_VOICE_LFO1+(paramNr - PAR_TARGET_LFO1)]-1);
		}
		s=pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start);
		e=pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end);
		// start will be a non-zero value. We need to allow setting a value of 0 (off) or
		// something within the start to end range.
		rng=(uint8_t)(frac * ((e-s)+1)); // where in the range we are
		if(!rng)
			return 0; // set to off
		else
			return (uint8_t)((s-1)+rng); // set to an offset beginning at start of range

#else
#pragma message "noch machen!"
#endif
	}
		break;
/*
	case DTYPE_AUTOM_TARGET:
		//AUTOM - scale to our range for pot value
		if(newValue >= (getNumModTargets()-1)) newValue =  (getNumModTargets()-1);
		//return (uint8_t)((getNumModTargets()-1) * frac);
*/

	case DTYPE_0B255:
		//return value;
		break;
	case DTYPE_VOICE_LFO:
		// the LFO target voice number is stored and displayed as 1 based
		if(newValue > 6) newValue = 6;
		else if(newValue < 1) newValue = 1;
		//return (uint8_t)(1 + 5*frac);
		break;
	case DTYPE_1B16:
		if(newValue > 16) newValue = 16;
		else if(newValue < 1) newValue = 1;
		break;
	case DTYPE_1B64:
		if(newValue > 64) newValue = 64;
		else if(newValue < 1) newValue = 1;
		break;
	case DTYPE_0B15:
		if(newValue > 15) newValue = 15;
		//return (uint8_t)(15*frac);
		break;
		// These are 0 or 1
	//case DTYPE_MIX_FM:
	case DTYPE_ON_OFF:
	case DTYPE_0b1:
		if(newValue > 1) newValue = 1;
		//return frac>0.5f;
		break;
	case DTYPE_MENU:
	{
		//get the used menu (upper 4 bit)
		const uint8_t menuId = rack_display_type(paramNr) >> 8;
		//get the number of entries
		uint8_t numEntries=getMaxEntriesForMenu(menuId);
		//return (uint8_t)(frac * (numEntries-1));
		if(newValue > (numEntries-1)) newValue = (numEntries-1);
	}

		break;

	case DTYPE_PM100:
		if(newValue > 200) newValue = 200;
		break;

	case DTYPE_0B100:
		if(newValue > 100) newValue = 100;
		break;
	// These ones are all in the 0-127 range
	case DTYPE_PM63:
	case DTYPE_NOTE_NAME:
	case DTYPE_0B127:
	default:
		if(newValue > 127) newValue = 127;
		//return (uint8_t)(127*frac);
		break;
	}
	return newValue;
}
//-----------------------------------------------------------------
#if 0
//used in normal pot model, can probably be removed
static uint8_t getDtypeValue(uint8_t value, uint16_t paramNr)
{
	const float frac = (value/255.f); // yield a fraction from 0 to 1

	switch(rack_display_type(paramNr) & 0xFF)
	{
	case DTYPE_TARGET_SELECTION_VELO:
	case DTYPE_TARGET_SELECTION_LFO: {
		//**VELO **LFO limit range to start and end for the applicable voice, but allow a setting of 0 (for off)
		uint8_t voiceNr=0;
		uint8_t s, e, rng;
		if(paramNr >= PAR_VEL_DEST_1 && paramNr <= PAR_VEL_DEST_6 )
			voiceNr=(uint8_t)(paramNr-PAR_VEL_DEST_1);
		else if(paramNr >= PAR_TARGET_LFO1 && paramNr <= PAR_TARGET_LFO6) {
			// this is the voice being targeted, not the lfo number
			voiceNr=(uint8_t)(mainParameters[PAR_VOICE_LFO1+(paramNr - PAR_TARGET_LFO1)]-1);
		}
		s=pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start);
		e=pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end);
		// start will be a non-zero value. We need to allow setting a value of 0 (off) or
		// something within the start to end range.
		rng=(uint8_t)(frac * ((e-s)+1)); // where in the range we are
		if(!rng)
			return 0; // set to off
		else
			return (uint8_t)((s-1)+rng); // set to an offset beginning at start of range
		}
		break;

	case DTYPE_AUTOM_TARGET:
		//**AUTOM - scale to our range for pot value
		return (uint8_t)((getNumModTargets()-1) * frac);
	case DTYPE_0B255:
		return value;
		break;
	case DTYPE_VOICE_LFO:
		// the LFO target voice number is stored and displayed as 1 based
		return (uint8_t)(1 + 5*frac);
		break;
	case DTYPE_1B16:
		return (uint8_t)(1 + 15*frac);
		break;
	case DTYPE_0B15:
		return (uint8_t)(15*frac);
		break;
		// These are 0 or 1
	case DTYPE_MIX_FM:
	case DTYPE_ON_OFF:
	case DTYPE_0b1:
		return frac>0.5f;
		break;
	case DTYPE_MENU:
	{
		//get the used menu (upper 4 bit)
		const uint8_t menuId = rack_display_type(paramNr) >> 8;
		//get the number of entries
		uint8_t numEntries=getMaxEntriesForMenu(menuId);
		return (uint8_t)(frac * (numEntries-1));
	}

		break;
	// These ones are all in the 0-127 range
	case DTYPE_PM63:
	case DTYPE_NOTE_NAME:
	case DTYPE_0B127:
	default:
		return (uint8_t)(127*frac);
		break;
	}	
	return 0;
}
#endif
//-----------------------------------------------------------------
uint8_t menu_getDisplayParameterType(uint8_t pos)
{
#if EURORACK_MODULE
    if (randomizerPage) return DTYPE_0B100;
    if (lxr_component_browser_active()) return DTYPE_0B127;
    if (menu_sendsPage()) return pos == 3 ? DTYPE_0B127 : DTYPE_0B100;
    if (menu_duckPage()) return DTYPE_0B100;
    if (menu_activePage == PERF_PAGE && perf_fx_view)
        return master_fx_slot < MASTER_COLUMNS && pos < MASTER_COLUMNS &&
            lxr_master_fx_bipolar(MasterFxKit_type(activeParameters, MasterFxKit_panel_slot(activeParameters, pos)))
            ? DTYPE_PM100 : DTYPE_0B100;
    if (menu_activePage == SCENE_FILE_PAGE || (menu_activePage == PERF_PAGE && perf_scene_view) ||
        (menu_activePage == MENU_MIDI_PAGE && perf_config_view))
        return DTYPE_0B100;
#endif
	const uint8_t activePage		= (menuIndex&MASK_PAGE)>>PAGE_SHIFT;
	const uint8_t activeParameter	= menuIndex & MASK_PARAMETER;
	const uint8_t isOn2ndPage		= ( activeParameter > 3) * 4;

	uint16_t paramNr;
	if(buttonHandler_getMode() == SELECT_MODE_MOD)
	{
		paramNr				= pgm_read_word(&modMatrixPages[menu_activePage][activePage].bot1 +	pos + isOn2ndPage);
	}
	else
	{
		paramNr				= pgm_read_word(&(*rack_page(menu_activePage, activePage)).bot1 +	pos + isOn2ndPage);
	}


	return rack_display_type(paramNr) & 0xFF;
}
//-----------------------------------------------------------------
static int menu_knobDefault(unsigned id)
{
    if (id >= PAR_RACK_ENGINE && id < PAR_RACK_ENGINE + 6) return id - PAR_RACK_ENGINE;
    if (duck_depth_parameter(id)) return 0;
    if (id < END_OF_SOUND_PARAMETERS) return rack_parameter_default(activeParameters, id);
    if (id == PAR_MORPH) return 0;
    if (id < PAR_BEGINNING_OF_GLOBALS || id >= NUM_PARAMS) return -1;
    if (id >= PAR_MIDI_NOTE1 && id <= PAR_MIDI_NOTE7) return 48;
    if (id == PAR_MIDI_CHAN_7 || (id >= PAR_MIDI_CHAN_1 && id <= PAR_MIDI_CHAN_6)) return 1;
    switch (id) {
        case PAR_BPM: return 120;
        case PAR_MIDI_FILT_TX: case PAR_MIDI_FILT_RX: return 15;
        case PAR_SCREENSAVER_ON_OFF: case PAR_BAR_RESET_MODE: case PAR_PATTERN_MODE: return 1;
        default: return 0;
    }
}

#if EURORACK_MODULE
static int menu_adjustSceneParameter(uint16_t id, int16_t diff, int factory)
{
    const int bus = FxKit_delayBus(activeParameters, id);
    if (bus >= 0) {
        if (!diff && factory < 0) return 0;
        const int time = rack_edit_value(id), range = rack_edit_value(id + 1);
        const int targetTime = lxr_perf_edit_value(id) >= 0;
        const int targetRange = lxr_perf_edit_value(id+1) >= 0;
        const int mode = rack_edit_value(FxKit_busId(bus, PAR_FX_DELAY_TYPE));
        const int position = Delay_panelPosition(mode, time, range);
        int next = position + diff;
        if (next < 0) next = 0;
        if (next > 127) next = 127;
        if (lxr_perf_editing()) {
            const LxrScene *draft = lxr_perf_draft();
            const unsigned needed = !lxr_scene_find(draft, id) + !lxr_scene_find(draft, id+1);
            if (draft->count + needed > LXR_SCENE_MAX_ENTRIES) return 0;
        }
        int changed = 0;
        for (unsigned field = id; field <= id + 1; ++field) {
            const int before = field == id ? time : range;
            /* A legacy scene may own only one byte. Never overwrite its kit counterpart. */
            if (targetTime != targetRange && (field == id ? !targetTime : !targetRange)) continue;
            const int raw = factory >= 0 ? FxKit_algorithmDefault(activeParameters, field) :
                targetTime == targetRange ? next : before + diff;
            const uint8_t value = raw < 0 ? 0 : raw > 127 ? 127 : raw;
            if (before == value) continue;
            if (targetTime || targetRange) {
                changed |= lxr_perf_override_parameter(field, value) > 0;
            } else {
                if (bus) FxKit_set(activeParameters, field, value);
                else {
                    activeParameters[field] = value;
                    frontPanel_sendData(CC_2, (uint8_t)(field - 128), value);
                }
                changed = 1;
            }
        }
        return changed;
    }
    const int previous = lxr_perf_edit_value(id);
    if (previous < 0) return -1;
    if (!diff && factory < 0) return 0;
    const int index = rack_techno_index(id);
    int value = factory >= 0 ? factory : previous + diff;
    if (index >= 0) {
        const TechnoKickControl *control = techno_kick_control(index);
        if (value < control->minimum) value = control->minimum;
        if (value > control->maximum) value = control->maximum;
    } else if (factory < 0) {
        value = limitPotValue(diff, id, (uint8_t)previous);
    }
    return lxr_perf_override_parameter(id, (uint8_t)value);
}
#endif

uint8_t menu_parseKnobValue(uint8_t potNr, int16_t diff)
{
	screensaver_touch();
    int reset = 0;
#if !EURORACK_MODULE
    const int parameterDetail = 0;
#else
    reset = diff && buttonHandler_getShiftButton() && menu_activePage != SAVE_PAGE && menu_activePage != LOAD_PAGE;
    if (av_sample_browser_active()) return 0;
    if (lxr_component_browser_active()) return lxr_component_browser_name_knob(potNr, diff);
    if (randomizerPage) return menu_adjustRandomizer(potNr, diff, reset);
    if (lxr_random_device_busy()) return 0;
    // Pot movement must not dismiss a detail or change a hidden field.
    const int parameterDetail = editModeActive && (menu_activePage <= VOICE7_PAGE ||
        menu_activePage == FX_MODE_PAGE);
    if (parameterDetail && potNr != (menuIndex & 3u)) return 0;
    if (menu_sendsPage()) return menu_adjustSend(potNr, diff, reset);
    if (menu_duckPage()) return menu_adjustDuck(potNr, diff, reset);
    if (menu_activePage == PERF_PAGE && perf_fx_view)
        return menu_adjustMasterFx(potNr, diff, reset);
    if (menu_activePage == PERF_PAGE && perf_scene_view)
        return potNr == 0 && menu_adjustSceneAmount(reset ? -LXR_SCENE_FULL : diff);
    if (menu_activePage == SCENE_FILE_PAGE || (menu_activePage == MENU_MIDI_PAGE && perf_config_view))
        return 0;
#endif

	const uint8_t activePage		= (menuIndex&MASK_PAGE)>>PAGE_SHIFT;
	const uint8_t activeParameter	= menuIndex & MASK_PARAMETER;
	const uint8_t isOn2ndPage		= ( activeParameter > 3) * 4;

	uint16_t paramNr;
	if(buttonHandler_getMode() == SELECT_MODE_MOD)
	{
		paramNr				= pgm_read_word(&modMatrixPages[menu_activePage][activePage].bot1 +	potNr + isOn2ndPage);
	}
	else
	{
		paramNr				= pgm_read_word(&(*rack_page(menu_activePage, activePage)).bot1 +	potNr + isOn2ndPage);
	}


    if (paramNr == PAR_NONE) return 0;
    if (lxr_perf_editing() && lxr_perf_edit_value(paramNr) < 0) return 0;
    const int factory = reset ? menu_knobDefault(paramNr) : -1;
    if (reset && factory < 0) return 0;
    const int matrixSlot = matrix_destination_slot(paramNr);
    if (reset && matrixSlot >= 0) {
        if (Matrix_code(activeParameters, matrixSlot) == (unsigned)factory) return 0;
        Matrix_set(activeParameters, matrixSlot, factory);
        if (!parameterDetail) editModeActive = 0;
        menu_repaintAll();
        return 1;
    }
    const int routed = menu_adjust_matrix_destination(paramNr, diff);
    if (routed >= 0) {
        if (routed && editModeActive) {
            if (!parameterDetail) editModeActive = 0;
            menu_repaintAll();
        }
        return routed;
    }
#if EURORACK_MODULE
    const int sceneEdit = menu_adjustSceneParameter(paramNr, diff, factory);
    if (sceneEdit >= 0) {
        if (sceneEdit && editModeActive && !parameterDetail) {
            editModeActive = 0;
            menu_repaintAll();
        }
        return (uint8_t)sceneEdit;
    }
#endif
    const int delta = reset ? factory - rack_edit_value(paramNr) : diff;
    int changed = rack_adjust_techno_parameter(activeParameters, paramNr, delta);
    if (changed >= 0) {
        if (changed && editModeActive && !parameterDetail) {
            editModeActive = 0;
            menu_repaintAll();
        }
        return changed;
    }
    if (reset && factory == rack_edit_value(paramNr)) return 0;

	//-------------------------------------------------

	if (!parameterDetail) editModeActive = 0;
	menu_repaintAll();

	if( (menu_activePage == SAVE_PAGE) || (menu_activePage == LOAD_PAGE)) {
		int16_t tmpValue = saveScreenPots[potNr] + diff;
		if(tmpValue < 0) tmpValue = 0;
		else if(tmpValue>127) tmpValue = 127;
		saveScreenPots[potNr] = tmpValue;

		menu_handleSaveScreenKnobValue(potNr, tmpValue);
		return 0;
	}



	//parameter fetch. given the value of the pot, and the parameter number
	// fetch the actual numeric value that the parameter should be set to
	const unsigned outputs = menu_choice_mask(paramNr);
    if (outputs != ~0u && reset && ((unsigned)factory >= 16 || !(outputs & (1u << factory)))) return 0;
    uint8_t dtypeValue = reset ? (uint8_t)factory : outputs != ~0u ?
        FxKit_stepChoice(outputs, rack_edit_value(paramNr), diff) :
        limitPotValue(diff, paramNr, rack_edit_value(paramNr));
#if !EURORACK_MODULE
	menu_processSpecialCaseValues(paramNr/*,&dtypeValue*/);
#endif

#if !EURORACK_MODULE
	//make changes temporary while an automation step is armed - save original value
	if((buttonHandler_resetLock==0) && buttonHandler_getArmedAutomationStep() != NO_STEP_SELECTED)
	{
		if(paramNr >= END_OF_SOUND_PARAMETERS)
		{
			buttonHandler_originalValue = activeParameters[paramNr];
		}
		else
		{
			buttonHandler_originalValue = activeParameters[paramNr];
		}
		buttonHandler_originalParameter = paramNr;
		buttonHandler_resetLock = 1;
	}
#endif

	if (menu_applyRackParameter(paramNr, dtypeValue)) return 1;
        //update parameter value to the new value
	//mainParameters[paramNr] = dtypeValue;
	if(paramNr >= END_OF_SOUND_PARAMETERS)
	{
		activeParameters[paramNr] = dtypeValue;
	}
	else
	{
		activeParameters[paramNr] = dtypeValue;
	}

	switch(rack_display_type(paramNr) & 0xFF)
	{

	case DTYPE_TARGET_SELECTION_VELO:
	{
	#if OLD_LFO_ROUTING
		//**Velo - limit param start and end to range for the target voice
		// this is a value from 1 to 6, so we adjust to be 0 based
		uint8_t value = dtypeValue;
		uint8_t voiceNr =  (paramNr - PAR_VEL_DEST_1);
		if(dtypeValue < pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start)) {
			if(diff < 0) // going down, allow 0
				value=0;
			else // going up fix to start
				value = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start);
		} else if (dtypeValue > pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end)) {
			value = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end);
		}

		activeParameters[paramNr] = value;
		//**VELO knob value range. convert to param before sending
		// the value we have is an index into modTargets, we need a parameter
		value = (uint8_t)pgm_read_word(&modTargets[value].param);

		/*
		uint8_t upper,lower;
		upper = (uint8_t)(((value&0x80)>>7) | ((((uint8_t)(paramNr - PAR_VEL_DEST_1))&0x3f)<<1));
		lower = value&0x7f;
		frontPanel_sendData(CC_VELO_TARGET,upper,lower);
		*/

		modNode_setDestination(&velocityModulators[(uint8_t)(paramNr - PAR_VEL_DEST_1)], value);
	#endif
		}
		break;


	case DTYPE_VOICE_LFO:
	{
#if OLD_LFO_ROUTING
		// **LFOTARGFIX - ensure that the lfo mod target is pointing to the same type of modulation
		// on the new voice
		const uint8_t newTargVal=getModTargetIdxFromGapIdx((uint8_t)(dtypeValue-1),menu_TargetVoiceGapIndex);

		// update the lfo mod target if applicable
		activeParameters[PAR_TARGET_LFO1 + (paramNr - PAR_VOICE_LFO1)] = newTargVal;

		// determine the real param value given the index into modTargets
		const uint8_t value =  (uint8_t)pgm_read_word(&modTargets[newTargVal].param);

#if 0
		uint8_t upper,lower;
		upper = (uint8_t)(((value&0x80)>>7) | ((((uint8_t)(paramNr - PAR_VOICE_LFO1))&0x3f)<<1));
		lower = value&0x7f;
		frontPanel_sendData(CC_LFO_TARGET,upper,lower);
#else
		const uint8_t lfoNr = (uint8_t)(paramNr - PAR_VOICE_LFO1);
		switch(lfoNr)
		{
		case 0:
		case 1:
		case 2:	modNode_setDestination(&voiceArray[lfoNr].lfo.modTarget, value);break;

		case 3:	modNode_setDestination(&snareVoice.lfo.modTarget,value);		break;
		case 4:	modNode_setDestination(&cymbalVoice.lfo.modTarget, value);		break;
		case 5:	modNode_setDestination(&hatVoice.lfo.modTarget, value);			break;
		default:
			break;
		}
#endif
#endif
	}
		break;
	case DTYPE_TARGET_SELECTION_LFO:
	{

#if OLD_LFO_ROUTING
 		//**LFO - limit param start and end to range for the target voice (not the lfo number)
		// this is a value from 1 to 6, so we adjust to be 0 based
		uint8_t value = dtypeValue;
		uint8_t voiceNr =  (uint8_t)(activeParameters[PAR_VOICE_LFO1+(paramNr - PAR_TARGET_LFO1)]-1);
		if(dtypeValue < pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start)) {
			if(diff < 0) // going down, allow 0
				value=0;
			else // going up fix to start
				value = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].start);
		} else if (dtypeValue > pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end)) {
			value = pgm_read_byte(&modTargetVoiceOffsets[voiceNr].end);
		}

		activeParameters[paramNr] = value;


		// **LFOTARGFIX - save the gap index
		menu_TargetVoiceGapIndex = getModTargetGapIndex(value);

		//**LFO convert to param value and send
		// determine the real param value given the index into modTargets
		value = (uint8_t)pgm_read_word(&modTargets[value].param);

#if 0
		uint8_t upper,lower;
		upper = (uint8_t)(((value&0x80)>>7) | ((((uint8_t)(paramNr - PAR_TARGET_LFO1))&0x3f)<<1));
		lower = value&0x7f;
		frontPanel_sendData(CC_LFO_TARGET,upper,lower);

#else

			const uint8_t lfoNr = (uint8_t)(paramNr - PAR_TARGET_LFO1);
			switch(lfoNr)
			{
			case 0:
			case 1:
			case 2:	modNode_setDestination(&voiceArray[lfoNr].lfo.modTarget, value);break;

			case 3:	modNode_setDestination(&snareVoice.lfo.modTarget,value);		break;
			case 4:	modNode_setDestination(&cymbalVoice.lfo.modTarget, value);		break;
			case 5:	modNode_setDestination(&hatVoice.lfo.modTarget, value);			break;
			default:
				break;
			}
#endif
#endif

	}
		break;

	default: // all other sound parameters are send as CC or CC2. anything else is handled specially
	{

		//-----------------
		uint8_t morph;

		//Do not morph audio routing or globals
		if((paramNr < END_OF_SOUND_PARAMETERS))
		{
			if((paramNr >= PAR_AUDIO_OUT1) && (paramNr <= PAR_AUDIO_OUT6)) //morph_index++;
			{
				//always use source kit (morph = 0) for audio routing
				morph = 0;
			}
			else
			{
				morph = activeParameters[PAR_MORPH];
				//morph = preset_morphValue;
				dtypeValue = preset_getMorphValue(paramNr, morph);
				//dtypeValue = interpolate(activeParameters[paramNr],mainParameters[activeParameters[PAR_MORPH_TARGET]][paramNr],morph);
			}
		}

		//-----------------


		if(paramNr<128) // => Sound Parameter below 128
			frontPanel_sendData(MIDI_CC,(uint8_t)paramNr,dtypeValue);
		//else if(paramNr>=128 && (paramNr < END_OF_SOUND_PARAMETERS)) // => Sound Parameter above 127
		else if(paramNr>=128 && (paramNr < 255)) // => Sound Parameter above 127
			frontPanel_sendData(CC_2,(uint8_t)(paramNr-128),dtypeValue);

		else if (paramNr>=255 && (paramNr < END_OF_SOUND_PARAMETERS)) // => Sound Parameter above 255
		{
			frontPanel_sendData(CC3,(uint8_t)(paramNr-255),dtypeValue);

		}
		else
			menu_parseGlobalParam(paramNr,dtypeValue);
		break;
	}
	}

	return 1;
}

//-----------------------------------------------------------------
// TODO this looks to be unused. should it be removed?
#if 0
void menu_sendAllParameters()
{
	uint16_t i;
	for(i=0;i<END_OF_SOUND_PARAMETERS;i++)
		//for(i=PAR_PAN5;i<PAR_MOD_OSC_GAIN1_CYM;i++)

	{
		//send parameter change to uart tx
		//since we are sending a big amount of data here we have to be sure 
		//that the uart tx buffer doesn't overflow
		//so we check the return value
		if(i<128) {
			frontPanel_sendData(MIDI_CC,(uint8_t)i,activeParameters[i]);
		} else {
			frontPanel_sendData(CC_2,(uint8_t)(i-128),activeParameters[i]);
		}	
		//frontPanel_sendData(MIDI_CC,i,parameters[i].value);

		//delay to not overflow the rx buffer on the cortex
		//TODO ACK scheme for speedup testen
		if((i&0x1f) == 0x1f) //every 32 steps
			DWT_Delay_us(1);
	}		
}
#endif
//----------------------------------------------------------------
uint8_t menu_getActivePage()
{
	return menu_activePage;
};
//----------------------------------------------------------------
uint8_t menu_getActiveVoice()
{
	return menu_activeVoice;
};
//----------------------------------------------------------------
void menu_setActiveVoice(uint8_t voiceNr)
{
	// **LFOTARGFIX - save the gap index
	menu_TargetVoiceGapIndex = getModTargetGapIndex(activeParameters[PAR_TARGET_LFO1+voiceNr]);
	menu_activeVoice = voiceNr;
};
//----------------------------------------------------------------
#if !EURORACK_MODULE
uint8_t menu_areMuteLedsShown()
{
	return menu_muteModeActive;
}
#endif
//----------------------------------------------------------------

// given a 0-127 number will return a midi note name
void setNoteName(uint8_t num, char *buf)
{
	uint8_t n = num%12; // get the note number (0 is C, 9 is A, 11 is B)
	// get the note letter ascii A=65, C=67. All repeat twice except E and B.
	// B is at the end, so only E presents a hurdle
	buf[0]=(char)((n>8 ? 60 : 67) + ((n+(n>4))/2));
	// determine natural or sharp (# if the note is 1, 3, 6, 8, 10)
	buf[1]=(n < 5 && (n&1)) || (n > 5 && !(n&1)) ? '#' : ' ';
	// determine the octave 0=48
	buf[2]=(char)(48+(num / 12));
}

/* fill up to 2 bytes of a buffer with string representation of a number */
// space padded unsigned
void numtostrpu_2Bytes(char *buf, uint8_t num, char pad)
{
    if(num > 99) {
    	//not possible for 2 char number
        buf[0]='>';
        buf[1]='>';
        return;
    }

    if(num > 9) {
        buf[0]=(char)('0'+(num / 10));
        num %=10;
    }
    else
    {
        buf[0]='0';
    }
    buf[1]=(char)('0'+num);
}

/* fill up to 3 bytes of a buffer with string representation of a number */
// space padded unsigned
void numtostrpu(char *buf, uint8_t num, char pad)
{
    if(num > 99) {
        buf[0]=(char)('0'+(num / 100));
        num %= 100;
    } else {
        buf[0]=pad;
    }
    if(num > 9) {
        buf[1]=(char)('0'+(num / 10));
        num %=10;
    } else if(buf[0]==pad) {
        buf[1]=pad;
    } else
        buf[1]='0';
    buf[2]=(char)('0'+num);
}

// space padded signed
void numtostrps(char *buf, int8_t num)
{

    if(num > 99) {
        buf[0]=(char)('0'+(num / 100));
        num %= 100;
    } else if(num < 0) {
        buf[0]='-';
        num = (int8_t)(-num);
    } else {
        buf[0]=' ';
    }

    if(num > 9) {
        buf[1]=(char)('0'+(num / 10));
        num %=10;
    } else if(buf[0] < '0' /* space or minus */) {
        buf[1]=' ';
    } else {
        buf[1]='0';
    }
    buf[2]=(char)('0'+num);
}

// non space padded unsigned
void numtostru(char *buf, uint8_t num)
{
    uint8_t b=0;
    if(num > 99) {
        buf[b++]=(char)('0'+(num / 100));
        num %= 100;
        if(num < 10)
            buf[b++]='0';
    }
    if(num > 9) {
        buf[b++]=(char)('0'+(num / 10));
        num %=10;
    }
    buf[b]=(char)('0'+num);
}

// non space padded signed
#if 0
void numtostrs(char *buf, int8_t num)
{
    uint8_t b=0;
    if(num > 99) {
        buf[b++]=(char)('0'+(num / 100));
        num %= 100;
        if(num < 10)
            buf[b++]='0';
    } else if(num < 0) {
        buf[b++]='-';
        num=(int8_t)(-num);
    }

    if(num > 9) {
        buf[b++]=(char)('0'+(num / 10));
        num %=10;
    }
    buf[b]=(char)('0'+num);
}
#endif

// make 1st 3 letters of buffer uppercase
void upr_three(char *buf)
{
	DISABLE_CONV_WARNING
	if(*buf >='a' && *buf <= 'z')
		(*buf) -=32;
	buf++;
	if(*buf >='a' && *buf <= 'z')
		(*buf) -=32;
	buf++;
	if(*buf >='a' && *buf <= 'z')
		(*buf) -=32;
	buf++;
	END_DISABLE_CONV_WARNING
}
