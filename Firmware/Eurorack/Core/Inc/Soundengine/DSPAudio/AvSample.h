/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

enum {
    ASP_ENGINE = 10, ASP_ROOT_LENGTH = 13, ASP_NAME_OFFSET = 12,
    ASP_PITCH = 0, ASP_START, ASP_END, ASP_ATTACK, ASP_DECAY, ASP_PITCH_AMOUNT, ASP_PITCH_DECAY,
    ASP_CONTROLS, ASP_CUTOFF = ASP_CONTROLS, ASP_RESONANCE, ASP_FILTER, ASP_VOLUME, ASP_PAN, ASP_OUTPUT,
    ASP_PCM_BYTES = 52 * 1024
};

typedef enum { ASP_OK, ASP_MISSING, ASP_FORMAT, ASP_TOO_LONG, ASP_MEMORY, ASP_IO } AvSampleResult;
typedef size_t (*AvSampleRead)(void *context, uint32_t offset, void *data, size_t count);
typedef AvSampleResult (*AvSampleLoad)(const uint8_t *kit, const char *name);
#ifdef __cplusplus
extern "C" {
#endif
// Source-relative slopes keep the envelope aligned to the trim even during a pitch sweep.
// Decay 127 preserves the original one-shot. Overlapping ramps meet at unity.
typedef struct { float rise, fall; } AvSampleEdges;
static inline AvSampleEdges av_sample_edges(unsigned attack, unsigned decay, float span)
{
    float rise = (attack & 127u) / 127.f;
    rise *= rise;
    float fall = (127u - (decay & 127u)) / 127.f;
    const float scale = (rise + fall > 1.f ? rise + fall : 1.f) / span;
    AvSampleEdges edges = { rise > 0.f ? scale/rise : 0.f, fall > 0.f ? scale/fall : 0.f };
    return edges;
}

static inline float av_sample_level(AvSampleEdges edges, float elapsed, float left)
{
    float gain = 1.f;
    if (edges.rise && elapsed * edges.rise < gain) gain = elapsed * edges.rise;
    if (edges.fall && left * edges.fall < gain) gain = left * edges.fall;
    return gain;
}

static inline float av_sample_pitch_seconds(unsigned raw)
{
    const unsigned value = raw & 127u;
    const float extension = value > 63 ? (value-63)*(1.f/64.f) : 0.f;
    return .2f*value/127.f + 1.8f*extension*extension;
}

int av_sample_valid_name(const char *name);
int av_sample_kit_name(const uint8_t *kit, unsigned voice, char name[ASP_ROOT_LENGTH]);
int av_sample_set_name(uint8_t *kit, unsigned voice, const char *name);
unsigned av_sample_default(unsigned control);
AvSampleResult av_sample_load(const uint8_t *kit, const char *name, AvSampleRead read, void *context);
void av_sample_sync(const uint8_t *kit, AvSampleLoad load);
int av_sample_ready(const char *name);
const char *av_sample_error(AvSampleResult result);
void av_sample_preview(unsigned voice, const char *name);
void av_sample_cancel_preview(void);
int av_sample_heard(unsigned voice, const char *name);
void av_sample_reset_voice(unsigned voice);
#ifdef FREAKIT_DESKTOP_RACK
void av_sample_render_slot(const uint8_t *p,unsigned channel,unsigned hit,float *out,unsigned count);
#endif
void av_sample_render(const uint8_t *kit, unsigned voice, unsigned hit, float *out, unsigned count);
AvSampleResult av_sample_host_load(const uint8_t *kit, const char *name);
void av_sample_host_sync(const uint8_t *kit);
#ifdef __cplusplus
}
#endif
