/* GPL-3.0-only */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void techno_kick_core_reset(unsigned channel, float sampleRate);
void techno_kick_core_trigger(unsigned channel, const uint8_t *settings, float velocity);
#ifdef FREAKIT_EURO_STANDARD
void simple_bass_gate(unsigned channel, int down);
void simple_bass_sub(unsigned channel, float *samples, unsigned frames, unsigned raw);
void simple_bass_trigger(unsigned channel, const uint8_t *settings, float velocity);
void simple_bass_render(unsigned channel, float *samples, unsigned frames, float pitchRatio);
#endif
int techno_kick_core_active(unsigned channel);
void techno_kick_core_render(unsigned channel, float *samples, unsigned frames, float pitchRatio);

#ifdef __cplusplus
}
#endif
