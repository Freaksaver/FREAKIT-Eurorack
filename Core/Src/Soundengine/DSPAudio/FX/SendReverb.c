/* SPDX-License-Identifier: GPL-3.0-only */
#include "Soundengine/DSPAudio/FX/SendReverb.h"
#include "Soundengine/DSPAudio/BufferTools.h"
#include "Soundengine/DSPAudio/FX/FxMix.h"
#include "Soundengine/config.h"
#include "Soundengine/DSPAudio/FX/ReverbNetwork.h"
#include <string.h>

void SendReverb_init(SendReverb *reverb, __fp16 *buffer)
{
    *reverb = (SendReverb){.buffer = buffer, .decay = -1.f, .lowCut = .006f, .lowCutTarget = .006f};
}

/* Off keeps the original DC filter. Other entries use 1-exp(-2*pi*f/44140)
   for 80, 120, 180, 250 and 400 Hz. Only the signal entering the room is filtered. */
void SendReverb_setLowCut(SendReverb *reverb, unsigned index)
{
    static const float coefficients[] = {.006f, .0113234f, .0169370f, .0252984f, .0349627f, .0553474f};
    reverb->lowCutTarget = coefficients[index < 6 ? index : 0];
    if (!reverb->age) reverb->lowCut = reverb->lowCutTarget;
}

static void tuneDecay(ReverbRoom *room, float decay)
{
    const unsigned sum = room->delay[0] + room->delay[1] + room->delay[2] + room->delay[3]
        + SEND_REVERB_AP_1 + SEND_REVERB_AP_2 + SEND_REVERB_AP_3 + SEND_REVERB_AP_4;
    room->feedback = .5f * reverb_feedback(sum * .25f, REAL_FS, decay);
}

static void tuneRoom(ReverbRoom *room, float size, float decay)
{
    /* Keep write heads and history fixed, even during a live resize. */
    const float scale = .18f + .82f * size;
    room->onset = (uint16_t)(307.f + 1012.f * size);
    room->delay[0] = (uint16_t)(scale * SEND_REVERB_LINE_1);
    room->delay[1] = (uint16_t)(scale * SEND_REVERB_LINE_2);
    room->delay[2] = (uint16_t)(scale * SEND_REVERB_LINE_3);
    room->delay[3] = (uint16_t)(scale * SEND_REVERB_LINE_4);
    tuneDecay(room, decay);
}

void SendReverb_setParameters(SendReverb *reverb, float preDelay, float decay, float damping, float size)
{
#ifdef FREAKIT_DESKTOP_COMPACT
    _Static_assert((unsigned)(.070f * REAL_FS) + 1319 < SEND_REVERB_PREDELAY, "Review pre-delay capacity");
    preDelay = fminf(1.f, fmaxf(0.f, preDelay));
#endif
    reverb->preDelay = (uint16_t)(preDelay * (0.070f * REAL_FS));
    reverb->damping = reverb_damping(damping);
    reverb->requestedSize = fminf(1.f, fmaxf(0.f, size));
    if (!reverb->age && (reverb->decay != decay || reverb->size != reverb->requestedSize)) {
        reverb->size = reverb->requestedSize;
        tuneRoom(&reverb->room, reverb->size, decay);
        reverb->blend = 1.f;
    } else if (reverb->decay != decay) {
        tuneDecay(&reverb->room, decay);
        if (reverb->blend < 1.f) tuneDecay(&reverb->nextRoom, decay);
    }
    reverb->decay = decay;
}

/* Boost only the wet return. Round off peaks above 75% without driving
   the feedback network or changing the decay. */
static inline int16_t wetSample(float value, float gain)
{
    float sample = value * gain;
    const float excess = fabsf(sample) - 0.75f;
    if (gain > 1.f && excess > 0.f)
        sample = copysignf(0.75f + excess / (1.f + 4.f * excess), sample);
    return __SSAT((int32_t)(sample * 32768.f), 16);
}

static inline float preDelayTap(const __fp16 *buffer, unsigned write, unsigned age, unsigned delay, int ready)
{
    if (!ready && age < delay) return 0.f;
#ifdef FREAKIT_DESKTOP_COMPACT
    return buffer[write >= delay ? write - delay : write + SEND_REVERB_PREDELAY - delay];
#else
    return buffer[(write - delay) & (SEND_REVERB_PREDELAY - 1)];
#endif
}

static inline float roomTap(const __fp16 *line, unsigned pos, unsigned capacity,
                            unsigned delay, unsigned age, int ready)
{
    if (!ready && age < delay) return 0.f;
    return line[pos >= delay ? pos - delay : pos + capacity - delay];
}

