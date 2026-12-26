/* SPDX-License-Identifier: GPL-3.0-only */
#include "Soundengine/DSPAudio/AvSampleStream.h"
#include "Soundengine/DSPAudio/AvWave.h"
#include "Soundengine/config.h"
#include "Parameters.h"
#if LXR_CPU_PROFILE
#include "main.h"
#include "Soundengine/Soundengine.h"
#endif
#if defined(FREAKIT_SAFE4) && defined(STM32F765xx)
#include "Preset/AvSampleBrowser.h"
#endif
#include <math.h>
#include <string.h>

enum { CHANNELS = 6, STARTS = CHANNELS + ASP_STREAM_LIMIT + 3, CHUNK = 1024,
       PAGES = ASP_PCM_BYTES / (2 * CHUNK),
#ifdef FREAKIT_SAFE
       /* One stream. Prepare the attack before publishing a new binding. */
       PRIME = 8, WARM = 8,
#else
       PRIME = 2, WARM = 5,
#endif
       SHORT_PAGES = 8,
       PREPARE_HANDLE = ASP_STREAM_LIMIT };

typedef struct {
    char name[ASP_ROOT_LENGTH];
#ifdef FREAKIT_DESKTOP_RACK
    uint8_t trim;
    AvWave wave;
    unsigned start;
#else
    AvWave wave;
    unsigned trim, start;
#endif
} SampleStart;

typedef struct {
#ifdef FREAKIT_DESKTOP_RACK
    uint16_t start, count;
    unsigned position, touched;
#else
    unsigned start, position, touched;
    uint16_t count;
#endif
} SamplePage;

#include "AvPlayback.h"

static SampleStart starts[STARTS];
static SamplePage pages[PAGES]; /* start is one-based, zero means free. */
#ifdef FREAKIT_DESKTOP_RACK
// DMA targets raw bytes in SRAM. Only the CPU touches these decoded
// samples. Keep the exact same page indices, pinning and refill policy.
enum { FAST_PAGES = 3 };
_Static_assert(PAGES == 26 && STARTS <= UINT16_MAX && CHUNK <= UINT16_MAX, "Check page geometry");
static int16_t pcm[PAGES - FAST_PAGES][CHUNK];
static int16_t fastPcm[FAST_PAGES][CHUNK]
#if defined(STM32F765xx)
    __attribute__((section(".dtcmz")))
#endif
;
static inline int16_t *pageData(unsigned page)
{
    return page < FAST_PAGES ? fastPcm[page] : pcm[page - FAST_PAGES];
}
#else
static int16_t pcm[PAGES][CHUNK];
static inline int16_t *pageData(unsigned page) { return pcm[page]; }
#endif
static unsigned bound[CHANNELS], preview, previewVoice, heard, candidate, candidatePage;
static SampleVoice voices[CHANNELS];
static AvStreamIO io;
static unsigned warmPending;
static unsigned clockTick, requestedTrim, completedTrim;
static unsigned minimumFrames = UINT32_MAX, underruns, rejected;
static char requested[ASP_ROOT_LENGTH], completed[ASP_ROOT_LENGTH];
static AvSampleResult result;
static struct { unsigned start, channel; } readers[ASP_STREAM_LIMIT];

static unsigned min(unsigned a, unsigned b) { return a < b ? a : b; }

void av_stream_set_io(const AvStreamIO *driver) { io = *driver; }

static int findPage(unsigned start, unsigned position)
{
    for (unsigned i = 0; i < PAGES; ++i)
        if (pages[i].start == start && pages[i].position == position) return (int)i;
    return -1;
}

static int isBound(unsigned start)
{
    if (start == preview || start == candidate) return 1;
    for (unsigned ch = 0; ch < CHANNELS; ++ch) if (bound[ch] == start) return 1;
    return 0;
}

static int isPlaying(unsigned start)
{
    for (unsigned ch = 0; ch < CHANNELS; ++ch)
        if (voices[ch].active && voices[ch].start == start) return 1;
    return 0;
}

static unsigned coverage(const SampleVoice *voice)
{
    for (unsigned end = voice->position, n = 0; ; ++n) {
        const unsigned begin = starts[voice->start-1].start;
        if (end >= voice->end || n == PAGES) return end - voice->position;
        const unsigned position = begin + ((end - begin) / CHUNK) * CHUNK;
        const int page = findPage(voice->start, position);
        if (page < 0 || position + pages[page].count <= end) return end - voice->position;
        end = min(position + pages[page].count, voice->end);
    }
}

