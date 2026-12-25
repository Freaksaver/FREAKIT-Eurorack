/* GPL-3.0-only. Single-rate Modular Drums kick adapted for Eurorack. */
#include "Soundengine/DSPAudio/TechnoKick.h"
#include "Soundengine/DSPAudio/TechnoKickCore.h"
#include "Oscillator.h"
#include "TransientShape.h"
#ifdef FREAKIT_DESKTOP_RACK
#include "Soundengine/DesktopVoices.h"
#endif
#include <algorithm>
#include <array>
#include <cmath>
#ifdef FREAKIT_EURO_STANDARD
#include <new>
#endif

extern "C" {
#include "Soundengine/DSPAudio/wavetable.h"
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
#include "stm32f7xx.h"
#include "Soundengine/DiagnosticLog.h"
#endif
}

namespace {
#ifdef FREAKIT_EURO_STANDARD
/* Fifth-order local expansions about k/8. Generate the table at compile
   time using tanh(a+b) and y' = 1 - y*y. No audio-thread initialization. */
struct PunchCurve {
    double c[73][6] {};
    constexpr PunchCurve() {
        constexpr double step = 0.12435300177159620805; // tanh(1/8)
        double center = 0.;
        for (auto& row : c) {
            row[0] = center;
            for (int n = 0; n < 5; ++n) {
                double sum = n == 0 ? 1. : 0.;
                for (int i = 0; i <= n; ++i) sum -= row[i]*row[n-i];
                row[n+1] = sum/(n+1);
            }
            center = (center + step)/(1. + center*step);
        }
    }
};
static constexpr PunchCurve punchCurve;

inline float punchTanh(float x)
{
    const float a = std::abs(x);
    if (!(a < 9.0625f)) return std::copysign(1.f, x);
    const unsigned k = static_cast<unsigned>(a*8.f + .5f);
    const double r = a - k*.125f;
    const auto& c = punchCurve.c[k];
    const double y = c[0] + r*(c[1] + r*(c[2] + r*(c[3] + r*(c[4] + r*c[5]))));
    return std::copysign(static_cast<float>(y), x);
}
#else
inline float punchTanh(float x) { return std::tanh(x); }
#endif

constexpr float phaseScale = 4294967296.f;
constexpr unsigned controlFrames = 32;
static_assert(TABLESIZE == 4096);

inline float sine(uint32_t phase) {
    phase += 0x40000000u;
    unsigned index = phase >> 20;
    float fraction = (phase & 0xFFFFFu) * (1.f / 1048576.f);
    float first = sine_table[index];
    return (first + fraction * (sine_table[index + 1] - first)) * (1.f / 32767.f);
}

inline float smooth(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x*x*x * (10.f + x * (-15.f + 6.f*x));
}

struct Shapes { float pitch, amp; };

#ifdef FREAKIT_EURO_STANDARD
#include "SimpleBass.inc"
// Standard permits one ASB per rack. Other voices keep their own kick state.
struct BassSlot {
    static constexpr unsigned unassigned = 6;
    unsigned owner = unassigned;
    SimpleBass synth;
};
#endif

struct Voice {
    std::array<uint8_t, TKC_PARAM_COUNT> bytes{};
    bool configured = false;
    float rate = 44140.f, dt = 1.f / 44140.f;
    float increment = 0, sweepInverse = 0, depth = 0, pitchCurve = 1;
    float duration = 0, inverseDuration = 0, inverseFade = 0, ampCurveAmount = 0;
    bool softAmpCurve = false;
    float ampRisePole = 0, attackGain = 0;
    unsigned waveform = TK_SINE, clickType = 1;
    float clickTune = 0;
    float noisePole = 0, lowPole = 0, clickRisePole = 0, clickDecayPole = 0;
    float clickSweepPole = 0, clickBase = 0, clickSweep = 0, clickSecond = 0, clickLevel = 1, dcPole = 0;
    float gaussianStart = 0, gaussianRatioStart = 0, gaussianStep = 0;
    float gaussian = 0, gaussianRatio = 0;

