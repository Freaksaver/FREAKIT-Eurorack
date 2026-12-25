/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_SEND_REVERB_H
#define LXR_SEND_REVERB_H

#include <stdint.h>

enum {
    SEND_REVERB_DEFAULT_SIZE = 96,
    SEND_REVERB_WARMUP = 8192,
#ifdef FREAKIT_DESKTOP_COMPACT
    // At 44140 Hz: 3089 samples of pre-delay + 1319 onset. Write before
    // read requires one more sample. Round up to a 32-byte boundary.
    SEND_REVERB_PREDELAY = 4416,
#else
    SEND_REVERB_PREDELAY = SEND_REVERB_WARMUP,
#endif
    SEND_REVERB_DIFFUSER_1 = 179,
    SEND_REVERB_DIFFUSER_2 = 317,
    SEND_REVERB_DIFFUSER_3 = 461,
    SEND_REVERB_DIFFUSER_4 = 659,
    SEND_REVERB_LINE_1 = 3217,
    SEND_REVERB_LINE_2 = 3761,
    SEND_REVERB_LINE_3 = 4253,
    SEND_REVERB_LINE_4 = 4861,
    SEND_REVERB_AP_1 = 379, SEND_REVERB_AP_2 = 547,
    SEND_REVERB_AP_3 = 719, SEND_REVERB_AP_4 = 877,
    SEND_REVERB_LOOP_TOTAL = SEND_REVERB_LINE_1 + SEND_REVERB_LINE_2 +
        SEND_REVERB_LINE_3 + SEND_REVERB_LINE_4 + SEND_REVERB_AP_1 +
        SEND_REVERB_AP_2 + SEND_REVERB_AP_3 + SEND_REVERB_AP_4,
    SEND_REVERB_SAMPLES = SEND_REVERB_PREDELAY + SEND_REVERB_DIFFUSER_1 +
        SEND_REVERB_DIFFUSER_2 + SEND_REVERB_DIFFUSER_3 + SEND_REVERB_DIFFUSER_4 +
        SEND_REVERB_LOOP_TOTAL
};

typedef struct {
    uint16_t delay[4], onset;
    float feedback;
} ReverbRoom;

typedef struct {
    __fp16 *buffer;
    uint16_t age;
    uint16_t position[13];
    uint16_t preDelay;
    float damping;
    float lowCut, lowCutTarget;
    float decay;
    float size, requestedSize, blend;
    ReverbRoom room, nextRoom;
    float filtered[4], bass, tone;
    uint32_t phase;
} SendReverb;

void SendReverb_init(SendReverb *reverb, __fp16 *buffer);
void SendReverb_setLowCut(SendReverb *reverb, unsigned index);
void SendReverb_setParameters(SendReverb *reverb, float preDelay, float decay, float damping, float size);
void SendReverb_process(SendReverb *reverb, const int16_t *input, int16_t *output,
                        unsigned frames, unsigned channels, float mix);

#endif