static unsigned activeStreams(void);

/* Short files can stay in RAM alongside a long stream. While switching
   files or browsing, fall back to the guaranteed primed onsets. */
static unsigned attackPages(unsigned id)
{
    const SampleStart *sample = &starts[id-1];
    return sample->wave.frames - sample->start <= SHORT_PAGES * CHUNK ? SHORT_PAGES : WARM;
}
static int canWarm(void)
{
    if (preview || candidate || *requested) return 0;
    unsigned count = 0;
    for (unsigned i = 0; i < CHANNELS; ++i) {
        if (voices[i].active && voices[i].start != bound[i]) return 0;
        count += bound[i] != 0;
    }
    return count && count <= ASP_STREAM_LIMIT;
}

static int pinned(const SamplePage *page, unsigned horizon, int warm)
{
    const unsigned start = page->start;
    const unsigned attack = (warm ? attackPages(start) : PRIME) * CHUNK;
    if (page->position - starts[start-1].start < attack && isBound(start)) return 1;
    for (unsigned ch = 0; ch < CHANNELS; ++ch) {
        const SampleVoice *voice = &voices[ch];
        if (voice->active && voice->start == start &&
            page->position + page->count > voice->position &&
            page->position < min(voice->end, voice->position + horizon)) return 1;
    }
    return 0;
}

static unsigned refillTarget(void)
{
    /* Six primed starts leave fourteen pages. Keep four available for the
       preview and its replacement while browsing, plus any partial pages. */
    const int browsing = preview || candidate || *requested;
    if (activeStreams() > 1) {
        if (browsing) return 3 * CHUNK;
        if (canWarm()) {
            for (unsigned i = 0; i < CHANNELS; ++i) {
                const SampleVoice *v = &voices[i];
                if (v->active && v->streaming && attackPages(v->start) == SHORT_PAGES &&
                    coverage(v) == v->end - v->position) return 8 * CHUNK;
            }
        }
        return 4 * CHUNK;
    }
#ifdef FREAKIT_SAFE
    return (browsing ? 6 : 14) * CHUNK;
#else
    return (browsing ? 6 : 8) * CHUNK;
#endif
}

static int reservePage(void)
{
    int oldest = -1;
    const unsigned horizon = refillTarget();
    const int warm = canWarm();
    for (unsigned i = 0; i < PAGES; ++i) {
        if (!pages[i].start) return (int)i;
        if (!pinned(&pages[i], horizon, warm) && (oldest < 0 || (int)(pages[i].touched - pages[oldest].touched) < 0))
            oldest = (int)i;
    }
    return oldest;
}

static void closeReader(unsigned index)
{
    if (readers[index].start) io.close(io.contexts[index]);
    readers[index].start = 0;
}

static unsigned reserveStart(void)
{
    for (unsigned i = 1; i <= STARTS; ++i) if (!starts[i-1].name[0]) return i;
    for (unsigned i = 1; i <= STARTS; ++i) {
        if (!isBound(i) && !isPlaying(i)) {
            for (unsigned j = 0; j < PAGES; ++j) if (pages[j].start == i) pages[j].start = 0;
            for (unsigned j = 0; j < ASP_STREAM_LIMIT; ++j)
                if (readers[j].start == i) closeReader(j);
            starts[i-1].name[0] = 0;
            return i;
        }
    }
    return 0;
}

void av_sample_reset_voice(unsigned channel)
{
    if (channel < CHANNELS) voices[channel].active = 0;
}

void av_sample_cancel_preview(void) { preview = heard = 0; }

void av_stream_cancel_request(void)
{
    if (candidate) {
        io.close(io.contexts[PREPARE_HANDLE]);
        for (unsigned i = 0; i < PAGES; ++i) if (pages[i].start == candidate) pages[i].start = 0;
        starts[candidate-1].name[0] = 0;
        candidate = 0;
    }
    requested[0] = completed[0] = 0;
}

void av_stream_card_removed(void)
{
    if (!io.close) return;
    av_stream_cancel_request();
    av_sample_cancel_preview();
    for (unsigned i = 0; i < ASP_STREAM_LIMIT; ++i) closeReader(i);
    memset(voices, 0, sizeof voices);
    memset(bound, 0, sizeof bound);
    warmPending = 0;
    memset(starts, 0, sizeof starts);
    memset(pages, 0, sizeof pages);
}

void av_stream_request(const char *name, unsigned trim)
{
    if (!av_sample_valid_name(name) ||
        (trim == requestedTrim && !strcmp(requested, name))) return;
    av_stream_cancel_request();
    strcpy(requested, name);
    requestedTrim = trim;
}