    float transientAmount = 0, transientTarget = 0, transientBoost = 0, transientApplied = 0;
    float transientCurve = 1, transientPole = 0, transientBoostSlew = 0, transientAppliedSlew = 0;
    unsigned transientFadeStart = 0, transientEnd = 0;
    bool transientRunning = false;

    // Only the envelope depends on these settings. Cache the first block's
    // control points lazily, preserving the per-channel segment offsets.
    Shapes attackShapes[4]{};
    unsigned attackCount = 0, attackIndex = 0;
    Shapes current{}, slope{};
    unsigned clock = 0, remaining = 0, synthesisEnd = 0, segment = 0, clickFrames = 0;
    float ampRise = 1, clickRise = 1, clickDecay = 1, clickPitch = 1;
    float n1 = 0, n2 = 0, n3 = 0, low = 0, dcIn = 0, dcOut = 0;
    float last = 0, bridge = 0, velocityGain = 0, clickAmount = 0;
    uint32_t phase = 0, clickPhase = 0, clickPhase2 = 0, rng = 0x12345678u;

    void configureClick() {
        // TECHNO KICK's typed sources. Keep the existing Modular Drums Punch level.
        constexpr float cuts[] = {1800, 3400, 5800, 8000, 6500};
        constexpr float lows[] = {80, 180, 650, 2000, 450};
        constexpr float rises[] = {.001f, .00035f, .0002f, .00012f, .0005f};
        constexpr float decays[] = {.007f, .0035f, .0015f, .00065f, .005f};
        constexpr float sweeps[] = {.004f, .0018f, .0008f, 1.f, 1.f};
        constexpr float base[] = {90, 230, 1100, 5200, 0};
        constexpr float sweep[] = {130, 850, 2100, 0, 0};
        constexpr float gains[] = {1.2536f, 1.9090f, 4.4308f, 14.0948f, 1.f};
        constexpr float db44[] = {.54920f, 0, 1.30383f, -.03080f, 0};
        const unsigned type = clickType;
        const float tuning = clickTune == 0 ? 1.f : std::exp2(clickTune * (1.f/12.f));
        clickLevel = (gains[type] / gains[1]) * std::pow(10.f, db44[type]*.05f);
        noisePole = 1.f-std::exp(-6.283185307f*std::min(cuts[type]*tuning, rate*.45f)*dt);
        lowPole = 1.f-std::exp(-6.283185307f*std::min(lows[type]*tuning, rate*.45f)*dt);
        clickRisePole = std::exp(-dt/rises[type]);
        clickDecayPole = std::exp(-dt/decays[type]);
        clickSweepPole = std::exp(-dt/sweeps[type]);
        clickBase = base[type]*dt*phaseScale*tuning;
        clickSweep = sweep[type]*dt*phaseScale*tuning;
        clickSecond = std::min(.49f,7100.f*dt*tuning)*phaseScale;
    }

    void configure(const uint8_t *settings) {
        bool clickChanged = !configured;
        for (unsigned i = 0; i < bytes.size(); ++i) {
            if (!techno_kick_has_parameter(TKC_ENGINE, i) || (configured && bytes[i] == settings[i])) continue;
            if (i == TK_DEPTH || i == TK_SWEEP || i == TK_PITCH_CURVE ||
                i == TK_DECAY || i == TK_AMP_CURVE) attackCount = 0;
            bytes[i] = settings[i];
            const float value = techno_kick_value(i, bytes[i]);
            switch (i) {
            case TK_TUNE: increment = value * dt; break;
            case TK_WAVE: waveform = unsigned(value); break;
            case TK_DEPTH: depth = value * .036f; break;
            case TK_SWEEP: sweepInverse = 1000.f / value; break;
            case TK_PITCH_CURVE: pitchCurve = value; break;
            case TK_DECAY:
                duration = value * .001f;
                inverseDuration = 1.f / duration;
                inverseFade = 1.f / std::clamp(duration*.025f, .003f, .012f);
                break;
            case TK_AMP_CURVE:
                softAmpCurve = value < 1.f;
                ampCurveAmount = smooth(softAmpCurve ? (1.f-value)*2.f : value-1.f);
                break;
            case TK_ATTACK: attackGain = value * (.009f * 1.9090f); break;
            case TK_ATTACK_TYPE: clickType = unsigned(value); clickChanged = true; break;
            case TK_ATTACK_TUNE: clickTune = value; clickChanged = true; break;
            case TK_TRANSIENT: transientAmount = value; break;
            }
        }
        if (clickChanged) configureClick();
        configured = true;
    }

