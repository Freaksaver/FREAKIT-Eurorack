// AV Clap&Snare — mono signal path from Modular Drums DSP/Engines.
// Keep voice state in the channel union. Only trigger-time settings use physical units.
#include "Soundengine/DSPAudio/AvClap.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>

namespace {
using Settings = std::array<float, 16>;
struct Parameter
{
    const char* id;
    const char* name;
    const char* unit;
    float minimum, maximum, initial, interval;
};

inline constexpr Parameter clapPitchParameter{"clappitch", "Clap Pitch", "st", -12, 12, 0, .1f};
inline constexpr std::size_t clapPitchIndex = 14;
inline constexpr Parameter noisePitchParameter{"noisepitch", "Noise Pitch", "st", -12, 12, 0, .1f};
inline constexpr std::size_t noisePitchIndex = 15;
// Keep the retired controls in the original host and state slots only.
inline constexpr Parameter clapResonanceParameter{"resonance", "Resonance", "%", 0, 100, 68, 1};
inline constexpr Parameter clapRoomParameter{"room", "Clap Room", "%", -100, 100, 0, 1};
inline constexpr Parameter clapAccentParameter{"accent", "Accent", "%", -100, 100, 0, 1};
inline constexpr std::array clapCharacterParameters{clapResonanceParameter, clapRoomParameter, clapAccentParameter};
inline constexpr Parameter snareBodyParameter{"snarebody", "Snare Body", "%", -100, 100, 72, 1};
inline constexpr Parameter snareHeadParameter{"snarehead", "Head Shape", "%", -100, 100, -36, 1};
inline constexpr Parameter snareWiresParameter{"snarewires", "Wires", "%", -100, 100, 0, 1};
inline constexpr std::array snareCharacterParameters{snareBodyParameter, snareHeadParameter, snareWiresParameter};
inline constexpr Parameter snareToneParameter{"snaretone", "Snare Tone", "Hz", 600, 9000, 5300, 10};
inline constexpr Parameter snareSnapParameter{"snaresnap", "Snare Snap", "%", 0, 100, 65, 1};
inline constexpr std::array snareColourParameters{snareToneParameter, snareSnapParameter};
inline constexpr Parameter snareGateMixParameter{"gatemix", "Gate Room", "%", 0, 100, 0, 1};
inline constexpr Parameter snareGateHoldParameter{"gatehold", "Gate Time", "ms", 35, 500, 180, 1};
inline constexpr Parameter snareGateCutParameter{"gatecut", "Gate Amount", "%", 0, 100, 0, 1};
inline constexpr std::array snareGateParameters{snareGateMixParameter, snareGateHoldParameter, snareGateCutParameter};

struct Oscillator
{
    float phase{};
    float advance(float increment) noexcept;
    static float sine(float phase) noexcept;
};

struct Noise
{
    std::uint32_t state{0x12345678};
    float next() noexcept;
};

struct Tail
{
    float level{}, decay{};
    void trigger(float rate, float ms, float velocity) noexcept;
    float next() noexcept;
    bool active() const noexcept { return level > 0.00005f; }
};

struct ClapSnare
{
    void prepareHit(float rate, const Settings&) noexcept;
    void restart(float velocity) noexcept;
    float next() noexcept;
    // The stereo adapter advances this envelope once per frame for both channels.
    float nextMix() noexcept;
    float nextGain() noexcept;

    void prepareSnare(float rate, const Settings&, float snap) noexcept;
    float nextSnare(float noiseSample) noexcept;

