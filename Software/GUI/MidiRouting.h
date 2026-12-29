/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { LXR_MIDI_VOICES = 6, LXR_MIDI_FOOTER_SIZE = 8 + 6 * LXR_MIDI_VOICES + 1 };

typedef struct {
    uint8_t chromatic, channel, note, low, high;
    int8_t transpose;
} LxrMidiVoice;

typedef struct {
    LxrMidiVoice voices[LXR_MIDI_VOICES];
    uint8_t openHat;
} LxrMidiConfig;

typedef struct {
    uint8_t voice, pitch, velocity, open, chromatic;
} LxrMidiHit;

LxrMidiConfig lxr_midi_defaults(void);
LxrMidiVoice lxr_midi_voice(const LxrMidiConfig *config, unsigned index);
void lxr_midi_set_voice(LxrMidiConfig *config, unsigned index, LxrMidiVoice voice);
unsigned lxr_midi_route(const LxrMidiConfig *config, unsigned status, unsigned note,
                       unsigned velocity, LxrMidiHit *hits);
int lxr_midi_kit_decode(const uint8_t *bytes, size_t count, LxrMidiConfig *out);
void lxr_midi_kit_encode(const LxrMidiConfig *config, uint8_t *footer);
int lxr_midi_chromatic_supported(unsigned engine);
