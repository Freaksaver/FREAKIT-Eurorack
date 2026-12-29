// Single-rate TECHNO KICK LXR signal path, based on Freaksaver c0bca4e. The original DSP
// headers are shared by this build on macOS and STM32. See PROVENANCE.md.
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Oscillator.h"
#include "AttackEngine.h"
#include "AmpEnvelope.h"
#include "DriveTypes.h"
#include "DriveMix.h"
#include "ProgressiveFat.h"
#include "TransientShape.h"
#include "RealtimeMath.h"
#include <array>
extern "C" {
#include "Soundengine/DSPAudio/wavetable.h"
}

namespace {
namespace rt = kick::realtime;
constexpr double pi = 3.14159265358979323846;
constexpr unsigned controlFrames = 8;
static_assert(TABLESIZE == 4096);

double lxrSine(uint32_t phase) {
    // The factory table begins at negative cosine. A quarter turn gives sine.
    phase += 0x40000000u;
    const unsigned index = phase >> 20;
    const float fraction = (phase & 0xFFFFFu) * (1.f / 1048576.f);
    return std::lerp(float(sine_table[index]), float(sine_table[index+1]), fraction) * (1.f / 32767.f);
}

struct EnvelopeValues {
    double pitch, amplitude, body;
};
struct Voice {
    kick::Oscillator oscillator;
    kick::AttackEngine attack;
    kick::DriveTypes drive;
    kick::DriveMix driveMix;
    kick::ProgressiveFat fat;
    std::array<double, TK_PARAM_COUNT> target{}, current{};
    std::array<uint8_t, TK_PARAM_COUNT> latchedBytes{};
    double rate = 44140, pole = 0, slew = 0, t = 0, phase = 0;
    double bridge = 0, lastRaw = 0, dcX = 0, dcY = 0, velocityGain = 1;
    double releaseMs = 0, articulation = 1, saturationKey = 0, saturationDenominator = 1;
    double lowCut = -1, highCut = -1;
    double bodyKey = -1, harmonics = 0;
    double transientSlew = 0, transientBoost = 0, transientTarget = 0, transientApplied = 0;
    unsigned control = 0;
    unsigned envelopeRemaining = 0;
    EnvelopeValues envelope{}, envelopeSlope{};
    uint32_t nativePhase = 0;
    uint32_t rng = 0x12345678;
    bool active = false, configured = false;

    void updateTransientTarget() {
        const double amount = target[TK_TRANSIENT];
        transientTarget = kick::TransientShape::boost(amount > 0 ? amount * articulation : amount, true);
    }

    void set(const uint8_t *bytes) {
        for (unsigned i = 0; i < TK_PARAM_COUNT; ++i)
            target[i] = techno_kick_value(i, bytes[i]);
        fat.latchAmount(target[TK_FAT]);
        updateTransientTarget();
        if (!configured) transientBoost = transientTarget;
        const int mode = int(target[TK_DRIVE_TYPE]);
        oscillator.setType(int(target[TK_WAVE]), true);
        drive.setPalette(mode >= 5, true);
        drive.setType(mode >= 5 ? mode - 4 : mode, true);
        drive.setRouting(target[TK_LOW_CUT_POST] > .5, true);
        current = target;
        configured = true;
    }

    void hit(double velocity) {
        releaseMs = target[TK_RELEASE];
        const double fraction = velocity >= 100.f/127 ? 1 : std::clamp(velocity*127/100, 0., 1.);
        articulation = fraction;
        updateTransientTarget();
        if (!active) transientBoost = transientTarget;
        velocityGain = velocity * velocity;
        attack.reset(int(target[TK_ATTACK_TYPE]), target[TK_ATTACK_TUNE]);
        driveMix.reset(1 + target[TK_DRIVE]*.2);
        fat.reset();
        bridge = lastRaw;
        t = phase = 0;
        nativePhase = 0;
        envelopeRemaining = 0;
        rng = 0x12345678;
        active = velocityGain > 0;
    }

    double next(double pitchRatio) {
        if (!active && t > 0 && t < .090) t += 1/rate;
        if (current[TK_DRIVE] > 0 && (++control >= 32 || lowCut < 0)) {
            control = 0;
            if (lowCut != current[TK_LOW_CUT] || highCut != current[TK_HIGH_CUT]) {
                lowCut = current[TK_LOW_CUT];
                highCut = current[TK_HIGH_CUT];
                drive.configure(lowCut, highCut);
            }
        }
        const double raw = active ? renderFrame(pitchRatio) : 0;
        const double dc = raw - dcX + pole * dcY;
        dcX = raw;
        dcY = std::abs(dc) < 1e-24 ? 0 : dc;
        return applyTransient(std::clamp(dcY * 0.5011872336272722, -0.98, 0.98)); // Default level, -6 dB.
    }