    Tail wireTail, body, clapTail, roomTail, headMotion;
    Oscillator tone, overtone;
    Noise noise;
    // The upper third of Tone uses the same two filter states for a focused band.
    float clapPole1{}, clapState1{}, clapPole2{}, clapState2{};
    unsigned remaining{}, durationFrames{};
    std::uint16_t initialDelay{};
    float roomAmount{}, roomLevel{}, burstGain{}, wireLevel{};
    std::array<float, 3> accentShape{};
    float fadeScale{};
    std::array<float, 3> accents{};
    float frequency{}, snareMix{}, mixGain{};
    float burst{}, burstDecay{}, clapAttack{}, clapGain{};
    float resonanceInput{}, resonanceA1{}, resonanceA2{}, resonanceZ1{}, resonanceZ2{};
    float diffuseNoise{}, diffusePole{}, diffuseGain{}, roomNoise{}, roomPole{};
    float snareBodyGain{}, headShape{}, headBend{}, tailPitchOffset{};
    float wireGain{}, wireGate{}, wireFadeScale{}, strikeGain{};
    float wirePitchPole{}, wireTonePole{}, wireZ1{}, wireZ2{}, wireZ3{}, wireZ4{};
    std::uint16_t spacing{}, burstFrame{}, tailDelay{};
    std::uint8_t burstsLeft{};
    bool upperMids{};
};

class SnareOutputGate
{
public:
    void prepare(float rate) noexcept;
    void trigger(float depth, float holdMs) noexcept;
    float gain(float peak) noexcept;
    bool enabled() const noexcept { return depth > 0; }

private:
    float samplesPerMs{}, inverseRelease{}, levelDecay{}, gainPole{};
    float depth{}, envelope{}, strikePeak{}, sustain{1};
    unsigned remaining{};
};

constexpr Parameter clapParameters[]{
    {"mode", "Snare Mix", "", 0, 1, 0, .01f},
    {"decay", "Decay Time", "ms", 45, 850, 220, 1},
    {"tone", "Clap Tone", "Hz", 600, 9000, 3100, 10},
    {"snap", "Clap Snap", "%", 0, 100, 65, 1},
    {"tune", "Body Pitch", "Hz", 100, 400, 150, 1},
    {"spread", "Clap Spacing", "ms", 5, 22, 10, .1f},
    clapResonanceParameter,
    clapRoomParameter,
    clapAccentParameter,
    snareBodyParameter,
    snareHeadParameter,
    snareWiresParameter,
    snareToneParameter,
    snareSnapParameter,
    clapPitchParameter,
    noisePitchParameter
};

constexpr float tau = 6.28318530718f;
constexpr float logEnd = -6.907755279f;

constexpr float scalePercent = .01f;
float smooth(float x) noexcept
{
    // Most of a snare hit lies outside the short head-to-wire transition.
    if (x <= 0.f) return 0.f;
    if (x >= 1.f) return 1.f;
    return x * x * x * (10.0f + x * (-15.0f + 6.0f * x));
}

float onePole(float hz, float rate) noexcept
{
    return 1.0f - std::exp(-tau * std::clamp(hz, 1.0f, rate * .45f) / rate);
}

float roundPeak(float sample) noexcept
{
    const float excess = std::abs(sample) - .78f;
    if (excess <= 0)
        return sample;
    return std::copysign(.78f + excess / (1 + 5.25f * excess), sample);
}

float sampleRate(float rate) noexcept
{
    return std::isfinite(rate) ? std::clamp(rate, 8000.0f, 384000.0f) : 44140.0f;
}

float Oscillator::advance(float increment) noexcept
{
    phase += increment;
    if (phase >= 1)
        phase -= 1;
    return phase;
}

float Oscillator::sine(float phase) noexcept
{
    // advance() already wraps both modes. At 8 kHz the largest step is
    // 400 Hz * 2 (noise pitch) * 1.91 (upper mode) / 8000 < one turn.
    const float x = 2 * phase - 1;
    const float y = -4 * x * (1 - std::abs(x));
    return y + .225f * (y * std::abs(y) - y);
}

float Noise::next() noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state >> 8) * (2.0f / 16777215.0f) - 1;
}

void Tail::trigger(float rate, float ms, float velocity) noexcept
{
    level = velocity;
    decay = std::exp(logEnd / (rate * ms * .001f));
}

float Tail::next() noexcept { return level *= decay; }