    Shapes envelope(float t) const {
        float pitch = 1.f;
        if (depth > 0) {
            float x = t * sweepInverse;
            pitch += depth * std::exp(-(pitchCurve == 1.f ? x : std::pow(x,pitchCurve)));
        }
        float amp = 0.f;
        if (t < duration) {
            float x = t * inverseDuration;
            amp = std::exp(-6.907755279f*x);
            if (ampCurveAmount > 0) {
                float shaped = softAmpCurve ? .92f*std::exp(-18.f*x)+.08f*std::exp(-2.8f*x)
                                            : smooth((1.f-x)*(1.f/.22f));
                amp += (shaped-amp)*ampCurveAmount;
            }
            amp *= smooth((duration-t)*inverseFade);
        }
        return {pitch,amp};
    }

    Shapes controlPoint(unsigned frame) {
        if (attackIndex >= std::size(attackShapes)) return envelope(frame*dt);
        if (attackIndex == attackCount) attackShapes[attackCount++] = envelope(frame*dt);
        return attackShapes[attackIndex++];
    }

    void nextSegment(unsigned count) {
        Shapes target = controlPoint(clock + count);
        float inverse = 1.f / count;
        slope = {(target.pitch-current.pitch)*inverse, (target.amp-current.amp)*inverse};
        segment = count;
    }

    void startTransient(float velocity, bool playing, float setting, float boostScale = 1.f) {
        const float articulation = std::min(1.f, velocity*1.27f);
        const float amount = setting > 0 ? setting * articulation : setting;
        // At full articulation expm1(log(9)) rounds to exactly 8 in float.
        const float boost = amount >= 100.f ? 8.f : amount == 0.f ? 0.f
            : float(kick::TransientShape::boost(amount, true));
        transientTarget = boost * boostScale;
        if (!playing) {
            transientBoost = transientTarget;
            transientApplied = 0.f;
        }
        transientRunning = transientTarget != 0 || transientBoost != 0 || transientApplied != 0;
        transientCurve = 1.f;
    }

    void hit(unsigned channel, float velocity) {
        bool playing = remaining != 0;
        bridge = playing ? last : 0.f;
        velocityGain = velocity * velocity;
        clickAmount = velocityGain * attackGain * clickLevel;
        startTransient(velocity, playing, transientAmount);
        clock = segment = 0;
        synthesisEnd = unsigned(std::max(duration, clickAmount > 0 ? .055f : 0.f) * rate) + controlFrames;
        remaining = velocityGain > 0 ? unsigned((std::max(duration,.055f)+.075f)*rate) : 0;
        clickFrames = clickAmount > 0 ? unsigned(.055f*rate) + 1u : 0;
        phase = clickPhase = clickPhase2 = 0;
        rng = 0x12345678u;
        attackIndex = 0;
        current = controlPoint(0);
        // Keep the first segment short and stagger later updates across slots.
        nextSegment(8 + channel*4);
        ampRise = clickRise = clickDecay = clickPitch = 1.f;
        gaussian = gaussianStart;
        gaussianRatio = gaussianRatioStart;
        n1 = n2 = n3 = low = 0;
    }