    double applyTransient(double output) {
        if (transientTarget == 0 && transientBoost == 0 && transientApplied == 0) return output;
        // Extended transient window from KickDSP.cpp and the isolated main
        // return from OutputMixer.h. Only the added onset uses peak headroom.
        transientBoost += slew * (transientTarget - transientBoost);
        if (transientTarget == 0 && std::abs(transientBoost) < 1e-12) transientBoost = 0;
        double end = std::clamp((t - .060) / .030, 0., 1.);
        end = end * end * (3 - 2*end);
        const double envelope = end < 1 ? rt::exponential(-t/.015) * (1 - end) : 0;
        transientApplied += transientSlew * (envelope * transientBoost - transientApplied);
        if (t >= .090 && std::abs(transientApplied) < 1e-9) transientApplied = 0;
        const double addition = output * transientApplied;
        if (addition == 0) return output;
        const double base = float(output);
        const double room = std::max(0., addition >= 0 ? .94 - base : .94 + base);
        return base + (room > 1e-12 ? std::copysign(room * rt::hyperbolicTangent(std::abs(addition)/room), addition) : 0);
    }

    EnvelopeValues sampleEnvelope(double time) const {
        return {
            rt::exponential(-rt::power(time/(current[TK_SWEEP]*.001), current[TK_PITCH_CURVE])),
            kick::AmpEnvelope::extendedValue(time, current[TK_DECAY], current[TK_AMP_CURVE], true, 1, 1, releaseMs),
            rt::exponential(-time/std::max(.08, current[TK_DECAY]*.00075))
        };
    }

    EnvelopeValues nextNativeEnvelope() {
        if (envelopeRemaining == 0) {
            if (t == 0) envelope = sampleEnvelope(0);
            const auto targetEnvelope = sampleEnvelope(t + controlFrames/rate);
            envelopeSlope = {(targetEnvelope.pitch - envelope.pitch) / controlFrames,
                             (targetEnvelope.amplitude - envelope.amplitude) / controlFrames,
                             (targetEnvelope.body - envelope.body) / controlFrames};
            envelopeRemaining = controlFrames;
        }
        const auto result = envelope;
        envelope.pitch += envelopeSlope.pitch;
        envelope.amplitude += envelopeSlope.amplitude;
        envelope.body += envelopeSlope.body;
        --envelopeRemaining;
        return result;
    }