void ClapSnare::prepareHit(float rate, const Settings& p) noexcept
{
    snareMix = p[0];
    mixGain = 1 + snareMix * (1 - snareMix);
    durationFrames = static_cast<unsigned>(rate * .001f * p[1] + .5f);
    fadeScale = 2.0f / static_cast<float>(durationFrames);
    if (snareMix > 0)
        prepareSnare(rate, p, p[13] * scalePercent);

    if (snareMix < 1)
    {
        // Tone opens the entire clap and sharpens the three attacks together.
        const float pitchRatio = std::exp2(p[clapPitchIndex] / 12.0f);
        const auto& toneRange = clapParameters[2];
        const float brightness = (p[2] - toneRange.minimum) / (toneRange.maximum - toneRange.minimum);
        const float edge = std::sqrt(brightness);
        // The bright end needs a broader midrange underneath the fast bursts.
        const float presence = std::max(0.0f, (p[2] - toneRange.initial) / (toneRange.maximum - toneRange.initial));
        // Map the last third to a progressively focused band around 4.25 kHz.
        const float sweep = std::max(0.0f, (p[2] - 6200) / 2800);
        const float focus = sweep * (1.5f - .5f * sweep);
        const float resonance = .70f - .35f * edge + .25f * presence;
        const float dark = std::max(0.0f, (1500 - p[2]) / (1500 - toneRange.minimum));
        const float trim = 1.75f * (1 + .34f * dark * dark);
        const float hp = onePole(std::lerp(750.0f, 450.0f, presence) * pitchRatio, rate);
        const float g = std::tan(.5f * tau * std::min(p[2] * 1.4f / rate, .43f));
        float broadband = 1 - resonance;
        upperMids = focus > 0;
        if (upperMids)
        {
            // Start with the two real poles of the original noise path. Bring them
            // together, then narrow the band around the upper mids toward the stop.
            const float low = 1 - hp;
            const float high = (1 - g) / (1 + g);
            const float omega = tau * std::min(4250.0f / rate, .4f);
            const float alpha = std::sin(omega) / (2 * 2.15f);
            const float scale = 1 / (1 + alpha);
            clapPole1 = std::lerp(-(low + high), -2 * std::cos(omega) * scale, focus);
            clapPole2 = std::lerp(low * high, (1 - alpha) * scale, focus);
            broadband *= std::lerp(.87f * low * g / (1 + g), 2.68f * alpha * scale, focus);
        }
        else
        {
            clapPole1 = hp;
            clapPole2 = g / (1 + g);
        }
        const float level = trim * broadband * std::sqrt((toneRange.initial / p[2]) * (rate / 44100.0f));
        const float spacingSamples = rate * p[5] * .001f;
        spacing = static_cast<std::uint16_t>(spacingSamples + .5f);
        const float burstLength = std::lerp(.30f, .14f, edge) + .04f * presence - .025f * focus;
        burstDecay = std::exp(-1.0f / (spacingSamples * burstLength));
        clapAttack = onePole(std::lerp(240.0f, 3800.0f, brightness) + 3000 * focus, rate);

        {
            constexpr float centreHz = 3100.0f * .43f;
            const float omega = tau * std::min(centreHz * pitchRatio / rate, .45f);
            const float q = std::lerp(3.6f, 1.65f, presence);
            const float alpha = std::sin(omega) / (2 * q);
            const float scale = 1 / (1 + alpha);
            // Fold the blend into the filter input and the envelope gains.
            resonanceInput = 1.8f * alpha * scale * resonance * (1 + .42f * focus) / broadband;
            resonanceA1 = -2 * std::cos(omega) * scale;
            resonanceA2 = (1 - alpha) * scale;
        }

        constexpr std::array neutral{.84f, .69f, 1.0f};
        constexpr std::array front{1.48f, .15f, .27f};
        constexpr std::array back{.45f, .75f, 1.18f};
        const float accent = p[8] * scalePercent;
        const auto& target = accent < 0 ? front : back;
        burstGain = level * std::lerp(1.38f, 2.12f, edge);
        for (std::size_t i = 0; i < accents.size(); ++i)
            accentShape[i] = std::lerp(neutral[i], target[i], std::abs(accent));

        const float room = p[7] * scalePercent;
        diffusePole = onePole(p[2] * (.95f - .40f * focus), rate);
        diffuseGain = .78f * level * (1 - .06f * focus) * (1 + std::min(0.0f, room));
        clapTail.trigger(rate, p[1] * (1 + .45f * std::min(0.0f, room)), 1.f);
        roomAmount = room;
        roomLevel = level;
        roomTail = {};
        if (room > 0)
        {
            roomPole = onePole(p[2] * .27f, rate);
            roomTail.trigger(rate, std::min(p[1] * 4.0f, 1050.0f), 1.f);
        }
        initialDelay = static_cast<std::uint16_t>(spacingSamples * .4624f);
    }
}

