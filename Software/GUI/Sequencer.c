/* SPDX-License-Identifier: GPL-3.0-only */
#include "Sequencer.h"

#include <stdatomic.h>
#include <stdlib.h>

struct LxrSequencer {
    uint64_t stepPeriod;
    _Atomic unsigned transport, bpm;
    _Atomic unsigned columns[LXR_SEQUENCER_STEPS];
    _Atomic uint64_t playhead;
    /* Audio thread only, so the clock survives a kit reload and render buffer sizes. */
    unsigned renderedTransport, currentStep;
    uint64_t lastSample, phase;
};

LxrSequencer *lxr_sequencer_create(unsigned sampleRate)
{
    if (!sampleRate) return NULL;
    LxrSequencer *sequence = malloc(sizeof(*sequence));
    if (!sequence) return NULL;
    sequence->stepPeriod = 15ull * sampleRate; // Sixteenth notes: 60 seconds / 4.
    atomic_init(&sequence->transport, 0);
    atomic_init(&sequence->bpm, LXR_SEQUENCER_DEFAULT_BPM);
    for (unsigned step = 0; step < LXR_SEQUENCER_STEPS; ++step) atomic_init(&sequence->columns[step], 0);
    atomic_init(&sequence->playhead, 0);
    sequence->renderedTransport = sequence->currentStep = 0;
    sequence->lastSample = sequence->phase = 0;
    return sequence;
}

void lxr_sequencer_destroy(LxrSequencer *sequence) { free(sequence); }

void lxr_sequencer_set_playing(LxrSequencer *sequence, int playing)
{
    /* The main thread is the sole writer. The generation distinguishes a
       Stop/Play pair even if both arrive before the next audio block. */
    const unsigned prior = atomic_load_explicit(&sequence->transport, memory_order_relaxed);
    if ((prior & 1u) == (unsigned)(playing != 0)) return;
    atomic_store_explicit(&sequence->transport, ((prior + 2u) & ~1u) | (playing != 0), memory_order_release);
}

void lxr_sequencer_set_bpm(LxrSequencer *sequence, unsigned bpm)
{
    if (bpm < LXR_SEQUENCER_MIN_BPM) bpm = LXR_SEQUENCER_MIN_BPM;
    if (bpm > LXR_SEQUENCER_MAX_BPM) bpm = LXR_SEQUENCER_MAX_BPM;
    atomic_store_explicit(&sequence->bpm, bpm, memory_order_relaxed);
}

void lxr_sequencer_set_step(LxrSequencer *sequence, unsigned track, unsigned step, int enabled)
{
    if (track >= LXR_SEQUENCER_TRACKS || step >= LXR_SEQUENCER_STEPS) return;
    const unsigned gate = 1u << track;
    if (enabled) atomic_fetch_or_explicit(&sequence->columns[step], gate, memory_order_relaxed);
    else atomic_fetch_and_explicit(&sequence->columns[step], ~gate, memory_order_relaxed);
}

void lxr_sequencer_load_pattern(LxrSequencer *sequence, const uint16_t *rows, unsigned bpm)
{
    /* Publish a complete trigger mask per step. The audio thread owns transport
       and phase and can never see a partially updated chord. */
    for (unsigned step = 0; step < LXR_SEQUENCER_STEPS; ++step) {
        unsigned mask = 0;
        for (unsigned track = 0; track < LXR_SEQUENCER_TRACKS; ++track)
            mask |= ((rows[track] >> step) & 1u) << track;
        atomic_store_explicit(&sequence->columns[step], mask, memory_order_relaxed);
    }
    lxr_sequencer_set_bpm(sequence, bpm);
}

void lxr_sequencer_reset_pattern(LxrSequencer *sequence)
{
    for (unsigned step = 0; step < LXR_SEQUENCER_STEPS; ++step)
        atomic_store_explicit(&sequence->columns[step], 0, memory_order_relaxed);
}

unsigned lxr_sequencer_bpm(const LxrSequencer *sequence)
{
    return atomic_load_explicit(&sequence->bpm, memory_order_relaxed);
}

int lxr_sequencer_step(const LxrSequencer *sequence)
{
    const unsigned transport = atomic_load_explicit(&sequence->transport, memory_order_acquire);
    const uint64_t playhead = atomic_load_explicit(&sequence->playhead, memory_order_acquire);
    return (transport & 1u) && transport == (unsigned)(playhead >> 32) ? (int)(playhead & 15u) : -1;
}

unsigned lxr_sequencer_render_step(void *context, uint64_t sample)
{
    LxrSequencer *sequence = context;
    const unsigned transport = atomic_load_explicit(&sequence->transport, memory_order_acquire);
    if (!(transport & 1u)) return 0;
    if (transport != sequence->renderedTransport) {
        sequence->renderedTransport = transport;
        sequence->currentStep = 0;
        sequence->phase = 0;
    } else {
        const unsigned bpm = atomic_load_explicit(&sequence->bpm, memory_order_relaxed);
        sequence->phase += (sample - sequence->lastSample) * bpm;
        sequence->lastSample = sample;
        if (sequence->phase < sequence->stepPeriod) return 0;
        sequence->currentStep = (sequence->currentStep + sequence->phase / sequence->stepPeriod) % LXR_SEQUENCER_STEPS;
        sequence->phase %= sequence->stepPeriod;
    }
    sequence->lastSample = sample;
    atomic_store_explicit(&sequence->playhead, ((uint64_t)transport << 32) | sequence->currentStep, memory_order_release);
    return atomic_load_explicit(&sequence->columns[sequence->currentStep], memory_order_relaxed);
}
