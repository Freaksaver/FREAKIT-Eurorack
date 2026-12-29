/* GPL-3.0-only. Desktop output destinations for the shared mixer. */
#ifndef LXR_DAW_OUTPUT_H
#define LXR_DAW_OUTPUT_H

#include <stdint.h>

int LxrDaw_directStem(unsigned source);
void LxrDaw_beginBlock(const uint8_t *kit, unsigned stereoPairs);
const float *LxrDaw_renderSt1(const int16_t *input);
const float *LxrDaw_currentSt1(void);
void LxrDaw_resetPerformanceFx(void);
void LxrDaw_publishActivity(unsigned active, unsigned muted);
int LxrDaw_activityTransport(int playing);
void LxrDaw_activityTrigger(unsigned voice);
int LxrDaw_voiceHasSignal(unsigned voice, const int16_t *samples, unsigned count);
void LxrDaw_target(unsigned source, int16_t **first, int16_t **second);
unsigned LxrDaw_readFrame(float *frame, const int16_t *st1, const int16_t *st2, unsigned cursor);

#endif