void ClapSnare::prepareSnare(float rate, const Settings& p, float snap) noexcept
{
    const float weight = p[9] * scalePercent;
    const float shape = p[10] * scalePercent;
    headBend = .70f * std::max(0.0f, -shape);
    headShape = std::max(0.0f, shape);
    const float wires = p[11] * scalePercent;
    const float tonalWeight = std::max(0.0f, weight);
    const float tailRatio = std::exp2(p[noisePitchIndex] / 12.0f);
    tailPitchOffset = tailRatio - 1;
    frequency = p[4] / rate;

    snareBodyGain = std::lerp(.48f - .35f * snap, 1.06f, tonalWeight) * (1 + std::min(0.0f, weight));
    body.trigger(rate, p[1] * (.65f + .98f * tonalWeight), 1.f);
    headMotion.trigger(rate, 100, 1);

    // One broad noise colour for the initial crack and the returning wires.
    // Pitch translates the whole band. Tone trims only its upper edge.
    const float wireFocus = std::max(0.0f, -weight);
    const float ratio = tailRatio * (1 - .6f * wireFocus);
    const auto pole = [rate, ratio](float hz)
    {
        const float g = std::tan(.5f * tau * std::min(hz * ratio / rate, .42f));
        return g / (1 + g);
    };
    wirePitchPole = pole(6200);
    wireTonePole = pole(p[12]);
    // Compensate for the noise bandwidth in octaves, keeping the amplitude envelope separate.
    const float trim = std::sqrt((rate / 44100.0f) * (snareToneParameter.initial / p[12]) / ratio);
    wireLevel = 3.47f * trim * (1 + snap) * (1 - .90f * tonalWeight);
    strikeGain = .65f + 3.8f * snap;
    const float longWires = std::max(0.0f, wires);
    wireGate = wireFocus * longWires;
    const float duration = 1.75f + 1.53f * std::min(0.0f, wires) + .80f * longWires + 1.35f * wireGate;
    wireTail.trigger(rate, p[1] * duration, 1.f);
    wireFadeScale = wireGate > .0001f ? 4.0f / (.48f * wireGate) : 0;
}

// A hit always restarts the oscillators and envelopes, never the noise seed.
// The lowest nonzero input velocity is 1/127, above the wire gate threshold.
void ClapSnare::restart(float velocity) noexcept
{
    remaining = durationFrames;
    if (snareMix > 0) {
        tone = overtone = {};
        body.level = velocity;
        headMotion.level = 1.f;
        wireZ1 = wireZ2 = wireZ3 = wireZ4 = 0;
        wireTail.level = wireFadeScale > 0 ? 1.f : velocity;
        wireGain = wireFadeScale > 0 ? wireLevel * velocity : wireLevel;
    }
    if (snareMix < 1) {
        clapState1 = clapState2 = resonanceZ1 = resonanceZ2 = 0;
        for (std::size_t i = 0; i < accents.size(); ++i)
            accents[i] = accentShape[i] * velocity * burstGain;
        clapTail.level = velocity;
        roomTail.level = roomAmount > 0 ? velocity * roomAmount * .24f * roomLevel : 0.f;
        burst = clapGain = diffuseNoise = roomNoise = 0;
        burstFrame = spacing - 1;
        burstsLeft = static_cast<std::uint8_t>(accents.size());
        tailDelay = initialDelay;
    }
}

