/* SPDX-License-Identifier: GPL-3.0-only */
#include "Soundengine/DSPAudio/AvSample.h"
#include "Soundengine/DSPAudio/AvWave.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/config.h"
#include "Parameters.h"
#include "LxrHostState.h"
#include <math.h>
#include <string.h>

enum { VOICES = 6 };

#ifdef LXR_HOST_INSTANCES
enum { ENTRIES = 8, PCM_FRAMES = ASP_PCM_BYTES / 2, MAX_SECONDS_NUM = 1, MAX_SECONDS_DEN = 2 };

typedef struct {
    char name[ASP_ROOT_LENGTH];
    uint64_t fileRevision;
#ifdef FREAKIT_SAFE
    int16_t *samples;
    unsigned frames;
#else
    uint16_t offset, frames;
#endif
    unsigned serial;
} SampleEntry;

#ifdef FREAKIT_SAFE
#include "AvPlayback.h"
typedef struct {
    unsigned entry, serial;
    SampleVoice player;
} HostSampleVoice;
#else
typedef struct {
    unsigned entry, serial, age, end, start, pitchLength;
    AvSampleEdges edges;
    float position, step, pitchSweep, gain;
} SampleVoice;
#endif

typedef struct {
    uint32_t published, readers, preview, heard;
    unsigned serial;
    SampleEntry entries[ENTRIES];
#ifdef FREAKIT_SAFE
    HostSampleVoice voices[VOICES];
#else
    SampleVoice voices[VOICES];
    int16_t pcm[PCM_FRAMES];
#endif
} SampleState;

#ifdef LXR_HOST_INSTANCES
LXR_HOST_STATE(SampleState, AvSample, {0})
#else
static SampleState state;
static SampleState *hostState(void) { return &state; }
#endif

static unsigned readMask(const SampleState *s) { return __atomic_load_n(&s->published, __ATOMIC_SEQ_CST); }
static unsigned beginRead(SampleState *s)
{
    __atomic_add_fetch(&s->readers, 1, __ATOMIC_SEQ_CST);
    return readMask(s);
}
static void endRead(SampleState *s) { __atomic_sub_fetch(&s->readers, 1, __ATOMIC_SEQ_CST); }

#endif

static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c; }

int av_sample_valid_name(const char *name)
{
    if (!name) return 0;
    unsigned n = 0;
    while (n < 8 && name[n] && name[n] != '.') {
        const char c = upper(name[n]);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '~')) return 0;
        ++n;
    }
    return n && name[n] == '.' && upper(name[n+1]) == 'W' && upper(name[n+2]) == 'A' &&
           upper(name[n+3]) == 'V' && name[n+4] == 0;
}

static unsigned nameId(unsigned voice) { return PAR_RACK_VALUES + voice * 32 + ASP_NAME_OFFSET; }

int av_sample_kit_name(const uint8_t *kit, unsigned voice, char name[ASP_ROOT_LENGTH])
{
    name[0] = 0;
    if (!kit || voice >= VOICES || rack_engine(kit, voice) != ASP_ENGINE) return 0;
    memcpy(name, kit + nameId(voice), ASP_ROOT_LENGTH);
    name[ASP_ROOT_LENGTH - 1] = 0;
    if (!av_sample_valid_name(name)) { name[0] = 0; return 0; }
    for (unsigned i = 0; name[i]; ++i) name[i] = upper(name[i]);
    return 1;
}

int av_sample_set_name(uint8_t *kit, unsigned voice, const char *name)
{
    if (!kit || voice >= VOICES || rack_engine(kit, voice) != ASP_ENGINE || !name) return 0;
    if (*name && !av_sample_valid_name(name)) return 0;
    uint8_t *stored = kit + nameId(voice);
    memset(stored, 0, ASP_ROOT_LENGTH);
    for (unsigned i = 0; name[i]; ++i) stored[i] = (uint8_t)upper(name[i]);
    return 1;
}

unsigned av_sample_default(unsigned control)
{
    return control == ASP_PITCH || control == ASP_PITCH_AMOUNT ? 64 :
           control == ASP_END || control == ASP_DECAY ? 127 :
           control == ASP_PITCH_DECAY ? 16 : 0;
}

const char *av_sample_error(AvSampleResult result)
{
    static const char *const errors[] = {"Ready", "Missing WAV", "WAV format", "WAV too long", "Sample RAM full", "SD/read error"};
    return errors[result <= ASP_IO ? result : ASP_IO];
}

#ifdef LXR_HOST_INSTANCES
static int entryFor(const SampleState *s, unsigned mask, const char *name)
{
    while (mask) {
        const unsigned i = (unsigned)__builtin_ctz(mask);
        if (!strcmp(s->entries[i].name, name)) return (int)i;
        mask &= mask - 1;
    }
    return -1;
}

int av_sample_ready(const char *name)
{
    SampleState *s = hostState();
    const unsigned mask = beginRead(s);
    const int ready = name && entryFor(s, mask, name) >= 0;
    endRead(s);
    return ready;
}