int av_stream_result(const char *name, unsigned trim, AvSampleResult *out)
{
    if (!*completed || completedTrim != trim || strcmp(name, completed)) return 0;
    *out = result;
    return 1;
}

static void finish(AvSampleResult status)
{
    if (candidate) {
        io.close(io.contexts[PREPARE_HANDLE]);
        if (status != ASP_OK) {
            for (unsigned i = 0; i < PAGES; ++i) if (pages[i].start == candidate) pages[i].start = 0;
            starts[candidate-1].name[0] = 0;
        }
        candidate = 0;
    }
    strcpy(completed, requested);
    completedTrim = requestedTrim;
    requested[0] = 0;
    result = status;
}

static unsigned readyStart(const char *name, unsigned trim)
{
    if (!name || !*name) return 0;
    for (unsigned id = 1; id <= STARTS; ++id) {
        const SampleStart *sample = &starts[id-1];
        if (id == candidate || sample->trim != trim || strcmp(sample->name, name)) continue;
        unsigned i = 0;
        for (; i < PRIME && sample->start + i*CHUNK < sample->wave.frames; ++i)
            if (findPage(id, sample->start + i*CHUNK) < 0) break;
        if (i == PRIME || sample->start + i*CHUNK >= sample->wave.frames) return id;
    }
    return 0;
}

int av_sample_ready(const char *name) { return readyStart(name, 0) != 0; }

int av_stream_matches(unsigned channel, const char *name, unsigned trim)
{
    const unsigned id = bound[channel];
    return id && starts[id-1].trim == trim && !strcmp(starts[id-1].name, name);
}

void av_stream_bind(unsigned channel, const char *name, unsigned trim)
{
    const unsigned id = readyStart(name, trim);
    /* Keep playing from the old trim until the new one is ready, but do
       not use a previous file for a newly loaded kit. */
    if (bound[channel] != id && (id || strcmp(starts[bound[channel]-1].name, name))) {
        bound[channel] = id;
        warmPending = 1;
    }
}

void av_stream_preview(unsigned channel, const char *name, unsigned trim)
{
    preview = readyStart(name, trim);
    previewVoice = channel;
    heard = 0;
}

int av_sample_heard(unsigned channel, const char *name)
{
    return heard && preview && channel == previewVoice && !strcmp(name, starts[preview-1].name);
}

void av_stream_keep_preview(unsigned channel)
{
    if (preview && channel == previewVoice) {
        bound[channel] = preview;
        warmPending = 1;
    }
}

static int fillPage(unsigned id, unsigned position, unsigned handle)
{
    const int page = reservePage();
    if (page < 0) return 0;
    pages[page].start = 0;
    const AvWave *wave = &starts[id-1].wave;
    unsigned length = min(wave->frames - position, CHUNK);
    for (unsigned n = 0; n < length;) {
#if defined(FREAKIT_SAFE4) && defined(STM32F765xx)
        /* Only the unpublished PCM page may be interrupted, never publication. */
        av_page_begin();
#endif
        const unsigned read = av_wave_read(wave, io.read, io.contexts[handle],
                                          position+n, pageData(page)+n, length-n);
#if defined(FREAKIT_SAFE4) && defined(STM32F765xx)
        av_page_active = 0;
#endif
        if (!read) return -1;
        n += read;
    }
    /* Audio can run while the foreground waits for DMA. A page is only
       visible when complete, and it belongs to a file/start and absolute
       position. A late read therefore cannot replace the start of a hit. */
    pages[page] = (SamplePage){ .start = id, .position = position, .touched = ++clockTick, .count = length };
    return 1;
}

static unsigned activeStreams(void)
{
    unsigned count = 0;
    for (unsigned ch = 0; ch < CHANNELS; ++ch)
        count += voices[ch].active && voices[ch].streaming;
    return count;
}

static int playbackReader(unsigned channel, unsigned id)
{
    unsigned handle;
    for (handle = 0; handle < ASP_STREAM_LIMIT; ++handle)
        if (readers[handle].start && readers[handle].channel == channel) break;
    if (handle == ASP_STREAM_LIMIT)
        for (handle = 0; handle < ASP_STREAM_LIMIT; ++handle) {
            const SampleVoice *previous = &voices[readers[handle].channel];
            if (!readers[handle].start || !previous->active || !previous->streaming) break;
        }
    if (handle == ASP_STREAM_LIMIT) return -1;
    if (readers[handle].start != id) {
        closeReader(handle);
        if (io.open(io.contexts[handle], starts[id-1].name) != ASP_OK) return -1;
        readers[handle].start = id;
        readers[handle].channel = channel;
    }
    return (int)handle;
}

