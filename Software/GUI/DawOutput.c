/* GPL-3.0-only. Per-instance output buffers; the firmware does not build this file. */
#include "DawOutput.h"
#include "Bridge.h"
#include "LxrHostState.h"
#include "Soundengine/config.h"
#include "Performance/OutputFx.h"
#include "Soundengine/FxBus.h"
#include <string.h>
#include <stdatomic.h>
#include <time.h>

enum { DAW_LANES = (LXR_DAW_BUSES + 1) * 2 };

typedef struct {
    uint64_t requested, routes;
    int requestedHardware, hardware;
    unsigned st1;
    unsigned buses, requestedActive, previousMutes, triggeredWhileStopped;
    LxrMasterFxChain performance;
    float st1Block[OUTPUT_DMA_SIZE * 2];
    LxrOutputFxLane lanes[LXR_MASTER_SLOTS * 2];
    int16_t combHistory[LXR_MASTER_SLOTS * 2 * LXR_HISTORY_SAMPLES];
    int transportStopped;
    _Atomic uint64_t voiceActivity[6];
    _Alignas(4) int16_t stems[LXR_DAW_BUSES - 1][OUTPUT_DMA_SIZE * 2];
} DawOutputHostState;
LXR_HOST_STATE(DawOutputHostState, DawOutput, {0})

void lxr_mac_clear_voice_activity(unsigned mask)
{
    DawOutputHostState *state = hostState();
    for (unsigned voices = mask & 0x3fu; voices; voices &= voices - 1)
        atomic_store_explicit(&state->voiceActivity[__builtin_ctz(voices)], 0, memory_order_relaxed);
}

void lxr_mac_reset_voice_activity(void)
{
    hostState()->triggeredWhileStopped = 0;
    lxr_mac_clear_voice_activity(0x3f);
}

int LxrDaw_activityTransport(int playing)
{
    DawOutputHostState *state = hostState();
    if (state->transportStopped == !playing) return 0;
    state->transportStopped = !playing;
    if (playing) return 0;
    lxr_mac_reset_voice_activity();
    return 1;
}

void LxrDaw_activityTrigger(unsigned voice)
{
    DawOutputHostState *state = hostState();
    if (state->transportStopped) state->triggeredWhileStopped |= 1u << voice;
}

int LxrDaw_voiceHasSignal(unsigned voice, const int16_t *samples, unsigned count)
{
    const DawOutputHostState *state = hostState();
    if (state->transportStopped && !(state->triggeredWhileStopped & (1u << voice))) return 0;
    for (unsigned i = 0; i < count; ++i) {
        /* Roughly -60 dBFS at the desktop mixer output. */
        if (samples[i] >= 64 || samples[i] <= -64) return 1;
    }
    return 0;
}

void LxrDaw_publishActivity(unsigned active, unsigned muted)
{
    DawOutputHostState *state = hostState();
    const unsigned clear = muted & ~state->previousMutes;
    state->previousMutes = muted;
    state->triggeredWhileStopped &= ~muted;
    if (!(active | clear)) return;
    const uint64_t now = active ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;
    for (unsigned voices = active | clear; voices; voices &= voices - 1) {
        const unsigned voice = __builtin_ctz(voices);
        atomic_store_explicit(&state->voiceActivity[voice], (active & (1u << voice)) ? now : 0,
                              memory_order_relaxed);
    }
}

float lxr_mac_voice_activity(unsigned voice)
{
    if (voice >= 6) return 0.f;
    const uint64_t last = atomic_load_explicit(&hostState()->voiceActivity[voice], memory_order_relaxed);
    if (!last) return 0.f;
    const uint64_t elapsed = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - last;
    const uint64_t decay = 110000000;
    return elapsed < decay ? 1.f - (float)elapsed / (float)decay : 0.f;
}

void lxr_mac_daw_routing(uint64_t routes, int hardware, unsigned active)
{
    DawOutputHostState *state = hostState();
    state->requested = routes;
    state->requestedHardware = hardware;
    state->requestedActive = active;
}