float ClapSnare::nextSnare(float noiseSample) noexcept
{
    // Cascaded non-resonant trapezoidal one-poles, with a DC zero and three treble poles.
    const auto low = [](float input, float pole, float& state)
    {
        const float delta = (input - state) * pole;
        const float output = state + delta;
        state = output + delta;
        return output;
    };
    const float high = noiseSample - low(noiseSample, wirePitchPole, wireZ1);
    const float band = low(low(high, wirePitchPole, wireZ2), wirePitchPole, wireZ3);
    const float wire = low(band, wireTonePole, wireZ4) * wireGain;

    float wireAmplitude = wireTail.next();
    if (wireFadeScale > 0)
    {
        const float fade = std::clamp(wireAmplitude * wireFadeScale - 4.0f, 0.0f, 1.0f);
        // A noise-heavy, open snare has a short strike followed by a sustained wire bed.
        const float strike = std::max(0.0f, wireAmplitude * 8.0f - 7.0f);
        wireAmplitude = std::lerp(wireAmplitude, .42f + .58f * strike * strike, wireGate) * fade;
        if (fade == 0)
            wireTail.level = 0;
    }

    // The two 707 hits have a short crack, then the wires swell behind the head.
    const float motion = headMotion.active() ? headMotion.next() : 0;
    const float fast = motion * motion * motion;
    const float strike = fast * fast;
    const float tailMix = smooth(1.7f - 4.7f * motion);
    wireAmplitude *= .16f + strikeGain * strike + 1.05f * tailMix;

    // Keep the first strike at Body Pitch. As the wires return (~15–28 ms),
    // both head modes follow Noise Pitch without resetting either oscillator.
    const float headFrequency = frequency * (1 + tailPitchOffset * tailMix);
    const float fundamental = Oscillator::sine(tone.advance(headFrequency * (1 + headBend * motion)));
    const float upper = Oscillator::sine(overtone.advance(headFrequency * 1.91f));
    // Short, pitched shell impact above the two main head modes.
    const float third = fundamental * (3 - 4 * fundamental * fundamental);
    const float shell = third * (.36f * fast + .09f * motion) + .21f * fast * (2 * third * third - 1);
    const float base = fundamental * (1 - .92f * fast) + upper * (.16f + .25f * fast);
    const float shape = headShape * (.12f + .82f * motion);
    const float head = shell + (shape == 0.f ? base : base * upper <= 0.f
        ? shape * upper + (1.f - shape) * base : base + shape * (upper - base));
    // Round occasional coincident strike and head peaks before the shared output.
    return roundPeak(wire * wireAmplitude + head * body.next() * snareBodyGain);
}

float ClapSnare::next() noexcept
{
    // The block renderer bounds the loop by remaining.
    const float mix = nextMix();
    return mix * nextGain();
}

float ClapSnare::nextGain() noexcept
{
    // Keep the attacks and intrinsic body/wire contours, then close the entire bus smoothly.
    const float x = static_cast<float>(remaining--) * fadeScale;
    if (x >= 1.f) return 1.f;
    return x * x * (3 - 2 * x);
}