static unsigned remainingTime(const SampleVoice *voice, unsigned frames)
{
    unsigned effective = voice->step;
    if (voice->age < voice->pitchLength && voice->sweep > 0.f)
        effective = (unsigned)(effective*(1.f + voice->sweep));
    return (unsigned)((frames * (uint64_t)PHASE_ONE) / effective);
}

static unsigned nextRefill(unsigned target, unsigned *position)
{
    unsigned selected = CHANNELS, closest = UINT32_MAX;
    for (unsigned ch = 0; ch < CHANNELS; ++ch) {
        const SampleVoice *voice = &voices[ch];
        if (!voice->active || !voice->streaming || voice->failed) continue;
        const unsigned frames = coverage(voice);
        if (voice->position + frames >= voice->end) continue;
        minimumFrames = min(minimumFrames, frames);
        if (frames >= target) continue;
        const unsigned remaining = remainingTime(voice, frames);
        if (remaining < closest) {
            closest = remaining;
            selected = ch;
            const unsigned origin = starts[voice->start-1].start;
            *position = origin + ((voice->position + frames - origin) / CHUNK) * CHUNK;
        }
    }
    return selected;
}

int av_stream_can_browse(void)
{
    unsigned position;
    return nextRefill(2 * CHUNK, &position) == CHANNELS;
}

/* Spread optional read-ahead over idle control ticks. A failed
   speculative read must never stop playback or create a retry loop. */
static void warmAttacks(void)
{
    warmPending = 0;
    if (!canWarm()) return;
    for (unsigned n = PRIME; n < SHORT_PAGES; ++n) {
        for (unsigned ch = 0; ch < CHANNELS; ++ch) {
            const unsigned id = bound[ch];
            if (!id || n >= attackPages(id)) continue;
            const SampleStart *sample = &starts[id-1];
            const unsigned pos = sample->start + n * CHUNK;
            if (pos >= sample->wave.frames || findPage(id, pos) >= 0) continue;
            const int handle = playbackReader(ch, id);
            if (handle < 0) return;
            if (fillPage(id, pos, handle) > 0) warmPending = 1;
            else closeReader(handle);
            return;
        }
    }
}

void av_stream_service(void)
{
    if (!io.read) return;
    unsigned position;
    /* Allocate larger read-ahead to a single voice. Limit total live
       look-ahead when two streams, six starts and a preview share the pool. */
    for (unsigned n = 0; n < ASP_STREAM_LIMIT; ++n) {
        const unsigned target = refillTarget();
        const unsigned channel = nextRefill(target, &position);
        if (channel == CHANNELS) break;
        SampleVoice *voice = &voices[channel];
        const unsigned id = voice->start;
        const int handle = playbackReader(channel, id);
        if (!voice->active || voice->start != id) continue;
        const int filled = handle < 0 ? -1 : fillPage(id, position, handle);
        if (filled < 0) {
            if (voice->start == id) voice->failed = 1;
            if (handle >= 0) closeReader(handle);
        }
        if (!filled) break;
    }

    if (!*requested) {
        if (warmPending && !preview && !activeStreams()) warmAttacks();
        return;
    }
    if (!av_stream_can_browse()) return;
    if (!candidate) {
        if (readyStart(requested, requestedTrim)) { finish(ASP_OK); return; }
        const unsigned slot = reserveStart();
        if (!slot) { finish(ASP_MEMORY); return; }
        void *ctx = io.contexts[PREPARE_HANDLE];
        AvSampleResult status = io.open(ctx, requested);
        if (status != ASP_OK) { finish(status); return; }
        candidate = slot;
        candidatePage = 0;
        SampleStart *sample = &starts[candidate-1];
        status = av_wave_open(&sample->wave, io.read, ctx);
        if (status != ASP_OK) { finish(status); return; }
        sample->trim = requestedTrim;
        sample->start = (unsigned)((uint64_t)(sample->wave.frames-1)*requestedTrim/127);
        strcpy(sample->name, requested);
    }
    if (!av_stream_can_browse()) return;
    const SampleStart *sample = &starts[candidate-1];
    const unsigned begin = sample->start + candidatePage * CHUNK;
    if (candidatePage == PRIME || begin >= sample->wave.frames) { finish(ASP_OK); return; }
    const int filled = fillPage(candidate, begin, PREPARE_HANDLE);
    if (filled < 0) finish(ASP_IO);
    else if (filled) ++candidatePage;
}

