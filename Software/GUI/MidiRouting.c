/* SPDX-License-Identifier: GPL-3.0-only */
#include "MidiRouting.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/ModularHat.h"
#include <string.h>

static const uint8_t tag[8] = {'L','X','R','M','I','D','I','1'};

LxrMidiConfig lxr_midi_defaults(void)
{
    LxrMidiConfig config = {.openHat = 42};
    for (unsigned i = 0; i < LXR_MIDI_VOICES; ++i)
        config.voices[i] = (LxrMidiVoice){0, 1, 36 + i, 0, 127, 0};
    return config;
}

LxrMidiVoice lxr_midi_voice(const LxrMidiConfig *config, unsigned index)
{
    return index < LXR_MIDI_VOICES ? config->voices[index] : (LxrMidiVoice){0};
}

static int voiceValid(LxrMidiVoice voice)
{
    return voice.chromatic <= 1 && voice.channel >= 1 && voice.channel <= 16 &&
           voice.note <= 127 && voice.low <= voice.high && voice.high <= 127 &&
           voice.transpose >= -24 && voice.transpose <= 24;
}

void lxr_midi_set_voice(LxrMidiConfig *config, unsigned index, LxrMidiVoice voice)
{
    if (index < LXR_MIDI_VOICES && voiceValid(voice)) config->voices[index] = voice;
}

int lxr_midi_chromatic_supported(unsigned engine)
{
    return rack_instrument(engine) != NULL && engine != MH_ENGINE && engine != ACP_ENGINE;
}

unsigned lxr_midi_route(const LxrMidiConfig *config, unsigned status, unsigned note,
                       unsigned velocity, LxrMidiHit *hits)
{
    /* The current engines have one-shot envelopes. Note Off never retriggers
       a voice or terminates its natural decay. */
    if ((status & 0xf0) != 0x90 || !velocity || velocity > 127 || note > 127) return 0;
    const unsigned channel = (status & 15u) + 1u;
    unsigned count = 0;
    for (unsigned i = 0; i < LXR_MIDI_VOICES; ++i) {
        const LxrMidiVoice voice = config->voices[i];
        if (voice.channel != channel) continue;
        if (voice.chromatic) {
            if (note < voice.low || note > voice.high) continue;
            const int transposed = (int)note + voice.transpose;
            const int pitch = transposed < 0 ? 0 : transposed > 127 ? 127 : transposed;
            hits[count++] = (LxrMidiHit){i, pitch, velocity, 0, 1};
        } else {
            const int open = i == LXR_MIDI_VOICES - 1 && note == config->openHat;
            if (open || note == voice.note) hits[count++] = (LxrMidiHit){i, 60, velocity, open, 0};
        }
    }
    return count;
}

int lxr_midi_kit_decode(const uint8_t *bytes, size_t count, LxrMidiConfig *out)
{
    if (!bytes || count < LXR_MIDI_FOOTER_SIZE) return 0;
    const uint8_t *footer = bytes + count - LXR_MIDI_FOOTER_SIZE;
    if (memcmp(footer, tag, sizeof(tag))) return 0;
    const uint8_t *fields = footer + sizeof(tag);
    LxrMidiConfig decoded;
    for (unsigned i = 0; i < LXR_MIDI_VOICES; ++i, fields += 6) {
        const LxrMidiVoice voice = {fields[0], fields[1], fields[2], fields[3], fields[4], (int)fields[5] - 24};
        if (fields[5] > 48 || !voiceValid(voice)) return 0;
        decoded.voices[i] = voice;
    }
    if (*fields > 127) return 0;
    decoded.openHat = *fields;
    *out = decoded;
    return 1;
}

void lxr_midi_kit_encode(const LxrMidiConfig *config, uint8_t *footer)
{
    memcpy(footer, tag, sizeof(tag));
    uint8_t *fields = footer + sizeof(tag);
    for (unsigned i = 0; i < LXR_MIDI_VOICES; ++i, fields += 6) {
        const LxrMidiVoice voice = config->voices[i];
        fields[0] = voice.chromatic;
        fields[1] = voice.channel;
        fields[2] = voice.note;
        fields[3] = voice.low;
        fields[4] = voice.high;
        fields[5] = voice.transpose + 24;
    }
    *fields = config->openHat;
}