float ClapSnare::nextMix() noexcept
{
    const bool clapActive = snareMix < 1 && (clapTail.active() || roomTail.active());
    const bool snareActive = snareMix > 0 && (wireTail.active() || body.active());
    if (!clapActive && !snareActive)
        return 0;

    const float whiteNoise = noise.next();
    float clap = 0;
    if (clapActive)
    {
        const float input = resonanceInput * whiteNoise;
        const float resonantNoise = input + resonanceZ1;
        resonanceZ1 = resonanceZ2 - resonanceA1 * resonantNoise;
        resonanceZ2 = -input - resonanceA2 * resonantNoise;
        float clapNoise;
        if (upperMids)
        {
            const float band = whiteNoise + clapState1;
            clapState1 = clapState2 - clapPole1 * band;
            clapState2 = -whiteNoise - clapPole2 * band;
            clapNoise = resonantNoise + band;
        }
        else
        {
            clapState1 += clapPole1 * (whiteNoise - clapState1);
            const float combined = (whiteNoise - clapState1) + resonantNoise;
            const float delta = (combined - clapState2) * clapPole2;
            clapNoise = clapState2 + delta;
            clapState2 = clapNoise + delta;
        }
        if (burstsLeft > 0 && ++burstFrame == spacing)
        {
            burst = accents[accents.size() - burstsLeft];
            burstFrame = 0;
            --burstsLeft;
        }
        if (burst + clapGain > .00001f)
        {
            clapGain += clapAttack * (burst - clapGain);
            burst *= burstDecay;
            clap = clapNoise * clapGain;
        }
        if (burstsLeft == 0)
        {
            if (tailDelay > 0)
                --tailDelay;
            else
            {
                diffuseNoise += diffusePole * (clapNoise - diffuseNoise);
                clap += diffuseNoise * clapTail.next() * diffuseGain;
                if (roomTail.active())
                {
                    roomNoise += roomPole * (clapNoise - roomNoise);
                    clap += roomNoise * roomTail.next();
                }
            }
        }
    }

    const float snare = snareActive ? nextSnare(whiteNoise) : 0;
    // Keep the relative mix linear and compensate for the dip between the two voices.
#ifdef FREAKIT_EURO_STANDARD
    constexpr float snareTrim = .6638937f; // +3 dB on the separate AV Snare
#else
    constexpr float snareTrim = .47f;
#endif
    if (snareMix == 0.f) return roundPeak(clap);
    const float snareLevel = snareTrim * snare;
    if (snareMix == 1.f) return roundPeak(snareLevel);
    // Mix is bounded to 1..99% here. Match the original rounding for
    // opposite polarities without the extrapolation checks of std::lerp.
    const float mixed = clap * snareLevel <= 0.f
        ? snareMix * snareLevel + (1.f - snareMix) * clap
        : clap + snareMix * (snareLevel - clap);
    return roundPeak(mixGain * mixed);
}

void SnareOutputGate::prepare(float newRate) noexcept
{
    const float rate = sampleRate(newRate);
    samplesPerMs = .001f * rate;
    inverseRelease = 1.0f / (2 * samplesPerMs);
    levelDecay = std::exp(-1.0f / (.012f * rate));
    gainPole = onePole(160, rate);
    depth = 0;
}

void SnareOutputGate::trigger(float amount, float holdMs) noexcept
{
    depth = std::isfinite(amount) ? std::clamp(amount, 0.0f, 100.0f) * scalePercent : 0;
    const auto& hold = snareGateHoldParameter;
    holdMs = std::isfinite(holdMs) ? std::clamp(holdMs, hold.minimum, hold.maximum) : hold.initial;
    remaining = static_cast<unsigned>(holdMs * samplesPerMs + .5f);
    strikePeak = envelope = 0;
    sustain = 1;
}

float SnareOutputGate::gain(float peak) noexcept
{
    if (remaining == 0)
        return 1 - depth;

    // Upward compression follows each hit's peak and lifts its quieter tail.
    strikePeak = std::max(strikePeak, peak);
    envelope = std::max(peak, envelope * levelDecay);
    // The gain is clamped to [1,4]. Skip division and sqrt at either limit.
    const float reference = .45f * strikePeak;
    const float level = std::max(envelope, .00001f);
    const float target = reference <= level ? 1.f :
                         reference >= 16.f * level ? 4.f : std::sqrt(reference / level);
    sustain += gainPole * (target - sustain);
    const float open = std::min(1.0f, static_cast<float>(remaining--) * inverseRelease);
    // Both endpoints are positive and depth is in [0,1].
    const float targetGain = open * sustain;
    return depth == 1.f ? targetGain : 1.f + depth * (targetGain - 1.f);
}


