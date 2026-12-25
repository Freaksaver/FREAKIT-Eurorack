// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Soundengine/DSPAudio/FX/Delay.h"
#include <string.h>

// Private Desktop Standard send B. The first half contains only rounded
// int16 / 32767 (clamped) or int16 / 32768. Below 1/16 these have the
// exact same binary16 representation as integer multiples of 2^-15.
// Above that threshold, store the contiguous binary16 magnitude codes.
// The second half can contain arbitrary feedback in [-1,1], including
// negative zero. Keep the entire 15-bit signed unit-range alphabet there.
enum {
    HISTORY_HALF = (FX_BUFFER_SIZE + 1) / 2,
    HISTORY_WORDS = HISTORY_HALF * (14 + 15) / 16
};
_Static_assert(HISTORY_HALF == 16384 && sizeof(__fp16) == 2, "Review delay format");

static inline uint16_t historyCode(unsigned index, float value) {
    __fp16 half = (__fp16)value;
    uint16_t bits;
    memcpy(&bits, &half, sizeof bits);
    unsigned magnitude = bits & 0x7fff;
    if (index >= HISTORY_HALF) return magnitude | ((bits & 0x8000) >> 1);
    unsigned code = magnitude >= 0x2c00 ? magnitude - 0x2400 :
        (unsigned)(__builtin_fabsf((float)half) * 32768.f);
    return code | ((bits & 0x8000) >> 2);
}

static inline float historySample(unsigned index, unsigned code) {
    unsigned magnitude = code & 0x1fff;
    uint16_t bits;
    if (index >= HISTORY_HALF) bits = (code & 0x3fff) | ((code & 0x4000) << 1);
    else if (magnitude < 2048) return magnitude * ((code & 0x2000) ? -0x1p-15f : 0x1p-15f);
    else bits = (magnitude + 0x2400) | ((code & 0x2000) << 2);
    __fp16 half;
    memcpy(&half, &bits, sizeof half);
    return half;
}

// Use two 16-bit cells only when the field straddles the boundary. All
// storage is zero-initialized at startup and has a single audio owner.
static inline unsigned historyBit(unsigned index) {
    return 14 * index + (index < HISTORY_HALF ? 0 : index - HISTORY_HALF);
}

static inline uint32_t historyPair(const __fp16 *p, unsigned crosses) {
    uint16_t lo, hi = 0;
    memcpy(&lo, p, 2);
    if (crosses) memcpy(&hi, p + 1, 2);
    return lo | ((uint32_t)hi << 16);
}

static inline float historyRead(const __fp16 *buffer, unsigned index) {
    unsigned bit = historyBit(index), shift = bit & 15, width = index < HISTORY_HALF ? 14 : 15;
    uint32_t pair = historyPair(buffer + bit / 16, shift + width > 16);
    return historySample(index, (pair >> shift) & ((1u << width) - 1));
}

static inline void historyWrite(__fp16 *buffer, unsigned index, float value) {
    unsigned bit = historyBit(index), shift = bit & 15, width = index < HISTORY_HALF ? 14 : 15;
    unsigned crosses = shift + width > 16;
    __fp16 *p = buffer + bit / 16;
    uint32_t pair = historyPair(p, crosses), mask = ((1u << width) - 1) << shift;
    pair = (pair & ~mask) | (((uint32_t)historyCode(index, value) << shift) & mask);
    uint16_t lo = pair, hi = pair >> 16;
    memcpy(p, &lo, 2);
    if (crosses) memcpy(p + 1, &hi, 2);
}
