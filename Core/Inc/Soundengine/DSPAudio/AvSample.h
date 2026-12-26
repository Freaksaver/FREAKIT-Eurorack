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
