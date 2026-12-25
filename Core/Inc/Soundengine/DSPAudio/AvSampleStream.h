/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "Soundengine/DSPAudio/AvSample.h"

enum { ASP_STREAM_LIMIT = 2 };

typedef struct {
    void *contexts[ASP_STREAM_LIMIT + 1];  /* Last handle is for loading starts. */
    AvSampleResult (*open)(void *context, const char *name);
    void (*close)(void *context);
    AvSampleRead read;
} AvStreamIO;

typedef struct {
    unsigned active, usedBytes, minimumFrames, underruns, rejected;
} AvStreamStats;

void av_stream_set_io(const AvStreamIO *io);
void av_stream_request(const char *name, unsigned trim);
void av_stream_cancel_request(void);
void av_stream_card_removed(void);
int av_stream_result(const char *name, unsigned trim, AvSampleResult *result);
void av_stream_service(void);
int av_stream_can_browse(void);
void av_stream_bind(unsigned channel, const char *name, unsigned trim);
int av_stream_matches(unsigned channel, const char *name, unsigned trim);
void av_stream_preview(unsigned channel, const char *name, unsigned trim);
void av_stream_keep_preview(unsigned channel);
AvStreamStats av_stream_stats(void);