static inline void advance(unsigned *position, unsigned length)
{
    if (++*position == length) *position = 0;
}

static inline float diffuse(__fp16 *line, unsigned *position, unsigned length, unsigned age, float in, int ready)
{
    const float delayed = !ready && age < length ? 0.f : line[*position];
    const float out = delayed - 0.6f * in;
    line[*position] = in + 0.6f * out;
    advance(position, length);
    return out;
}

static inline __attribute__((always_inline))
void processBlock(SendReverb *restrict reverb, const int16_t *restrict input,
                  int16_t *restrict output, unsigned frames, unsigned channels, float mix, int ready, int stable)
{
    __fp16 *preDelay = reverb->buffer;
    __fp16 *diffuser1 = preDelay + SEND_REVERB_PREDELAY;
    __fp16 *diffuser2 = diffuser1 + SEND_REVERB_DIFFUSER_1;
    __fp16 *diffuser3 = diffuser2 + SEND_REVERB_DIFFUSER_2;
    __fp16 *diffuser4 = diffuser3 + SEND_REVERB_DIFFUSER_3;
    __fp16 *line1 = diffuser4 + SEND_REVERB_DIFFUSER_4;
    __fp16 *line2 = line1 + SEND_REVERB_LINE_1;
    __fp16 *line3 = line2 + SEND_REVERB_LINE_2;
    __fp16 *line4 = line3 + SEND_REVERB_LINE_3;

    __fp16 *ap1 = line4 + SEND_REVERB_LINE_4;
    __fp16 *ap2 = ap1 + SEND_REVERB_AP_1;
    __fp16 *ap3 = ap2 + SEND_REVERB_AP_2;
    __fp16 *ap4 = ap3 + SEND_REVERB_AP_3;
    const float motion = reverb_motion(reverb->phase);
    reverb->phase += (uint32_t)(frames * (.37f * 4294967296.f / REAL_FS));
    float bass = reverb->bass, tone = reverb->tone;
    float lowCut = reverb->lowCut;
    const float target = reverb->lowCutTarget;
    unsigned position[13];
    for (unsigned j = 0; j < 13; ++j)
        position[j] = reverb->position[j];
    unsigned age = reverb->age;
    const unsigned pre = reverb->preDelay;
    const float damping = reverb->damping;
    const ReverbRoom *room = &reverb->room, *nextRoom = &reverb->nextRoom;
    float blend = reverb->blend;
    const unsigned capacity[4] = {SEND_REVERB_LINE_1, SEND_REVERB_LINE_2, SEND_REVERB_LINE_3, SEND_REVERB_LINE_4};
    const __fp16 *lines[4] = {line1, line2, line3, line4};
    const float gain = mix == FX_WET_ONLY ? 4.f : 1.f;
    float filtered[4];
    memcpy(filtered, reverb->filtered, sizeof(filtered));

    __fp16 *ap[4] = {ap1, ap2, ap3, ap4};
    const unsigned lengths[4] = {SEND_REVERB_AP_1, SEND_REVERB_AP_2, SEND_REVERB_AP_3, SEND_REVERB_AP_4};
    const float gains[4] = {.57f + motion, -.53f + motion, .63f - motion, -.48f - motion};
    unsigned read[4];
    if (stable) {
        for (unsigned j = 0; j < 4; ++j) {
            unsigned pos = position[3+j], delay = room->delay[j];
            read[j] = pos >= delay ? pos - delay : pos + capacity[j] - delay;
        }
    }
    for (unsigned i = 0; i < frames * 2; i += 2) {
        preDelay[position[0]] = (input[i] + input[i + 1]) * (1.f / 65536.f);
        /* A quiet, diffuse onset instead of a pair of dry slapbacks. */
        float in = preDelayTap(preDelay, position[0], age, pre + room->onset, ready);
        float feedback = room->feedback;
        float taps[4];
        for (unsigned j = 0; j < 4; ++j) {
            if (stable) {
                taps[j] = lines[j][read[j]];
                advance(&read[j], capacity[j]);
            } else {
                taps[j] = roomTap(lines[j], position[3+j], capacity[j], room->delay[j], age, ready);
            }
        }
        if (!stable && blend < 1.f) {
            /* Crossfade two stationary read heads over 46 ms. Linear weights
               keep the feedback bounded even with correlated material. */
            blend += 1.f / 2048.f;
            in += blend * (preDelayTap(preDelay, position[0], age, pre + nextRoom->onset, ready) - in);
            feedback += blend * (nextRoom->feedback - feedback);
            for (unsigned j = 0; j < 4; ++j) {
                const float b = roomTap(lines[j], position[3+j], capacity[j], nextRoom->delay[j], age, ready);
                taps[j] += blend * (b - taps[j]);
            }
            if (blend == 1.f) room = nextRoom;
        }
#ifdef FREAKIT_DESKTOP_COMPACT
        advance(&position[0], SEND_REVERB_PREDELAY);
#else
        position[0] = (position[0] + 1) & (SEND_REVERB_PREDELAY - 1);
#endif
        lowCut += .004f * (target - lowCut);
        bass += lowCut * (in - bass);
        tone += .61f * (in - bass - tone);
        in = diffuse(diffuser1, &position[1], SEND_REVERB_DIFFUSER_1, age, tone, ready);
        in = diffuse(diffuser2, &position[2], SEND_REVERB_DIFFUSER_2, age, in, ready);
        const float earlyLeft = in;
        in = diffuse(diffuser3, &position[7], SEND_REVERB_DIFFUSER_3, age, in, ready);
        const float earlyRight = in;
        in = diffuse(diffuser4, &position[8], SEND_REVERB_DIFFUSER_4, age, in, ready) * .44f;

        for (unsigned j = 0; j < 4; ++j) {
            unsigned *p = &position[9+j];
            const float delayed = !ready && age < lengths[j] ? 0.f : ap[j][*p];
            float write;
            taps[j] = reverb_scatter(taps[j], delayed, gains[j], &write);
            ap[j][*p] = write;
            advance(p, lengths[j]);
        }
        float next[4];
        reverb_matrix(filtered, taps, damping, feedback, in, next);
        line1[position[3]] = next[0];
        line2[position[4]] = next[1];
        line3[position[5]] = next[2];
        line4[position[6]] = next[3];
        advance(&position[3], SEND_REVERB_LINE_1);
        advance(&position[4], SEND_REVERB_LINE_2);
        advance(&position[5], SEND_REVERB_LINE_3);
        advance(&position[6], SEND_REVERB_LINE_4);
        if (!ready && age < SEND_REVERB_WARMUP) ++age;

        const float left = reverb_output(earlyLeft, taps, 0);
        const float right = reverb_output(earlyRight, taps, 1);
        const int16_t leftSample = wetSample(left, gain);
        if (stable) {
            const int16_t rightSample = wetSample(right, gain);
            const uint32_t wet = __PKHBT(leftSample, rightSample, 16);
            uint32_t pair;
            memcpy(&pair, output+i, sizeof pair);
            pair = __QADD16(pair, wet);
            memcpy(output+i, &pair, sizeof pair);
            continue;
        }
        output[i] = __SSAT(output[i] + FxMix_sample(input[i], leftSample, mix), 16);
        if (channels == 2) {
            const int16_t rightSample = wetSample(right, gain);
            output[i + 1] = __SSAT(output[i + 1] + FxMix_sample(input[i + 1], rightSample, mix), 16);
        }
    }
    for (unsigned j = 0; j < 13; ++j)
        reverb->position[j] = position[j];
    reverb->lowCut = fabsf(target - lowCut) < 1.e-6f ? target : lowCut;
    reverb->bass = bass;
    reverb->tone = tone;
    memcpy(reverb->filtered, filtered, sizeof(filtered));
    reverb->age = age;
    if (room == nextRoom) reverb->room = *nextRoom;
    reverb->blend = blend;
}

void SendReverb_process(SendReverb *reverb, const int16_t *input, int16_t *output,
                        unsigned frames, unsigned channels, float mix)
{
    // A freshly reset reverb has no history or filter state to advance.
    if (!reverb->age && bufferTool_isSilent(input, frames * 2)) return;
    /* Coalesce automation during a fade and start only the latest requested size. */
    if (reverb->blend == 1.f && reverb->size != reverb->requestedSize) {
        reverb->size = reverb->requestedSize;
        tuneRoom(&reverb->nextRoom, reverb->size, reverb->decay);
        reverb->blend = 0.f;
    }
    /* The stereo send normally runs with one stationary room. Keep
       startup, room-size crossfades and inserts on the general path. */
    if (reverb->age == SEND_REVERB_WARMUP && reverb->blend == 1.f &&
        channels == 2 && mix == FX_WET_ONLY)
        processBlock(reverb, input, output, frames, 2, FX_WET_ONLY, 1, 1);
    else if (reverb->age == SEND_REVERB_WARMUP)
        processBlock(reverb, input, output, frames, channels, mix, 1, 0);
    else
        processBlock(reverb, input, output, frames, channels, mix, 0, 0);
}
