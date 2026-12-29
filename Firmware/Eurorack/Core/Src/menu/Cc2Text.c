/*
 * Cc2Text.c
 *
 * Created: 16.02.2013 14:34:59
 *  Author: Julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */ 
#include "menu/CcNr2Text.h"
#include "menu/menu.h"


//-----------------------------------------------------------------
//**AUTOM **LFO **VELO modTargets definition
// elements are nameIdx and param
// see declaration in menu.h for more info about this
// this is arranged in voice order and lists valid mod targets.
// The index into this array is only important in that there is another
// array (below) that stores the beginnings and endings index for each voice. So
// be sure to update it when items in this array are added or removed
const ModTarg modTargets[] = {
#define MOD_TARGET(index, text, id) [index] = {text, id},
#define MOD_ALIAS MOD_TARGET
#include "ModTargets.inc"
#undef MOD_TARGET
#undef MOD_ALIAS
};

//**AUTOM modTargetVoiceOffsets definition
// this is the starting and ending offset for voice. index into above array.
// see declaration in menu.h for more info
const ModTargetVoiceOffset modTargetVoiceOffsets[6] = {
	/*voice 1*/ {   2,  41 }, //34
	/*voice 2*/ {  42,  81 }, //34
	/*voice 3*/ {  82, 121 }, //34
	/*voice 4*/ { 122, 160 }, //33
	/*voice 5*/ { 161, 200 }, //34
	/*voice 6*/ { 201, 240 }, //34
};

// These values are generated in the excel spreadsheet mod_targ_lineup.xls
// Will need to be regenerated if modTargets array changes above

const uint8_t modTargetGapMap[] = {
0x3F,
0x3F, 0x3F, 0x4,  0x4,  0x3F, 0x3F, 0x3F, 0x3F, 0x1,  0x6,
0x3F, 0x3C, 0x3C, 0x3C, 0x3F, 0x3F, 0x3F, 0x3,  0x3,  0x3,
0x3,  0x38, 0x38, 0x3B, 0x3,  0x38, 0x3F, 0x3F, 0x3F, 0x3F,
0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F,
0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F
};

#define NUM_TOT_TARGETS sizeof(modTargetGapMap)

//**AUTOM paramToModTarget definition
// see menu.h for more info
const uint8_t paramToModTarget[PAR_ACTIVE_STEP] = {
#define MOD_TARGET(index, text, id) [id] = index,
#define MOD_ALIAS(index, text, id)
#include "ModTargets.inc"
#undef MOD_TARGET
#undef MOD_ALIAS
};

// **LFOTARGFIX given an index into modTargets
// will return an index into modTargetGapMap.
// This functionality is to ensure that when the LFO voice target is changed that the mod target
// remains the same logical value (where possible) for the new voice.
uint8_t getModTargetGapIndex(uint8_t modTargetIdx)
{
	// determine which voice is being targeted (1 based)
	uint8_t voice=voiceFromModTargValue(modTargetIdx);
	if(!voice)
		return 0xFF; // off
	// rebase to offset from 00b100
	modTargetIdx = (uint8_t)(modTargetIdx - pgm_read_byte(&modTargetVoiceOffsets[(uint8_t)(voice-1)].start));

	// there are 6 voices. Each bit in the value of the modTargetGapMap element represents whether there is a gap at that
	// location (0) or a value (1). See the excel spreadsheet.
	// get the bit offset
	voice=(uint8_t)(6-voice);

	uint8_t i, val, ctr=0;
	for(i=0;i<NUM_TOT_TARGETS;i++) {
		val=pgm_read_byte(modTargetGapMap+i);
		if((val >> voice) & 0x01) {
			if(ctr==modTargetIdx) {
				return i;
			}
			ctr++;
		}
	}

	return 0xff; // problems
}

// **LFOTARGFIX
// given a target voice (0 based), and an index into modTargetGapMap
// calculate an index into modTargets, and return it
/*- When changing a LFO target voice, if this index is non zero (0 is "off") we use it to calculate
  the location in modTargets of the desired item for that voice as follows
  - For the new voice NV, if the bit in the bitmap for the current index for that voice is 0, the mod target is turned off
  - If not, count how many bits above it for the voice are turned on and that becomes the target (adding the modTarget start)
*/
uint8_t getModTargetIdxFromGapIdx(uint8_t v, uint8_t gapidx)
{
	uint8_t i, val, bitoffset, ctr=0;
	if(gapidx==0xFF)
		return 0; // off

	// voice is 0 based. calculate the bit column
	bitoffset=(uint8_t)(5-v);

	val=pgm_read_byte(modTargetGapMap+gapidx);
	if(!((val >> bitoffset) & 0x01))
		return 0; // bit 0 at that location for the given voice

	for(i=0;i<gapidx;i++){
		val=pgm_read_byte(modTargetGapMap+i);
		if((val >> bitoffset) & 0x01) {
			ctr++;
		}
	}

	// calc index into modTargets using input voice and calculated value above
	return (uint8_t)(pgm_read_byte(&modTargetVoiceOffsets[v].start) + ctr);

}

//**AUTOM getNumModTargets() definition
uint8_t getNumModTargets()
{
	return sizeof(modTargets)/sizeof(ModTarg);
}


// val is index into modTargets
// returns 1 based index or 0 for invalid
uint8_t voiceFromModTargValue(uint8_t val)
{
	if(pgm_read_byte(&modTargetVoiceOffsets[3].start) <= val) {
		// lower half
		if(pgm_read_byte(&modTargetVoiceOffsets[4].start) <= val) {
			if(pgm_read_byte(&modTargetVoiceOffsets[5].start) <= val) {
				if(pgm_read_byte(&modTargetVoiceOffsets[5].end) >= val) {
					return 6;
				} else {
					return 0; // invalid
				}
			} else {
				return 5;
			}
		} else {
			return 4;
		}
	} else {
		// upper half
		if(pgm_read_byte(&modTargetVoiceOffsets[0].start) <= val) {
			if(pgm_read_byte(&modTargetVoiceOffsets[1].start) <= val) {
				if(pgm_read_byte(&modTargetVoiceOffsets[2].start) <= val) {
					return 3;
				} else {
					return 2;
				}
			} else {
				return 1;
			}
		} else {
			return 0; // invalid
		}
	}
}