static void collect(SampleState *s, const uint8_t *kit)
{
    unsigned keep = 0;
    const unsigned mask = readMask(s);
    for (unsigned voice = 0; voice < VOICES; ++voice) {
        char name[ASP_ROOT_LENGTH];
        if (!av_sample_kit_name(kit, voice, name)) continue;
        const int entry = entryFor(s, mask, name);
        if (entry >= 0) keep |= 1u << entry;
    }
    const unsigned preview = __atomic_load_n(&s->preview, __ATOMIC_ACQUIRE);
    if (preview) keep |= 1u << ((preview & 15u) - 1);
    /* Published entries are immutable. Retired entries cannot be reused until
       all readers of the old published mask have left their audio block. */
    __atomic_store_n(&s->published, mask & keep, __ATOMIC_SEQ_CST);
}

#ifndef FREAKIT_SAFE
static int allocate(SampleState *s, unsigned frames, unsigned *offset)
{
    const unsigned mask = readMask(s);
    if (mask == (1u << ENTRIES) - 1 || __atomic_load_n(&s->readers, __ATOMIC_SEQ_CST)) return -1;
    unsigned base = 0;
    while (base + frames <= PCM_FRAMES) {
        unsigned next = base;
        for (unsigned i = 0; i < ENTRIES; ++i) {
            if (!(mask & (1u << i))) continue;
            const SampleEntry *entry = &s->entries[i];
            if (base < entry->offset + entry->frames && entry->offset < base + frames)
                if (entry->offset + entry->frames > next) next = entry->offset + entry->frames;
        }
        if (base == next) { *offset = base; return __builtin_ctz(~mask); }
        base = next;
    }
    return -1;
}

#else
/* Called on the control thread, after unbinding the instance. */
void av_sample_release_host(void *instance)
{
    SampleState *s = instance;
    for (unsigned i = 0; i < ENTRIES; ++i) free(s->entries[i].samples);
}
#endif

// Host only. Keep the published PCM until the replacement decoded successfully.
AvSampleResult av_sample_load_revision(const uint8_t *kit, const char *name, AvSampleRead read,
                                       void *context, uint64_t revision)
{
    if (!av_sample_valid_name(name)) return ASP_FORMAT;
    SampleState *s = hostState();
    const int old = entryFor(s, readMask(s), name);
    if (old >= 0 && (!revision || s->entries[old].fileRevision == revision)) return ASP_OK;
    AvWave wave;
    AvSampleResult result = av_wave_open(&wave,read,context);
    if (result != ASP_OK) return result;
#ifdef FREAKIT_SAFE
    const unsigned frames = wave.frames;
    collect(s, kit);
    const unsigned mask = readMask(s);
    if (mask == (1u << ENTRIES) - 1 || __atomic_load_n(&s->readers, __ATOMIC_SEQ_CST)) return ASP_MEMORY;
    const unsigned index = __builtin_ctz(~mask);
    int16_t *decoded = malloc((size_t)frames * sizeof *decoded);
    if (!decoded) return ASP_MEMORY;
#else
    if (wave.sourceFrames > wave.rate * MAX_SECONDS_NUM / MAX_SECONDS_DEN) return ASP_TOO_LONG;
    const unsigned frames = wave.frames;
    collect(s,kit);
    unsigned offset;
    const int index = allocate(s, frames, &offset);
    if (index < 0) return ASP_MEMORY;
#endif
#ifndef FREAKIT_SAFE
    int16_t *decoded = s->pcm + offset;
#endif
    for (unsigned written = 0; written < frames;) {
        const unsigned block = av_wave_read(&wave,read,context,written,decoded+written,frames-written);
        if (!block) {
#ifdef FREAKIT_SAFE
            free(decoded);
#endif
            return ASP_IO;
        }
        written += block;
    }
    SampleEntry *entry = &s->entries[index];
#ifdef FREAKIT_SAFE
    free(entry->samples);
#endif
    memset(entry,0,sizeof *entry);
    memcpy(entry->name,name,strlen(name));
#ifdef FREAKIT_SAFE
    entry->samples = decoded;
#else
    entry->offset = offset;
#endif
    entry->frames = frames;
    entry->serial = ++s->serial;
    entry->fileRevision = revision;
    const unsigned retired = old >= 0 ? 1u << old : 0u;
    __atomic_store_n(&s->published, (readMask(s) & ~retired) | (1u << index), __ATOMIC_SEQ_CST);
    return ASP_OK;
}

AvSampleResult av_sample_load(const uint8_t *kit, const char *name, AvSampleRead read, void *context)
{
    return av_sample_load_revision(kit, name, read, context, 0);
}

void av_sample_sync(const uint8_t *kit, AvSampleLoad load)
{
    for (unsigned voice = 0; voice < VOICES; ++voice) {
        char name[ASP_ROOT_LENGTH];
        if (av_sample_kit_name(kit,voice,name) && !av_sample_ready(name)) load(kit,name);
    }
}