AvStreamStats av_stream_stats(void)
{
    unsigned used = 0;
    for (unsigned i = 0; i < PAGES; ++i) used += pages[i].start != 0;
    return (AvStreamStats){activeStreams(), used * CHUNK * 2,
        minimumFrames == UINT32_MAX ? 0 : minimumFrames, underruns, rejected};
}

#if LXR_CPU_PROFILE && EURORACK_MODULE
void diag_streams(DiagEvent *e, const uint8_t *kit)
{
    unsigned n = 0;
    for (unsigned ch = 0; ch < CHANNELS && n < DIAG_STREAMS; ++ch) {
        const SampleVoice *v = &voices[ch];
        if (!v->streaming || (!v->active && !(e->starved & (1u << ch)))) continue;
        DiagStream *s = &e->stream[n++];
        s->voice = ch + 1;
        s->pitch = kit[PAR_RACK_VALUES + ch * 32 + ASP_PITCH] & 127;
        s->position = v->position;
        s->buffered = v->active ? coverage(v) : 0;
        memcpy(s->name, starts[v->start-1].name, sizeof s->name - 1);
    }
}
#endif

static void trigger(SampleVoice *voice, const uint8_t *p, unsigned channel, unsigned hit)
{
    const int audition = preview && channel == previewVoice;
    const unsigned id = audition ? preview : bound[channel];
    if (!id || !(hit & 127u)) return;
    const SampleStart *sample = &starts[id-1];
    const unsigned end = (uint32_t)((uint64_t)sample->wave.frames*(p[ASP_END] & 127)/127);
    if (end <= sample->start) return;
    const int streaming = end - sample->start > PRIME * CHUNK;
    if (streaming && !(voice->active && voice->streaming) && activeStreams() >= ASP_STREAM_LIMIT) {
        ++rejected;
        return;
    }
    sample_begin(voice, p, hit, sample->start, end);
    voice->start = id;
    voice->streaming = streaming;
    if (audition) heard = 1;
}

static int readPCM(SampleVoice *voice, unsigned frame, int16_t *value)
{
    int page = voice->page;
    if (page < 0 || pages[page].start != voice->start || frame < pages[page].position ||
        frame - pages[page].position >= pages[page].count) {
        const unsigned begin = starts[voice->start-1].start;
        page = findPage(voice->start, begin + ((frame - begin) / CHUNK)*CHUNK);
        if (page < 0) return 0;
        voice->page = page;
    }
    *value = pageData(page)[frame-pages[page].position];
    return 1;
}

#ifndef FREAKIT_DESKTOP_RACK
static
#endif
void av_sample_render_slot(const uint8_t *p,unsigned channel,unsigned hit,float *out,unsigned count);
void av_sample_render(const uint8_t *kit, unsigned channel, unsigned hit, float *out, unsigned count) {
    av_sample_render_slot(hit ? kit+PAR_RACK_VALUES+channel*32 : NULL,channel,hit,out,count);
}
void av_sample_render_slot(const uint8_t *p,unsigned channel,unsigned hit,float *out,unsigned count)
{
    SampleVoice *voice = &voices[channel];
    if (hit) trigger(voice, p, channel, hit);
    unsigned n = 0;
    if (voice->active) {
        for (; n < count && voice->position < voice->end && voice->age < voice->duration; ++n) {
            int16_t a, b = 0;
            int available = readPCM(voice, voice->position, &a);
            if (available && voice->fraction) {
                const int page = voice->page;
                const unsigned offset = voice->position - pages[page].position + 1;
                if (voice->position + 1 == voice->end) b = a;
                else if (offset < pages[page].count) b = pageData(page)[offset];
                else available = readPCM(voice, voice->position + 1, &b);
            }
            if (available) {
                if (voice->starving) { voice->from = voice->last; voice->ramp = FADE; voice->starving = 0; }
                sample_output(voice, a, b);
            } else {
                if (!voice->starving) {
                    ++underruns; minimumFrames = 0; voice->starving = 1;
#if LXR_CPU_PROFILE && EURORACK_MODULE
                    diagStarved |= 1u << channel;
                    audioCpuProfile.lastAspMs = HAL_GetTick();
#endif
                }
                voice->last *= .625f;
            }
            out[n] = voice->last;
            sample_advance(voice);
        }

    }
    if (n < count) { voice->active = 0; memset(out+n, 0, (count-n)*sizeof *out); }
}
