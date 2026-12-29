/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_STANDALONE_SEQUENCER_H
#define LXR_STANDALONE_SEQUENCER_H

#include <stdint.h>

enum {
    LXR_SEQUENCER_TRACKS = 7,
    LXR_SEQUENCER_STEPS = 16,
    LXR_SEQUENCER_DEFAULT_BPM = 160,
    LXR_SEQUENCER_MIN_BPM = 30,
    LXR_SEQUENCER_MAX_BPM = 300
};

typedef struct LxrSequencer LxrSequencer;

LxrSequencer *lxr_sequencer_create(unsigned sampleRate);
void lxr_sequencer_destroy(LxrSequencer *sequencer);
void lxr_sequencer_set_playing(LxrSequencer *sequencer, int playing);
void lxr_sequencer_set_bpm(LxrSequencer *sequencer, unsigned bpm);
void lxr_sequencer_set_step(LxrSequencer *sequencer, unsigned track, unsigned step, int enabled);
void lxr_sequencer_load_pattern(LxrSequencer *sequence, const uint16_t *rows, unsigned bpm);
void lxr_sequencer_reset_pattern(LxrSequencer *sequencer);
unsigned lxr_sequencer_bpm(const LxrSequencer *sequence);
int lxr_sequencer_step(const LxrSequencer *sequencer);

/* Called on the audio thread at the start of each native DSP block. */
unsigned lxr_sequencer_render_step(void *context, uint64_t sample);

#endif
