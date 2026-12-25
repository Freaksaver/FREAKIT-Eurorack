/* SPDX-License-Identifier: GPL-3.0-only */
#include "Soundengine/ReturnSends.h"
#include "Soundengine/config.h"
#include <string.h>

typedef struct { uint8_t pan, send[3]; } Strip;
#define FLAT_STRIPS {{63,{0}}, {63,{0}}, {63,{0}}}
static const Strip defaults[3] = FLAT_STRIPS;
static Strip routes[3] = FLAT_STRIPS, saved[3] = FLAT_STRIPS;
/* Panel changes are consumed at the next audio block. Kit changes also
   invalidate any captured audio without touching the live audio buffers. */
static volatile unsigned revision, kitRevision;
static unsigned appliedRevision, appliedKit;
static Strip block[3] = FLAT_STRIPS;
_Static_assert(sizeof routes + 4 == RETURN_SEND_BYTES, "FXR1 layout");

#ifndef FREAKIT_DESKTOP_AB
static int16_t previous[3][OUTPUT_DMA_SIZE * 2];
#endif
static unsigned captured, outgoing;
static uint16_t incoming[3];

unsigned return_send_get(unsigned source, unsigned dest)
{
    return source < 3 && dest < 3 ? routes[source].send[dest] : 0;
}

unsigned return_send_pan(unsigned bus) { return routes[bus].pan; }
int return_send_set_pan(unsigned bus, unsigned pan)
{
    if (bus >= 3 || pan > 127 || routes[bus].pan == pan) return 0;
    routes[bus].pan = pan;
    ++revision;
    return 1;
}

int return_send_set(unsigned source, unsigned dest, unsigned amount)
{
#ifdef FREAKIT_SAFE
    if (amount) return 0;
#endif
    if (source >= 3 || dest >= 3 || amount > 100 ||
        routes[source].send[dest] == amount) return 0;
    routes[source].send[dest] = amount;
    ++revision;
    return 1;
}

void return_send_saved(void) { memcpy(saved, routes, sizeof saved); }
int return_send_dirty(void) { return memcmp(saved, routes, sizeof saved) != 0; }

void return_send_load(const uint8_t *extension)
{
    Strip next[3];
    memcpy(next, defaults, sizeof next);
    if (extension && !memcmp(extension, "FXR1", 4)) {
        const uint8_t *p = extension + 4;
        for (unsigned s = 0; s < 3; ++s, p += 4) {
            if (p[0] <= 127) next[s].pan = p[0];
            for (unsigned d = 0; d < 3; ++d)
                if (p[1+d] <= 100) next[s].send[d] = p[1+d];
        }
    }
    memcpy(routes, next, sizeof routes);
    ++kitRevision;
    ++revision;
    return_send_saved();
}

unsigned return_send_store(uint8_t *extension)
{
    if (!memcmp(routes, defaults, sizeof routes)) return 0;
    memcpy(extension, "FXR1", 4);
    memcpy(extension + 4, routes, sizeof routes);
    return RETURN_SEND_BYTES;
}

void return_send_prepare(void)
{
    if (appliedRevision == revision) return;
    appliedRevision = revision;
    if (appliedKit != kitRevision) {
        captured = 0;
        appliedKit = kitRevision;
    }
    memcpy(block, routes, sizeof block);
    outgoing = 0;
    memset(incoming, 0, sizeof incoming);
    for (unsigned s = 0; s < 3; ++s) {
        for (unsigned d = 0; d < 3; ++d) {
            unsigned amount = block[s].send[d];
            if (!amount) continue;
            outgoing |= 1u << s;
            incoming[d] += amount;
        }
    }
}

int return_send_incoming(unsigned bus) { return incoming[bus] != 0; }
int return_send_outgoing(unsigned bus) { return (outgoing >> bus) & 1u; }

/* All nine routes use the last completed block. Neither the order of the
   buses nor a reciprocal route can trigger an extra pass through an effect. */
void return_send_feed(int16_t *const inputs[3], unsigned active)
{
#ifdef FREAKIT_DESKTOP_AB
    (void)inputs;
    (void)active;
#else
    unsigned sources = captured & active & outgoing;
    captured = 0;
    for (unsigned d = 0; sources && d < 3; ++d) {
        if (!incoming[d] || !(active & (1u << d))) continue;
        const float scale = 0.75f / (incoming[d] > 100 ? incoming[d] : 100);
        float gain[3];
        for (unsigned s = 0; s < 3; ++s)
            gain[s] = (sources & (1u << s)) ? block[s].send[d] * scale : 0.f;
        if (!(gain[0] || gain[1] || gain[2])) continue;
        for (unsigned i = 0; i < OUTPUT_DMA_SIZE * 2; ++i) {
            float sum = gain[0]*previous[0][i] + gain[1]*previous[1][i] + gain[2]*previous[2][i];
            int sample = sum < -8192.f ? -8192 : sum > 8192.f ? 8192 : (int)sum;
            int mixed = inputs[d][i] + sample;
            inputs[d][i] = mixed < -32768 ? -32768 : mixed > 32767 ? 32767 : mixed;
        }
    }
#endif
}

int return_send_strip(unsigned bus)
{
    return return_send_outgoing(bus) || block[bus].pan != 63;
}

void return_send_tap(unsigned bus, int16_t *wet, unsigned frames, unsigned level)
{
    unsigned pan = block[bus].pan;
    if (pan != 63) {
        const float left = pan > 63 ? (127 - pan) / 64.f : 1.f;
        const float right = pan < 63 ? pan / 63.f : 1.f;
        for (unsigned i = 0; i < frames * 2; i += 2) {
            wet[i] = (int16_t)(wet[i] * left);
            wet[i+1] = (int16_t)(wet[i+1] * right);
        }
    }
#ifdef FREAKIT_DESKTOP_AB
    // Standard rejects all nonzero feedback. Panning above is still active.
    (void)level;
#else
    if (!return_send_outgoing(bus) || !level || frames != OUTPUT_DMA_SIZE) return;
    const float volume = level * 0.01f;
    for (unsigned i = 0; i < frames * 2; ++i)
        previous[bus][i] = (int16_t)(wet[i] * volume);
    captured |= 1u << bus;
#endif
}