    float click() {
        float band = 0.f;
        if (clickType != 0) {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            float noise = float(rng >> 8) * (2.f / 16777215.f) - 1.f;
            n1 += noisePole*(noise-n1);
            n2 += noisePole*(n1-n2);
            n3 += noisePole*(n2-n3);
            low += lowPole*(n3-low);
            band = n3-low;
        }
        float source;
        if (clickType == 4) {
            source = 4.f * band * (clickDecay + .6f * gaussian);
            gaussian *= gaussianRatio;
            gaussianRatio *= gaussianStep;
        } else {
            clickPhase += uint32_t(std::min(.49f*phaseScale, clickBase+clickSweep*clickPitch));
            const float tone = sine(clickPhase);
            switch (clickType) {
            case 0: source = .8f*tone; break;
            case 1: source = .65f*tone+2.f*band; break;
            case 2: source = .45f*tone+3.f*band; break;
            default:
                clickPhase2 += uint32_t(clickSecond);
                source = .32f*tone+.2f*sine(clickPhase2)+2.f*band;
                break;
            }
        }
        float rise = 1.f-clickRise;
        float signal = clickAmount * source * rise*rise;
        if (clickType != 4) signal *= clickDecay;
        clickPitch *= clickSweepPole;
        clickRise *= clickRisePole;
        clickDecay *= clickDecayPole;
        --clickFrames;
        return signal;
    }

    float transient(float output) {
        transientBoost += transientBoostSlew * (transientTarget - transientBoost);
        float window = 0.f;
        if (clock < transientEnd) {
            window = transientCurve;
            transientCurve *= transientPole;
            if (clock > transientFadeStart) {
                const float end = (clock-transientFadeStart)*dt*(1.f/.030f);
                window *= 1.f-end*end*(3.f-2.f*end);
            }
        }
        transientApplied += transientAppliedSlew * (window * transientBoost - transientApplied);
        if (clock >= transientEnd && std::abs(transientApplied) < 1e-9f) {
            transientApplied = 0.f;
            transientRunning = false;
        }
        const float addition = output * transientApplied;
        const float room = addition >= 0 ? .94f-output : .94f+output;
        if (room <= 1e-12f || addition == 0.f) return output;
        const float normalized = addition / room;
        return output + (std::abs(normalized) < .001f ? addition : room*punchTanh(normalized));
    }

    void render(float *output, unsigned frames, float ratio) {
        const float base = increment * std::max(.001f, ratio);
        unsigned i = 0;
        while (i < frames && remaining) {
            float sample = 0;
            if (clock < synthesisEnd) {
                if (!segment) nextSegment(controlFrames);
                const float step = std::min(.18f, base*current.pitch);
                phase += uint32_t(step*phaseScale);
                float tone;
                if (waveform == TK_SINE) {
                    tone = sine(phase);
                } else {
                    const float position = (phase >> 8) * (1.f / 16777216.f);
                    tone = waveform == TK_SAW ? kick::Oscillator::saw(position, step)
                                               : kick::Oscillator::square(position, step);
                }
                sample = velocityGain*tone*current.amp*(1.f-ampRise);
                if (clickFrames) sample += click();
                float onset = clock*dt*1000.f;
                if (onset < 1.f) sample = bridge+(sample-bridge)*onset;
                ampRise *= ampRisePole;
                current.pitch += slope.pitch;
                current.amp += slope.amp;
                --segment;
            }
            last = sample;
            dcOut = sample-dcIn+dcPole*dcOut;
            dcIn = sample;
            float fade = std::min(1.f, (remaining-1u)*dt*(1.f/.015f));
#ifdef FREAKIT_EURO_STANDARD
            constexpr float kickGain = .7079458f; // -3 dB before peak and transient shaping
#else
            constexpr float kickGain = .5011872f; // -6 dB
#endif
            const float outputSample = std::clamp(kickGain*dcOut*fade, -.98f, .98f);
            output[i++] = transientRunning ? transient(outputSample) : outputSample;
            ++clock;
            --remaining;
        }
        if (!remaining) dcIn = dcOut = 0.f;
        std::fill(output+i, output+frames, 0.f);
    }
};

#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    Voice v_voices[6];
#ifdef FREAKIT_EURO_STANDARD
    BassSlot bass;
#endif
} TechnoCoreHostState;
LXR_HOST_STATE(TechnoCoreHostState, TechnoCore, {
})
#define voices (hostState()->v_voices)
#ifdef FREAKIT_EURO_STANDARD
inline BassSlot& bassSlot() { return hostState()->bass; }
#endif
#else
#ifdef FREAKIT_DESKTOP_RACK
DesktopSlots<Voice, DesktopKickSlots, &DesktopVoiceMap::kick> voices;
#else
Voice voices[6];
#endif
#ifdef FREAKIT_EURO_STANDARD
BassSlot bass;
inline BassSlot& bassSlot() { return bass; }
#endif
#endif
}

