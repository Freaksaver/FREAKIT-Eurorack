/* SPDX-License-Identifier: GPL-3.0-only */
#if defined(FREAKIT_EURO_RAM) && !defined(LXR_HOST_INSTANCES)
#include "Performance/ForegroundScratch.h"
#endif
#include "Soundengine/DSPAudio/AvWave.h"
#if defined(FREAKIT_DESKTOP_RACK) && !defined(LXR_HOST_INSTANCES) && !defined(FREAKIT_EURO_RAM)
#include "IO/DesktopWork.h"
#define DESKTOP_DECODE
#endif
#include "Soundengine/config.h"
#if defined(STM32F765xx) && EURORACK_MODULE
#include "Preset/AvSampleBrowser.h"
#endif
#include <math.h>
#include <string.h>

static uint16_t le16(const uint8_t *p) { return p[0] | ((uint16_t)p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return le16(p) | ((uint32_t)le16(p+2) << 16); }

static float decode(const uint8_t *p, unsigned bytes)
{
    if (bytes == 2) return (int16_t)le16(p) / 32768.f;
    if (bytes == 3) {
        const int32_t n = le16(p) | ((int32_t)p[2] << 16);
        return (n & 0x800000 ? n - 0x1000000 : n) / 8388608.f;
    }
    const uint32_t bits = le32(p);
    if ((bits & 0x7f800000u) == 0x7f800000u) return 0.f;
    float v;
    memcpy(&v, &bits, sizeof v);
    return fmaxf(-1.f, fminf(1.f, v));
}

static float decodeFrame(const AvWave *wave, const uint8_t *p)
{
    const float left = decode(p, wave->bytes);
    return wave->channels == 1 ? left : .5f*(left+decode(p+wave->bytes, wave->bytes));
}

static int16_t sample16(float value)
{
    const float scaled = value * 32768.f;
    return scaled >= 32767.f ? 32767 : scaled <= -32768.f ? -32768 : (int16_t)lrintf(scaled);
}

AvSampleResult av_wave_open(AvWave *wave, AvSampleRead read, void *context)
{
    uint8_t chunk[40];
    if (read(context, 0, chunk, 12) != 12 || memcmp(chunk, "RIFF", 4) || memcmp(chunk+8, "WAVE", 4))
        return ASP_FORMAT;
    const uint32_t riffSize = le32(chunk+4);
    if (riffSize < 4 || riffSize > UINT32_MAX-8) return ASP_FORMAT;
    const uint32_t end = riffSize + 8;
    unsigned format = 0, rate = 0, channels = 0, bytes = 0;
    uint32_t data = 0, dataSize = 0;
    for (uint32_t at = 12; at <= end-8 && (!format || !data);) {
        if (read(context, at, chunk, 8) != 8) return ASP_IO;
        const uint32_t size = le32(chunk+4);
        at += 8;
        if (size > end-at || (size & 1u) > end-at-size) return ASP_FORMAT;
        if (!memcmp(chunk,"fmt ",4)) {
            if (size < 16) return ASP_FORMAT;
            const unsigned take = size < sizeof chunk ? size : sizeof chunk;
            if (read(context,at,chunk,take) != take) return ASP_IO;
            format = le16(chunk);
            channels = le16(chunk+2);
            rate = le32(chunk+4);
            const unsigned bits = le16(chunk+14);
            if (format == 0xfffe) {
                static const uint8_t wavGuidTail[] = {0,0,0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
                if (take < 40 || le16(chunk+16) < 22 || le16(chunk+18) != bits ||
                    memcmp(chunk+26,wavGuidTail,sizeof wavGuidTail)) return ASP_FORMAT;
                format = le16(chunk+24);
            }
            if ((rate != 44100 && rate != 48000) || (channels != 1 && channels != 2) ||
                !((format == 1 && (bits == 16 || bits == 24)) || (format == 3 && bits == 32))) return ASP_FORMAT;
            bytes = bits / 8;
            if (le16(chunk+12) != channels * bytes) return ASP_FORMAT;
        } else if (!memcmp(chunk,"data",4)) {
            data = at;
            dataSize = size;
        }
        at += size + (size & 1u);
    }
    if (!format || !data || !dataSize) return ASP_FORMAT;
    const unsigned stride = channels * bytes;
    const unsigned sourceFrames = dataSize / stride;
    if (!sourceFrames || dataSize % stride) return ASP_FORMAT;
    const unsigned native = (unsigned)REAL_FS;
    *wave = (AvWave){data, sourceFrames,
        (uint32_t)(((uint64_t)sourceFrames*native + rate-1) / rate), rate, channels, bytes};
    return ASP_OK;
}

/* One read per call. Keep one look-ahead frame where linear interpolation
   crosses a source block. No format/timing conversion runs on the audio path. */
unsigned av_wave_read(const AvWave *wave, AvSampleRead read, void *context,
                      uint32_t position, int16_t *destination, unsigned capacity)
{
    if (!capacity || position >= wave->frames) return 0;
    const unsigned native = (unsigned)REAL_FS;
    const unsigned stride = wave->channels * wave->bytes;
    const uint64_t phase = (uint64_t)position * wave->rate;
    const uint32_t source = phase / native;
    unsigned fraction = phase % native;
#ifdef LXR_HOST_INSTANCES
    uint8_t raw[512];
#elif defined(FREAKIT_EURO_RAM)
#define raw lxr_foreground_scratch.wave
#elif defined(FREAKIT_DESKTOP_RACK)
    // One mono 16-bit page at either rate, including lookahead. Larger
    // formats continue in fillPage using the absolute output frame index.
    uint8_t *raw = desktopWaveDecodeBegin();
    if (!raw) return 0;
#else
    /* One 1024-frame page at up to 48 kHz, stereo float, including
       fractional start and lookahead. FatFs still splits physical DMA. */
    static _Alignas(32) uint8_t raw[8960];
#endif
#ifdef DESKTOP_DECODE
    unsigned frames = DesktopRawBytes / stride;
#else
    unsigned frames = sizeof raw / stride;
#endif
    const unsigned needed = ((uint64_t)(capacity-1) * wave->rate + fraction) / native + 2;
    if (frames > needed) frames = needed;
    if (frames > wave->sourceFrames-source) frames = wave->sourceFrames-source;
    const unsigned length = frames*stride;
    unsigned index = 0, written = 0, nextIndex = 0;
    if (read(context,wave->data+source*stride,raw,length) != length) goto done;
    float a = decodeFrame(wave, raw), b = a;
    while (written < capacity && position+written < wave->frames) {
        if (index+1 < frames) {
            if (nextIndex != index+1) {
                nextIndex = index+1;
                b = decodeFrame(wave, raw+nextIndex*stride);
            }
        } else if (source+index+1 < wave->sourceFrames) break;
        else b = a;
        destination[written++] = sample16(a+(b-a)*((float)fraction/native));
#if defined(STM32F765xx) && EURORACK_MODULE
        /* Keep the same opportunities to service audio during a long decode. */
        if (!(written & 127u)) av_sample_sd_service_audio();
#endif
        fraction += wave->rate;
        while (fraction >= native) {
            fraction -= native;
            if (++index >= frames) goto done;
            a = index == nextIndex ? b : decodeFrame(wave, raw+index*stride);
        }
    }
done:
#ifdef DESKTOP_DECODE
    desktopWaveDecodeEnd();
#endif
    return written;
}

#if defined(FREAKIT_EURO_RAM) && !defined(LXR_HOST_INSTANCES)
#undef raw
#endif
