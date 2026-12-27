/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* Both sources provide signed PCM at REAL_FS. Advance in fixed point so
   sample position and retrigger fades stay identical on long recordings. */
enum { PHASE_ONE = 65536, FADE = 16 };
typedef struct {
    unsigned start, position, fraction, end, age, pitchLength, step;
    AvSampleEdges edges;
    unsigned ramp;
#ifdef FREAKIT_DESKTOP_RACK
    uint8_t active, streaming, starving, failed;
    int page;
#else
    int active, streaming, starving, failed, page;
#endif
    float sweep, gain, last, from;
} SampleVoice;

static inline void sample_begin(SampleVoice *voice, const uint8_t *p, unsigned hit,
                                unsigned start, unsigned end)
{
    const float previous = voice->active ? voice->last : 0.f;
    const int note = (hit >> 8) & 127;
    int pitch = (p[ASP_PITCH] & 127) - 64;
#ifdef FREAKIT_DESKTOP_RACK
    if (hit>>24) pitch=(int)(hit>>24)-1-64;
#endif
    const float ratio = fmaxf(.0625f, fminf(16.f, exp2f(pitch*(1.f/32.f)+(note-60)*(1.f/12.f))));
    *voice = (SampleVoice){
        .start = start, .position = start, .end = end, .active = 1,
        .step = (unsigned)(ratio*PHASE_ONE+.5f),
        .edges = av_sample_edges(p[ASP_ATTACK], p[ASP_DECAY], (float)(end-start)),
        .pitchLength = 1u+(unsigned)(REAL_FS * av_sample_pitch_seconds(p[ASP_PITCH_DECAY])),
        .sweep = exp2f(((p[ASP_PITCH_AMOUNT] & 127)-64)*(1.f/32.f))-1.f,
        .gain = (hit & 127u)/127.f, .from = previous, .ramp = previous == 0.f ? 0 : FADE,
        .last = previous, .page = -1,
    };
}

static inline void sample_output(SampleVoice *voice, unsigned origin, int16_t a, int16_t b)
{
    const float fraction = (float)voice->fraction/PHASE_ONE;
    const float gain = voice->gain * av_sample_level(voice->edges,
        (voice->position - origin) + fraction, (voice->end - voice->position) - fraction);
    const float value = voice->fraction ? a+(b-a)*((float)voice->fraction/PHASE_ONE) : a;
    float sample = value*gain*(1.f/32768.f);
    if (voice->ramp) sample += (voice->from-sample)*(--voice->ramp*(1.f/FADE));
    voice->last = sample;
}

static inline void sample_advance(SampleVoice *voice)
{
    unsigned step = voice->step;
    if (voice->age < voice->pitchLength && voice->sweep != 0.f) {
        const float sweep = (1.f-(float)voice->age/voice->pitchLength)*voice->sweep;
        step = (unsigned)(step*(1.f+sweep));
    }
    step += voice->fraction;
    voice->position += step >> 16;
    voice->fraction = step & (PHASE_ONE-1);
    ++voice->age;
}