void av_sample_preview(unsigned voice, const char *name)
{
    SampleState *s = hostState();
    const unsigned mask = beginRead(s);
    const int i = entryFor(s,mask,name);
    __atomic_store_n(&s->heard,0,__ATOMIC_RELEASE);
    __atomic_store_n(&s->preview,i < 0 ? 0 : (voice << 4) | (unsigned)(i+1),__ATOMIC_RELEASE);
    endRead(s);
}

void av_sample_cancel_preview(void)
{
    SampleState *s = hostState();
    __atomic_store_n(&s->preview,0,__ATOMIC_RELEASE);
    __atomic_store_n(&s->heard,0,__ATOMIC_RELEASE);
}

int av_sample_heard(unsigned voice, const char *name)
{
    SampleState *s = hostState();
    const unsigned mask = beginRead(s);
    const int i = entryFor(s,mask,name);
    const unsigned hit = __atomic_load_n(&s->heard,__ATOMIC_ACQUIRE);
    const int result = i >= 0 && hit == ((voice << 4) | (unsigned)(i+1));
    endRead(s);
    return result;
}

void av_sample_reset_voice(unsigned voice) { memset(&hostState()->voices[voice],0,sizeof hostState()->voices[voice]); }

void av_sample_render(const uint8_t *kit, unsigned voice, unsigned hit, float *out, unsigned count)
{
    SampleState *s = hostState();
#ifdef FREAKIT_SAFE
    HostSampleVoice *v = &s->voices[voice];
#else
    SampleVoice *v = &s->voices[voice];
#endif
    const unsigned mask = beginRead(s);
    const uint8_t *p = kit + PAR_RACK_VALUES + voice * 32;
    if (hit) {
        char name[ASP_ROOT_LENGTH];
        const unsigned preview = __atomic_load_n(&s->preview,__ATOMIC_ACQUIRE);
        const int audition = preview && (preview >> 4) == voice;
        int i = audition ? (int)((preview & 15u)-1) :
                     av_sample_kit_name(kit,voice,name) ? entryFor(s,mask,name) : -1;
        v->serial = 0;
        if (i >= 0 && (mask & (1u << i))) {
            const SampleEntry *entry = &s->entries[i];
#ifdef FREAKIT_SAFE
            unsigned start = (uint64_t)(entry->frames-1)*(p[ASP_START]&127)/127;
            unsigned end = (uint64_t)entry->frames*(p[ASP_END]&127)/127;
            if (end > start && (hit & 127u)) {
                v->entry = i;
                v->serial = entry->serial;
                sample_begin(&v->player, p, hit, start, end);
            }
#else
            const unsigned start = (entry->frames-1) * (unsigned)(p[ASP_START] & 127) / 127;
            unsigned end = entry->frames * (unsigned)(p[ASP_END] & 127) / 127;
            if (end <= start) end = start+1;
            const int pitch = (p[ASP_PITCH] & 127) - 64;
            const int note = (hit >> 8) & 127;
            v->entry = i;
            v->serial = entry->serial;
            v->age = 0;
            v->position = start;
            v->step = exp2f((pitch * (1.f/32.f)) + (note-60) * (1.f/12.f));
            v->end = end;
            v->start = start;
            v->edges = av_sample_edges(p[ASP_ATTACK], p[ASP_DECAY], (float)(end-start));
            v->pitchLength = 1u + (unsigned)(REAL_FS * av_sample_pitch_seconds(p[ASP_PITCH_DECAY]));
            v->pitchSweep = exp2f(((p[ASP_PITCH_AMOUNT] & 127)-64) * (1.f/32.f))-1.f;
            v->gain = (hit & 127u) / 127.f;
#endif
            if (audition && v->serial && (hit & 127u)) __atomic_store_n(&s->heard,preview,__ATOMIC_RELEASE);
        }
    }
    unsigned n = 0;
    if (v->serial && (mask & (1u << v->entry)) && s->entries[v->entry].serial == v->serial) {
#ifdef FREAKIT_SAFE
        SampleVoice *player = &v->player;
        const int16_t *pcm = s->entries[v->entry].samples;
        for (; n < count && player->position < player->end; ++n) {
            unsigned at = player->position;
            sample_output(player, player->start, pcm[at], pcm[at+1 < player->end ? at+1 : at]);
            out[n] = player->last;
            sample_advance(player);
        }
#else
        const int16_t *pcm = s->pcm+s->entries[v->entry].offset;
        for (; n < count && v->position < v->end; ++n) {
            const unsigned at = (unsigned)v->position;
            const float a = pcm[at], b = at+1 < v->end ? pcm[at+1] : a;
            const float gain = v->gain * av_sample_level(v->edges, v->position-v->start, v->end-v->position);
            out[n] = (a+(b-a)*(v->position-at)) * gain * (1.f/32768.f);
            const float sweep = v->age < v->pitchLength ? (1.f-(float)v->age/v->pitchLength)*v->pitchSweep : 0.f;
            v->position += v->step*(1.f+sweep);
            ++v->age;
        }
#endif
    }
#ifdef FREAKIT_SAFE
    if (n < count) v->player.active = 0;
#endif
    if (n < count) { v->serial = 0; memset(out+n,0,(count-n)*sizeof *out); }
    endRead(s);
}

#endif
