/* SPDX-License-Identifier: GPL-3.0-only */
#include "ReturnMixer.h"
#include "Bridge.h"
#include "Soundengine/config.h"
#include <stdatomic.h>

enum { BUS_COUNT = 3, FIELDS = 4, CENTER = LXR_RETURN_PAN_CENTER,
       BUS_MASK = (1u << BUS_COUNT) - 1, SUPPRESS_VOICE_DRY = 1u << (2 * BUS_COUNT) };
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    _Atomic uint32_t v_settings[BUS_COUNT];
    uint32_t v_controls[BUS_COUNT];
    unsigned v_incoming[BUS_COUNT];
    int16_t v_previousWet[BUS_COUNT][OUTPUT_DMA_SIZE * 2];
    unsigned v_captured;
    _Atomic unsigned v_requestedAudition;
    unsigned v_audition;
} ReturnMixerHostState;
LXR_HOST_STATE(ReturnMixerHostState, ReturnMixer, {
    .v_settings = {CENTER, CENTER, CENTER},
})
#define settings (hostState()->v_settings)
#define controls (hostState()->v_controls)
#define incoming (hostState()->v_incoming)
#define previousWet (hostState()->v_previousWet)
#define captured (hostState()->v_captured)
#define requestedAudition (hostState()->v_requestedAudition)
#define audition (hostState()->v_audition)
#endif






void lxr_mac_publish_fx_returns(const uint8_t *values)
{
    for (unsigned bus = 0; bus < BUS_COUNT; ++bus) {
        uint32_t word = CENTER;
        if (values) {
            const uint8_t *strip = values + FIELDS * bus;
            word = strip[0] > 127 ? 127 : strip[0];
            for (unsigned field = 1; field < FIELDS; ++field) {
                unsigned value = strip[field];
#ifdef FREAKIT_SAFE
                value = 0;
#endif
                word |= (uint32_t)(value > 100 ? 100 : value) << (8 * field);
            }
        }
        atomic_store_explicit(&settings[bus], word, memory_order_release);
    }
}

void LxrReturn_reset(void)
{
    captured = 0;
    lxr_mac_publish_fx_returns(0);
}

static unsigned sendAmount(unsigned source, unsigned destination)
{
    return (controls[source] >> (8 * (destination + 1))) & 255;
}

void lxr_mac_fx_audition(unsigned mutes, unsigned solos, unsigned voiceSolos)
{
    mutes &= BUS_MASK;
    solos &= BUS_MASK;
    const unsigned suppressed = lxr_mac_effective_mutes(mutes, solos) & BUS_MASK;
    const unsigned dry = solos && !voiceSolos ? SUPPRESS_VOICE_DRY : 0;
    atomic_store_explicit(&requestedAudition, suppressed | (mutes << BUS_COUNT) | dry, memory_order_relaxed);
}

int LxrReturn_busAudible(unsigned bus) { return !(audition & (1u << bus)); }
int LxrReturn_voiceDryAudible(void) { return !(audition & SUPPRESS_VOICE_DRY); }

void LxrReturn_prepare(void)
{
    audition = atomic_load_explicit(&requestedAudition, memory_order_relaxed);
    for (unsigned bus = 0; bus < BUS_COUNT; ++bus)
        controls[bus] = atomic_load_explicit(&settings[bus], memory_order_acquire);
    for (unsigned destination = 0; destination < BUS_COUNT; ++destination) {
        incoming[destination] = 0;
        for (unsigned source = 0; source < BUS_COUNT; ++source)
            incoming[destination] += sendAmount(source, destination);
    }
}

int LxrReturn_hasStripEdits(unsigned bus)
{
    return controls[bus] != CENTER;
}

int LxrReturn_hasIncoming(unsigned bus)
{
    return incoming[bus] != 0;
}

void LxrReturn_feed(int16_t *const inputs[BUS_COUNT], unsigned activeBuses)
{
    /* Solo keeps upstream FX feeds available, while manual mute cuts a strip's sends. */
    const unsigned sources = captured & activeBuses & ~(audition >> BUS_COUNT);
    for (unsigned destination = 0; sources && destination < BUS_COUNT; ++destination) {
        if (!(activeBuses & (1u << destination)) || !incoming[destination]) continue;
        float gain[BUS_COUNT];
        const float scale = 0.75f / (incoming[destination] > 100 ? incoming[destination] : 100);
        for (unsigned source = 0; source < BUS_COUNT; ++source)
            gain[source] = (sources & (1u << source)) ? sendAmount(source, destination) * scale : 0.f;

        for (unsigned i = 0; i < OUTPUT_DMA_SIZE * 2; ++i) {
            const float sum = gain[0] * previousWet[0][i] +
                              gain[1] * previousWet[1][i] + gain[2] * previousWet[2][i];
            // Bound recirculated signal even when the effect itself adds gain.
            const int sample = sum < -8192.f ? -8192 : sum > 8192.f ? 8192 : (int)sum;
            const int mixed = inputs[destination][i] + sample;
            inputs[destination][i] = mixed < -32768 ? -32768 : mixed > 32767 ? 32767 : mixed;
        }
    }
    captured = 0;
}

void LxrReturn_tap(unsigned bus, int16_t *wet, unsigned frames, unsigned level)
{
    const uint32_t strip = controls[bus];
    if (strip == CENTER) return;

    const unsigned pan = strip & 255;
    const float left = pan > CENTER ? (127 - pan) / (127.f - CENTER) : 1.f;
    const float right = pan < CENTER ? pan / (float)CENTER : 1.f;
    for (unsigned i = 0; i < frames * 2; i += 2) {
        wet[i] = (int16_t)(wet[i] * left);
        wet[i + 1] = (int16_t)(wet[i + 1] * right);
    }

    // Take all sends after pan and fader, before summing for a mono output jack.
    if (!(strip >> 8) || !level) return;
    const float volume = level * 0.01f;
    for (unsigned i = 0; i < frames * 2; ++i)
        previousWet[bus][i] = (int16_t)(wet[i] * volume);
    captured |= 1u << bus;
}