void techno_kick_core_reset(unsigned channel, float sampleRate) {
#ifdef FREAKIT_EURO_STANDARD
    auto& slot = bassSlot();
    if (slot.owner == channel) slot.owner = BassSlot::unassigned;
#endif
    Voice& voice = voices[channel];
    voice = Voice{};
    voice.rate = sampleRate;
    voice.dt = 1.f / sampleRate;
    const float dt = voice.dt;
    voice.ampRisePole = std::exp(-dt/.00065f);
    voice.dcPole = std::exp(-6.283185307f*2.f*dt);
    constexpr float noisePeak = .004f, noiseWidth = .0015f;
    const float step = dt/noiseWidth, peak = noisePeak/noiseWidth;
    voice.gaussianStart = std::exp(-peak*peak);
    voice.gaussianRatioStart = std::exp((2.f*peak-step)*step);
    voice.gaussianStep = std::exp(-2.f*step*step);
    voice.transientPole = std::exp(-dt/.015f);
    voice.transientBoostSlew = 1.f-std::exp(-dt/.008f);
    voice.transientAppliedSlew = 1.f-std::exp(-dt/.0005f);
    voice.transientFadeStart = unsigned(.060f*sampleRate);
    voice.transientEnd = unsigned(.090f*sampleRate);
}

void techno_kick_core_trigger(unsigned channel, const uint8_t *settings, float velocity) {
    Voice& voice = voices[channel];
    voice.configure(settings);
    voice.hit(channel, velocity);
}

#ifdef FREAKIT_EURO_STANDARD
void simple_bass_trigger(unsigned channel, const uint8_t *settings, float velocity) {
    auto& slot = bassSlot();
    if (slot.owner != channel) {
        // Reset in place. A temporary copy costs another 128 stack bytes on M7.
        ::new (&slot.synth) SimpleBass{};
        slot.owner = channel;
    }
    auto& voice = voices[channel];
    const bool playing = slot.synth.remaining != 0;
    slot.synth.hit(settings, velocity, voice.rate);
    // At zero attack use the original ASB +100% onset. Fade its contribution
    // across the first 25 ms of the Attack control, before channel processing.
    const float punch = smooth(1.f - slot.synth.attack / .025f);
    voice.clock = 0;
    if (punch > 0.f) {
        voice.startTransient(velocity, playing && voice.transientRunning, 100.f, 2.f * punch);
    } else {
        voice.transientRunning = false;
    }
}

void simple_bass_render(unsigned channel, float *samples, unsigned frames, float pitchRatio) {
    auto& slot = bassSlot();
    if (slot.owner != channel) {
        std::fill(samples, samples + frames, 0.f);
        return;
    }
    slot.synth.render(samples, frames, pitchRatio);
    auto& voice = voices[channel];
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    const uint32_t punchStart = DWT->CYCCNT;
#endif
    for (unsigned i = 0; i < frames && voice.transientRunning; ++i, ++voice.clock)
        samples[i] = voice.transient(samples[i]);
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    audioCpuProfile.parts.bassPunch = DWT->CYCCNT - punchStart;
#endif
}

void simple_bass_gate(unsigned channel, int down) {
    auto& slot = bassSlot();
    if (slot.owner != channel) return;
    if (down) slot.synth.held = true;
    else if (slot.synth.held) slot.synth.noteOff();
}

void simple_bass_sub(unsigned channel, float *samples, unsigned frames, unsigned raw) {
    auto& slot = bassSlot();
    if (slot.owner == channel)
        slot.synth.sub(samples, frames, raw, voices[channel].rate);
}
#endif

int techno_kick_core_active(unsigned channel) {
    return voices[channel].remaining != 0;
}

void techno_kick_core_render(unsigned channel, float *samples, unsigned frames, float pitchRatio) {
    voices[channel].render(samples, frames, pitchRatio);
}
