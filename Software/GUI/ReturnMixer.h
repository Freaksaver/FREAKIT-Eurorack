/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_MAC_RETURN_MIXER_H
#define LXR_MAC_RETURN_MIXER_H

#include <stdint.h>

void LxrReturn_reset(void);
void LxrReturn_prepare(void);
int LxrReturn_hasStripEdits(unsigned bus);
int LxrReturn_hasIncoming(unsigned bus);
int LxrReturn_busAudible(unsigned bus);
int LxrReturn_voiceDryAudible(void);
void LxrReturn_feed(int16_t *const inputs[3], unsigned activeBuses);
void LxrReturn_tap(unsigned bus, int16_t *wet, unsigned frames, unsigned level);

#endif