    double renderFrame(double pitchRatio) {
        const auto values = nextNativeEnvelope();
        const double pitch = values.pitch;
        const double tune = current[TK_TUNE] * pitchRatio;
        const double down = tune * (1 + 3.6*current[TK_DEPTH]*.01*pitch);
        const double direction = current[TK_DIRECTION];
        const double freq = std::min(rate*.18, direction <= 0 ? down : tune*rt::power(down/tune, 1-2*direction));
        const double env = values.amplitude;
        if (env != 0 && bodyKey != current[TK_BODY]) {
            bodyKey = current[TK_BODY];
            harmonics = rt::power(std::clamp(bodyKey*.01, 0., 1.), .85);
        }
        const double satGain = 1 + current[TK_SATURATION]*.05;
        if (satGain != saturationKey) {
            saturationKey = satGain;
            saturationDenominator = rt::hyperbolicTangent(satGain);
        }
        const double distGain = 1 + current[TK_DRIVE]*.2;
        const double mix = current[TK_DRIVE_MIX]*.01;
        const double threshold = 1 - current[TK_CLIP]*.009;
        const bool boost = target[TK_WET_BOOST] > .5;
        const double progress = std::clamp((mix-.75)*4, 0., 1.);
        const double wetBoost = boost ? rt::power(10., (.6+current[TK_WET_GAIN]/20)*progress*progress*(3-2*progress)) : 1;
        nativePhase += uint32_t(freq * (4294967296.0/rate));
        phase = nativePhase * (2*pi/4294967296.0);
        const double sine = lxrSine(nativePhase);
        const double wave = oscillator.next(phase, freq/rate, sine);
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        const double noise = double(rng)/4294967295.0*2-1;
        const double time = t;
        const double transient = attack.next(time, noise, current[TK_ATTACK]*articulation);
        double entrance = std::clamp((time-.006)/.018, 0., 1.);
        entrance = entrance*entrance*(3-2*entrance);
        const double weight = env != 0 && harmonics*entrance != 0 ?
            harmonics*entrance*values.body : 0;
        double body = wave;
        if (weight != 0) {
            // Same second and third harmonics, reusing the oscillator sine.
            const double second = lxrSine(nativePhase * 2u);
            const double third = lxrSine(nativePhase * 3u);
            body = (wave + weight*(.38*second + .22*third))/(1+.16*weight);
        }
        double x = velocityGain*body*env + velocityGain*transient;
        if (current[TK_SATURATION] > 0) x = rt::hyperbolicTangent(x*satGain)/saturationDenominator;
        if (current[TK_DRIVE] > 0 && mix > 0) {
            const double shaped = drive.shape(x, distGain, current[TK_SYMMETRIC] > .5);
            // Match the original parallel mix including its optional post-compensation route.
            if (target[TK_LOW_CUT_POST] > .5 && target[TK_POST_COMP] > .5) {
                x = std::lerp(x, drive.filter(driveMix.compensate(x, shaped))*wetBoost, mix);
            } else {
                const double wet = drive.filter(shaped);
                x = boost ? std::lerp(x, driveMix.compensate(x, wet)*wetBoost, mix) : driveMix.next(x, wet, mix);
            }
        }
        if (current[TK_CLIP] > 0) {
            const double soft = threshold * rt::hyperbolicTangent(x/threshold);
            const double hard = std::clamp(x, -threshold, threshold);
            x = std::lerp(soft, hard, current[TK_CLIP_MODE]);
        }
        x = fat.next<true>(x, current[TK_FAT], time);
        const double result = std::lerp(bridge, x, std::min(1., t/.001));
        lastRaw = result;
        t += 1/rate;
        // Retain the original processing window when Drive is active, including
        // the wet filter tail. Without Drive the finite amp and attack reach zero sooner.
        const double release = kick::AmpEnvelope::releaseSeconds(releaseMs);
        const double end = current[TK_DRIVE] > 0 && mix > 0 ? current[TK_DECAY]*.006 + release + .1 :
            std::max(.055, current[TK_DECAY]*.001 + release);
        if (t > end) {
            active = false;
            lastRaw = 0;
        }
        return result;
    }
};

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    Voice v_voices[6];
    Voice v_initialLxrVoice;
    double v_preparedRate;
} TechnoHostState;
LXR_HOST_STATE(TechnoHostState, Techno, {
})
#define voices (hostState()->v_voices)
#define initialLxrVoice (hostState()->v_initialLxrVoice)
#define preparedRate (hostState()->v_preparedRate)
#else
Voice voices[6];
Voice initialLxrVoice;
double preparedRate = 0;
#endif


}

void techno_kick_prepare(double rate) {
    if (preparedRate == rate) return;
    auto& voice = initialLxrVoice;
    voice.rate = rate;
    voice.pole = std::exp(-2*pi*2.0/rate);
    voice.slew = 1-std::exp(-1/(rate*.008));
    voice.transientSlew = 1-std::exp(-1/(rate*.0005));
    voice.oscillator.prepare(rate);
    voice.attack.prepare(rate);
    voice.drive.prepare(rate);
    voice.driveMix.prepare(rate);
    voice.fat.prepare(rate);
    preparedRate = rate;
}

void techno_kick_reset_lxr(unsigned channel, double rate) {
    techno_kick_prepare(rate);
    voices[channel] = initialLxrVoice;
}

void techno_kick_trigger_lxr(unsigned channel, const uint8_t *bytes, double velocity) {
    Voice& voice = voices[channel];
    if (!voice.configured || !std::equal(voice.latchedBytes.begin(), voice.latchedBytes.end(), bytes)) {
        std::copy_n(bytes, voice.latchedBytes.size(), voice.latchedBytes.begin());
        voice.set(voice.latchedBytes.data());
    }
    voice.hit(velocity);
}
void techno_kick_render_lxr(unsigned channel, float *samples, unsigned frames, double ratio) {
    Voice& voice = voices[channel];
    for (unsigned i = 0; i < frames; ++i) samples[i] = float(voice.next(ratio));
}