/* Ducking is prepared before beginBlock snapshots the routing. */
int LxrDaw_directStem(unsigned source)
{
    const unsigned bus = (hostState()->requested >> (source * 4)) & 15u;
    return bus && bus < LXR_DAW_BUSES;
}

void LxrDaw_beginBlock(const uint8_t *kit, unsigned stereoPairs)
{
    DawOutputHostState *state = hostState();
    state->routes = state->requested;
    state->hardware = state->requestedHardware;
    state->buses = 0;
    if (state->st1 && !(stereoPairs & 1u))
        lxr_master_fx_clear_pair(state->lanes, 2, 0);
    state->st1 = stereoPairs & 1u;
    if (state->st1) {
        state->performance.combHistory = state->combHistory;
        lxr_master_fx_prepare(&state->performance, kit, state->lanes, 2);
    }
    for (uint64_t routes = state->routes; routes; routes >>= 4) {
        const unsigned bus = routes & 15u;
        if (bus && bus < LXR_DAW_BUSES && !(state->buses & (1u << bus))) {
            state->buses |= 1u << bus;
            memset(state->stems[bus - 1], 0, sizeof(state->stems[0]));
        }
    }
}

void LxrDaw_target(unsigned source, int16_t **first, int16_t **second)
{
    DawOutputHostState *state = hostState();
    const unsigned bus = (state->routes >> (source * 4)) & 15u;
    if (bus && bus < LXR_DAW_BUSES) *first = *second = state->stems[bus - 1];
}

void LxrDaw_resetPerformanceFx(void)
{
    DawOutputHostState *state = hostState();
    state->performance = (LxrMasterFxChain){0};
    memset(state->lanes, 0, sizeof(state->lanes));
}

const float *LxrDaw_renderSt1(const int16_t *input)
{
    DawOutputHostState *state = hostState();
    if (!state->st1 || !lxr_master_fx_active(&state->performance)) return NULL;
    lxr_master_fx_render_st1(&state->performance, state->lanes, input, state->st1Block);
    return state->st1Block;
}

const float *LxrDaw_currentSt1(void)
{
    DawOutputHostState *state = hostState();
    return state->st1 && lxr_master_fx_active(&state->performance) ? state->st1Block : NULL;
}

unsigned LxrDaw_readFrame(float *frame, const int16_t *st1, const int16_t *st2, unsigned cursor)
{
    DawOutputHostState *state = hostState();
    const unsigned sample = cursor * 2;
    float pairs[DAW_LANES] = {
        st1[sample] / 32768.f, st1[sample + 1] / 32768.f,
        st2[sample] / 32768.f, st2[sample + 1] / 32768.f
    };
    for (unsigned buses = state->buses; buses; buses &= buses - 1) {
        const unsigned bus = __builtin_ctz(buses);
        pairs[2 * bus + 2] = state->stems[bus - 1][sample] / 32768.f;
        pairs[2 * bus + 3] = state->stems[bus - 1][sample + 1] / 32768.f;
    }
    /* Process only St1 before folding St2 and independent DAW stems. */
    if (state->st1 && lxr_master_fx_active(&state->performance)) {
        pairs[0] = state->st1Block[sample];
        pairs[1] = state->st1Block[sample + 1];
    }
    memset(frame, 0, LXR_DAW_BUSES * 2 * sizeof(*frame));
    const unsigned destinations = (state->hardware ? 6u : state->buses) & state->requestedActive;
    for (unsigned mask = 3u | (state->buses << 1); mask; mask &= mask - 1) {
        const unsigned pair = __builtin_ctz(mask);
        const unsigned bus = state->hardware ? pair + 1 : pair < 2 ? 0 : pair - 1;
        const unsigned left = (destinations & (1u << bus)) ? bus * 2 : 0;
        frame[left] += .5f * pairs[2 * pair];
        frame[left + 1] += .5f * pairs[2 * pair + 1];
    }
    return destinations;
}