struct State {
    ClapSnare voice;
    SnareOutputGate gate;
    float preparedRate{};
    uint8_t settings[ACP_COUNT]{};
};
static_assert(sizeof(State) <= sizeof(AcpStorage) && alignof(State) <= alignof(AcpStorage));

// The original retired Clap Snap and Resonance slots have no DSP inputs.
constexpr AcpControl controls[] = {
    {"Snare Mix", "%", 0, 0, 0},
    {"Clap Pitch", "st", 1, 50, 1},
    {"Body Pitch", "Hz", 2, 17, 0},
    {"Noise Pitch", "st", 3, 50, 1},
    {"Decay Time", "ms", 0, 22, 0},
    {"Gate Time", "ms", 0, 31, 0},
    {"Gate Amount", "%", 0, 0, 0},
    {"Clap Spacing", "ms", 1, 29, 0},
    {"Accent", "%", 1, 50, 1},
    {"Clap Room", "%", 1, 50, 1},
    {"Snare Body", "%", 2, 86, 1},
    {"Head Shape", "%", 2, 32, 1},
    {"Wires", "%", 3, 50, 1},
    {"Clap Tone", "Hz", 1, 30, 0},
    {"Snare Tone", "Hz", 4, 56, 0},
    {"Snare Snap", "%", 4, 65, 0},
};
constexpr unsigned char source[] = {0, 14, 4, 15, 1, 16, 17, 5, 8, 7, 9, 10, 11, 2, 12, 13};
static_assert(std::size(controls) == ACP_COUNT && std::size(source) == ACP_COUNT);
}

const AcpControl *acp_control(unsigned index) {
    return index < ACP_COUNT ? controls + index : nullptr;
}

float acp_value(unsigned index, unsigned raw) {
    if (index >= ACP_COUNT) return 0;
    raw = std::min(raw, 100u);
    if (index == ACP_SNARE_MIX) return float(raw);
    const auto& spec = index == ACP_GATE_TIME ? snareGateHoldParameter :
                       index == ACP_GATE_AMOUNT ? snareGateCutParameter : clapParameters[source[index]];
    // Anchor the factory value exactly even when it falls between two panel steps.
    const unsigned center = controls[index].initial;
    if (raw == center) return spec.initial;
    if (raw < center) return spec.minimum + (spec.initial - spec.minimum) * float(raw) / float(center);
    return spec.initial + (spec.maximum - spec.initial) * float(raw - center) / float(100 - center);
}

void acp_reset(AcpStorage *storage, float rate) {
    auto *s = new (storage->data) State{};
    s->gate.prepare(rate);
}

void acp_render(AcpStorage *storage, float rate, const uint8_t *values, unsigned hit, float *out, unsigned frames) {
    auto& s = *std::launder(reinterpret_cast<State *>(storage->data));
    if (hit & 127u) {
        if (rate != s.preparedRate || std::memcmp(s.settings, values, ACP_COUNT)) {
            Settings p{};
            for (unsigned i = 0; i < ACP_COUNT; ++i)
                if (source[i] < p.size()) p[source[i]] = acp_value(i, values[i]);
            p[0] *= .01f;
            s.voice.prepareHit(rate, p);
            std::memcpy(s.settings, values, ACP_COUNT);
            s.preparedRate = rate;
        }
        s.voice.restart((hit & 127u) / 127.f);
        s.gate.trigger(acp_value(ACP_GATE_AMOUNT, values[ACP_GATE_AMOUNT]), acp_value(ACP_GATE_TIME, values[ACP_GATE_TIME]));
    }
    const unsigned n = std::min(frames, s.voice.remaining);
    for (unsigned i = 0; i < n; ++i) out[i] = s.voice.next();
    if (s.gate.enabled())
        for (unsigned i = 0; i < n; ++i)
            out[i] = std::clamp(out[i] * s.gate.gain(std::abs(out[i])), -1.f, 1.f);
    if (n < frames) std::memset(out + n, 0, (frames - n) * sizeof(float));
}
