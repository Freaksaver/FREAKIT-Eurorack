#pragma once
/* GPL-3.0-only. Instance entry points used by the channel rack. */
#include "Soundengine/DSPAudio/DrumVoice.h"
void rack_Drum_init(DrumVoice *v, uint8_t channel);
void rack_Drum_trigger(DrumVoice *v, uint8_t channel, const uint8_t vol, const uint8_t note);
void rack_Drum_async(DrumVoice *v, uint8_t channel);
void rack_Drum_render(DrumVoice *v, int16_t* buf, const uint8_t size);
#include "Soundengine/DSPAudio/Snare.h"
void rack_Snare_init(SnareVoice *v);
void rack_Snare_trigger(SnareVoice *v, uint8_t channel, const uint8_t vel, const uint8_t note);
void rack_Snare_async(SnareVoice *v);
void rack_Snare_render(SnareVoice *v, int16_t* buf, const uint8_t size);
#include "Soundengine/DSPAudio/CymbalVoice.h"
void rack_Cymbal_init(CymbalVoice *v);
void rack_Cymbal_trigger(CymbalVoice *v, uint8_t channel, const uint8_t vel, const uint8_t note);
void rack_Cymbal_async(CymbalVoice *v);
void rack_Cymbal_render(CymbalVoice *v, int16_t* buf, const uint8_t size);
#include "Soundengine/DSPAudio/HiHat.h"
void rack_HiHat_init(HiHatVoice *v);
void rack_HiHat_trigger(HiHatVoice *v, uint8_t channel, uint8_t vel, uint8_t isOpen, const uint8_t note);
void rack_HiHat_async(HiHatVoice *v);
void rack_HiHat_render(HiHatVoice *v, int16_t* buf, const uint8_t size);
