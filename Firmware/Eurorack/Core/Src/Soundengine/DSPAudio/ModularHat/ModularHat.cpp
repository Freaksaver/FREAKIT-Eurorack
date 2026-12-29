/* HI-HAT DSP extracted from Freaksaver Modular Drums. See PROVENANCE.md. */
#include "Soundengine/DSPAudio/ModularHat.h"
#ifdef FREAKIT_DESKTOP_RACK
#include "Soundengine/DesktopVoices.h"
#endif
#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <span>

namespace md {
namespace {
struct Parameter
{
    const char* id;
    const char* name;
    const char* unit;
    float minimum, maximum, initial, interval;
};
using Settings = std::array<float, 12>;

inline constexpr float hatPitchSpan = 5;
inline constexpr float hatPitchUnity = 205;
inline constexpr float hatPitchLimitRatio = 1.33483985f; // 2^(5/12)
inline constexpr Parameter hatPitchParameter{"pitch", "Pitch", "st", hatPitchUnity / hatPitchLimitRatio,
                                              hatPitchUnity * hatPitchLimitRatio, hatPitchUnity, 0};
inline constexpr Parameter hatLowParameter{"low", "Body", "dB", 0, 6, 0, .1f};
inline constexpr Parameter hatLowCutParameter{"lowcut", "HPF", "Hz", 400, 4500, 900, 10};
inline constexpr Parameter hatSourceParameter{"source", "Source", "", 0, 1, 0, 1};
inline constexpr std::size_t hatSourceIndex = 6;

constexpr Parameter hatParameters[]{
    {"decay", "Hold", "ms", 0, 500, 32, 1},
    {"tone", "Tone", "Hz", 1000, 14000, 14000, 10},
    {"metal", "Decay", "ms", 0, 100, 18, 1},
    hatPitchParameter,
    hatLowParameter,
    hatLowCutParameter,
    hatSourceParameter
};

constexpr float tau = 6.28318530718f;

#include "HH1.wav.inc"
#include "HH2.wav.inc"

constexpr std::array<std::span<const std::int16_t>, 2> hatSources{hh1Pcm, hh2Pcm};

// The fixed-point cursor preserves fractional pitch through the long open recording.
constexpr unsigned hatFractionBits = 14;
constexpr std::uint32_t hatPhaseOne = 1u << hatFractionBits;
constexpr unsigned hatPhases = 64;
constexpr unsigned hatTaps = 8;
constexpr int hatRadius = hatTaps / 2;

static_assert(std::size(hh1Pcm) < (1u << (32 - hatFractionBits)));
static_assert(std::size(hh2Pcm) < (1u << (32 - hatFractionBits)));

constexpr double sinc(double value) noexcept
{
    if (value == 0)
        return 1;

    constexpr double pi = 3.14159265358979323846;
    const auto nearest = static_cast<int>(value + (value < 0 ? -.5 : .5));
    const double angle = pi * (value - nearest);
    double sum = angle, term = angle;
    for (int n = 1; n <= 8; ++n)
    {
        term *= -angle * angle / ((2 * n) * (2 * n + 1));
        sum += term;
    }
    return (nearest % 2 == 0 ? sum : -sum) / (pi * value);
}

consteval auto makeHatKernel()
{
    std::array<std::array<float, hatTaps>, hatPhases + 1> kernel{};
    for (unsigned phase = 0; phase <= hatPhases; ++phase)
    {
        auto& row = kernel[phase];
        const double fraction = static_cast<double>(phase) / hatPhases;
        float weight = 0;
        for (unsigned tap = 0; tap < hatTaps; ++tap)
        {
            const double distance = static_cast<int>(tap) - (hatRadius - 1) - fraction;
            row[tap] = static_cast<float>(sinc(distance) * sinc(distance / hatRadius));
            weight += row[tap];
        }
        for (auto& coefficient : row)
            coefficient /= weight;
    }
    return kernel;
}

constexpr auto hatKernel = makeHatKernel();

float readHatSample(std::span<const std::int16_t> pcm, std::uint32_t position, float mix) noexcept
{
    const auto frame = position >> hatFractionBits;
    const auto subframe = position & (hatPhaseOne - 1);
    if (subframe == 0)
        return pcm[frame];

    float filtered = 0;
    if (mix > 0)
    {
        constexpr auto phaseWidth = hatPhaseOne / hatPhases;
        const auto& coefficients = hatKernel[(subframe + phaseWidth / 2) / phaseWidth];
        const int first = static_cast<int>(frame) - (hatRadius - 1);
        if (first >= 0 && frame + hatRadius < pcm.size())
        {
            const auto* samples = pcm.data() + first;
            for (unsigned tap = 0; tap < hatTaps; ++tap)
                filtered += coefficients[tap] * samples[tap];
        }
        else
        {
            const int last = static_cast<int>(pcm.size()) - 1;
            for (unsigned tap = 0; tap < hatTaps; ++tap)
                filtered += coefficients[tap] * pcm[std::clamp(first + static_cast<int>(tap), 0, last)];
        }
        if (mix == 1)
            return filtered;
    }
    const float fraction = static_cast<float>(subframe) / hatPhaseOne;
    const float linear = std::lerp(static_cast<float>(pcm[frame]), static_cast<float>(pcm[frame + 1]), fraction);
    return std::lerp(linear, filtered, mix);
}

float onePole(float hz, float rate) noexcept
{
    return 1.0f - std::exp(-tau * std::clamp(hz, 1.0f, rate * .45f) / rate);
}

float limit(float x) noexcept { return std::clamp(x, -.98f, .98f); }

} // namespace

namespace dsp {

struct Oscillator
{
    static float sine(float phase) noexcept;
};

struct Noise
{
    std::uint32_t state{0x12345678};
    float next() noexcept;
};

struct Hat
{
    void trigger(float rate, const Settings&, float velocity, int note, bool fullEQ) noexcept;
    bool retrigger(float rate, const uint8_t *bytes, float velocity, bool open) noexcept;
    float next() noexcept;
    bool active() const noexcept { return filterRemaining != 0; }

private:
    template <std::size_t Stages>
    struct HighPass
    {
        using Damping = std::array<float, Stages>;
        void configure(float rate, float cutoff, const Damping& damping) noexcept;
        float next(float input, const Damping& damping) noexcept;

        void clear() noexcept {
            for (auto& stage : stages) stage.band = stage.low = 0.f;
        }
        struct Stage { float scale{}, band{}, low{}; };
        std::array<Stage, Stages> stages{};
        float coefficient{};
    };

    // Per voice, including the EQ version and the separate open decay.
    std::array<uint8_t, MH_PARAM_COUNT> lastControls{};
    uint8_t lastEQ{}, lastOpenDecay{};
    bool lastOpen{};
    float lastRate{};
    unsigned bodyFramesAtHit{}, tailFramesAtHit{};
    std::uint32_t position{}, step{};
    unsigned bodyRemaining{}, tailRemaining{}, filterRemaining{};
    float outputCutoff{};
    float gain{}, inverseTail{}, interpolationMix{}, toneMix{}, toneGain{1};
    float toneInput{}, toneFeedback1{}, toneFeedback2{}, toneState1{}, toneState2{};
    float lowDirect{1}, lowFeedforward{}, lowFeedback{}, lowState{};
    Noise lowNoise;
    HighPass<2> noiseHighPass;
    HighPass<4> outputHighPass;
    float noiseAmount{}, envelopePole{}, noiseEnvelope{}, noisePole{}, noiseLow1{}, noiseLow2{};
    bool useHH2{};

    void configureTone(float rate, float cutoff, float pitchRatio) noexcept;
};

float Oscillator::sine(float phase) noexcept
{
    if (phase >= 1)
        phase -= std::floor(phase);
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

namespace {
// Inverse Q of the fourth- and eighth-order Butterworth sections.
constexpr std::array hatNoiseDamping{1.84775907f, .76536686f};
constexpr std::array hatOutputDamping{1.96157056f, 1.66293922f, 1.11114047f, .39018064f};
}

template <std::size_t Stages>
void Hat::HighPass<Stages>::configure(float rate, float cutoff, const Damping& damping) noexcept
{
    coefficient = std::tan(.5f * tau * std::min(cutoff / rate, .45f));
    for (std::size_t i = 0; i < Stages; ++i)
        stages[i] = {1 / (1 + coefficient * (coefficient + damping[i])), 0, 0};
}

template <std::size_t Stages>
float Hat::HighPass<Stages>::next(float input, const Damping& damping) noexcept
{
    for (std::size_t i = 0; i < Stages; ++i)
    {
        auto& state = stages[i];
        const float band = state.scale * (state.band + coefficient * (input - state.low));
        const float low = state.low + coefficient * band;
        state.band = 2 * band - state.band;
        state.low = 2 * low - state.low;
        input -= damping[i] * band + low;
    }
    return input;
}

bool Hat::retrigger(float rate, const uint8_t *bytes, float velocity, bool open) noexcept
{
    const uint8_t decay = open ? bytes[MH_OPEN_DECAY] : 0;
    if (lastRate != rate || lastOpen != open || lastEQ != bytes[MH_EQ_BYTE] ||
        lastOpenDecay != decay || std::memcmp(lastControls.data(), bytes, lastControls.size())) {
        lastRate = rate;
        lastOpen = open;
        lastEQ = bytes[MH_EQ_BYTE];
        lastOpenDecay = decay;
        std::memcpy(lastControls.data(), bytes, lastControls.size());
        return false;
    }

    // Only the output filter rings across overlapping hits. The noise RNG
    // also continues, while all other filter memories restart at zero.
    if (!filterRemaining && outputCutoff > 0) outputHighPass.configure(rate, outputCutoff, hatOutputDamping);
    filterRemaining = static_cast<unsigned>(rate * .024f + .5f);
    position = 0;
    bodyRemaining = bodyFramesAtHit;
    tailRemaining = tailFramesAtHit;
    gain = (useHH2 ? .38f : 1.0f) * velocity / 32768.0f;
    toneState1 = toneState2 = lowState = 0.f;
    if (noiseAmount > 0) {
        noiseEnvelope = noiseLow1 = noiseLow2 = 0.f;
        noiseHighPass.clear();
    }
    return true;
}

void Hat::trigger(float rate, const Settings& p, float velocity, int note, bool fullEQ) noexcept
{
    const float cutoffHz = fullEQ ? p[5] : hatLowCutParameter.minimum;
    if (filterRemaining == 0 || outputCutoff != cutoffHz)
    {
        outputCutoff = cutoffHz;
        if (outputCutoff > 0) outputHighPass.configure(rate, outputCutoff, hatOutputDamping);
    }
    // Let the output filter settle after the playback envelope closes.
    filterRemaining = static_cast<unsigned>(rate * .024f + .5f);
    position = 0;
    useHH2 = p[hatSourceIndex] >= .5f;
    const float pitchRatio = p[3] / hatPitchParameter.initial;
    step = static_cast<std::uint32_t>(hatSampleRate / rate * pitchRatio * hatPhaseOne + .5f);
    // Keep the previous interpolation for larger steps, where restoring the top octave would also amplify aliasing.
    const float playbackStep = static_cast<float>(step) / hatPhaseOne;
    interpolationMix = std::clamp(1.0f - 8.0f * (playbackStep - 1), 0.0f, 1.0f);
    // Match the louder HH2 recording to the HH1 attack and leave room for Tone and LowCut.
    gain = (useHH2 ? .38f : 1.0f) * velocity / 32768.0f;
    float bodyFrames = rate * .001f * p[0];
    if (note == 46)
    {
        const float amount = p[0] / hatParameters[0].maximum;
        const float sourceFrames = static_cast<float>(hatSources[useHH2].size() - 1) * hatPhaseOne / static_cast<float>(step);
        bodyFrames = sourceFrames * (7.2f * amount / (1 + 6.2f * amount));
    }
    bodyRemaining = static_cast<unsigned>(bodyFrames + .5f);
    // At zero Tail, use only a brief fade to keep the cut from clicking.
    tailRemaining = std::max(1u, static_cast<unsigned>(rate * .001f * std::max(.5f, p[2]) + .5f));
    bodyFramesAtHit = bodyRemaining;
    tailFramesAtHit = tailRemaining;
    inverseTail = 1.0f / static_cast<float>(tailRemaining);
    configureTone(rate, p[1], pitchRatio);

    lowDirect = 1;
    lowState = 0;
    noiseAmount = 0;
    // Body shapes the layer independently. HPF follows the complete mix.
    const float cutoff = fullEQ ? hatLowCutParameter.minimum : p[5];
    if ((fullEQ && p[4] == 0) || cutoff >= hatLowCutParameter.maximum)
        return;

    if (p[4] > 0)
    {
        const float shelf = std::pow(10.0f, p[4] * .025f);
        const float pole = onePole(3200 / shelf, rate);
        const float boost = .5f * (shelf * shelf - 1) * pole;
        lowFeedback = pole - 1;
        lowDirect = 1 + boost;
        lowFeedforward = lowFeedback + boost;
    }

    constexpr float noiseTop = 3000;
    // Let the noise layer fade out as LowCut passes its upper band edge.
    const float cutGain = std::min(1.0f, (hatLowCutParameter.maximum - cutoff)
                                         / (hatLowCutParameter.maximum - noiseTop));
    const float noiseLevel = p[4] > 0 ? p[4] : hatLowParameter.maximum;
    noiseAmount = (3.6f * noiseLevel / hatLowParameter.maximum) * cutGain;
    noiseHighPass.configure(rate, cutoff, hatNoiseDamping);
    noisePole = onePole(noiseTop, rate);
    envelopePole = onePole(45, rate);
    noiseEnvelope = noiseLow1 = noiseLow2 = 0;
}

void Hat::configureTone(float rate, float cutoff, float pitchRatio) noexcept
{
    const auto& tone = hatParameters[1];
    toneMix = 0;
    toneGain = 1;
    toneState1 = toneState2 = 0;
    if (cutoff >= tone.maximum)
        return;

    const float top = std::min(tone.maximum, .5f * rate);
    toneMix = std::clamp((top - cutoff) / (.17f * (top - tone.minimum)), 0.0f, 1.0f);
    if (toneMix == 0)
        return;

    // Audio EQ Cookbook low-pass biquad with a small resonant bump.
    constexpr float resonanceQ = .94f;
    const float halfPhase = .5f * std::min(cutoff, .45f * rate) / rate;
    const float sine = Oscillator::sine(halfPhase);
    const float cosine = Oscillator::sine(.25f + halfPhase);
    const float alpha = sine * cosine / resonanceQ;
    const float normalize = 1 / (1 + alpha);
    toneInput = sine * sine * normalize;
    toneFeedback1 = -2 * (1 - 2 * sine * sine) * normalize;
    toneFeedback2 = (1 - alpha) * normalize;

    // Estimate the filter's effect on the measured attack spectrum of each take.
    struct SpectrumBand { float hz, energy; };
    constexpr std::array hh1Bands{
        SpectrumBand{2670, .001f}, SpectrumBand{4300, .013f}, SpectrumBand{5500, .040f},
        SpectrumBand{6700, .360f}, SpectrumBand{7400, .250f}, SpectrumBand{8650, .120f},
        SpectrumBand{10700, .130f}, SpectrumBand{13100, .070f}, SpectrumBand{15600, .016f}
    };
    constexpr std::array hh2Bands{
        SpectrumBand{694, .027895f}, SpectrumBand{1781, .056659f}, SpectrumBand{3040, .030489f},
        SpectrumBand{4158, .107399f}, SpectrumBand{5866, .150723f}, SpectrumBand{7551, .219256f},
        SpectrumBand{9643, .160876f}, SpectrumBand{12009, .137934f}, SpectrumBand{17275, .108770f}
    };
    const auto& bands = useHH2 ? hh2Bands : hh1Bands;
    float filteredEnergy = 0;
    for (const auto& reference : bands)
    {
        const float phase = reference.hz * pitchRatio / rate;
        const float foldedPhase = phase - std::floor(phase);
        const float waveSin = Oscillator::sine(foldedPhase);
        const float waveCos = Oscillator::sine(foldedPhase + .25f);
        const float denominatorReal = 1 + toneFeedback1 * waveCos + toneFeedback2 * (2 * waveCos * waveCos - 1);
        const float denominatorImaginary = waveSin * (toneFeedback1 + 2 * toneFeedback2 * waveCos);
        const float numerator = 2 * toneInput * (1 + waveCos);
        const float mixedReal = std::lerp(denominatorReal, numerator * waveCos, toneMix);
        const float mixedImaginary = std::lerp(denominatorImaginary, numerator * waveSin, toneMix);
        filteredEnergy += reference.energy * (mixedReal * mixedReal + mixedImaginary * mixedImaginary)
            / (denominatorReal * denominatorReal + denominatorImaginary * denominatorImaginary);
    }
    toneGain = 1 / std::sqrt(std::max(.000075f, filteredEnergy));
}

[[gnu::always_inline]] inline float Hat::next() noexcept
{
    const auto pcm = hatSources[useHH2];
    const auto frame = position >> hatFractionBits;
    if (frame + 1 >= pcm.size() || (bodyRemaining == 0 && tailRemaining == 0))
    {
        if (filterRemaining == 0)
            return 0;
        --filterRemaining;
        return outputCutoff > 0 ? outputHighPass.next(0, hatOutputDamping) : 0;
    }

    const float source = readHatSample(pcm, position, interpolationMix);
    float sample = source;
    position += step;
    if (toneMix > 0)
    {
        const float feed = toneInput * source;
        const float filtered = feed + toneState1;
        toneState1 = 2 * feed - toneFeedback1 * filtered + toneState2;
        toneState2 = feed - toneFeedback2 * filtered;
        sample = toneGain * std::lerp(source, filtered, toneMix);
    }
    if (lowDirect != 1)
    {
        const float warmed = lowDirect * sample + lowState;
        lowState = lowFeedforward * sample - lowFeedback * warmed;
        sample = warmed;
    }
    if (noiseAmount > 0)
    {
        noiseEnvelope += envelopePole * (std::abs(source) - noiseEnvelope);
        noiseLow1 += noisePole * (lowNoise.next() - noiseLow1);
        noiseLow2 += noisePole * (noiseLow1 - noiseLow2);
        sample += noiseAmount * noiseEnvelope * noiseHighPass.next(noiseLow2, hatNoiseDamping);
    }
    float fade = 1;
    if (bodyRemaining > 0)
        --bodyRemaining;
    else
        fade = static_cast<float>(tailRemaining--) * inverseTail;
    const float mixed = sample * gain * fade;
    return limit(outputCutoff > 0 ? outputHighPass.next(mixed, hatOutputDamping) : mixed);
}

} // namespace dsp
} // namespace md

namespace {
constexpr ModularHatControl controls[] = {
    {"Hold", "ms", 1, 127, 8},
    {"Tone", "Hz", 0, 127, 127},
    {"Decay", "ms", 1, 100, 18},
    {"Pitch", "st", 0, 127, 64},
    {"Body", "dB", 2, 60, 0},
    {"HPF", "Hz", 0, 127, 15},
    {"Source", "", 0, 1, 0},
};
static_assert(std::size(controls) == MH_PARAM_COUNT && MH_PARAM_COUNT <= 32);
#ifdef FREAKIT_EURO_STANDARD
constexpr ModularHatControl openLevelControl{"Open volume", "%", 2, 100, 100};
constexpr ModularHatControl closedLevelControl{"Closed volume", "%", 2, 100, 100};
#endif
constexpr ModularHatControl openDecayControl{"Open Decay", "ms", 1, 127, 0};
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    md::dsp::Hat v_voices[6];
} ModularHatHostState;
LXR_HOST_STATE(ModularHatHostState, ModularHat, {
})
#define voices (hostState()->v_voices)
#else
#ifdef FREAKIT_DESKTOP_RACK
DesktopSlots<md::dsp::Hat, DesktopHatSlots, &DesktopVoiceMap::hat> voices;
#else
md::dsp::Hat voices[6];
#endif
#endif

float mapValue(unsigned raw, const ModularHatControl& control, const md::Parameter& parameter)
{
    if (raw < control.initial)
        return std::lerp(parameter.minimum, parameter.initial, float(raw) / control.initial);
    if (raw == control.initial)
        return parameter.initial;
    return std::lerp(parameter.initial, parameter.maximum,
                     float(raw - control.initial) / (control.maximum - control.initial));
}
}

const ModularHatControl *modular_hat_control(unsigned index)
{
#ifdef FREAKIT_EURO_STANDARD
    if (index == MH_OPEN_VOL) return &openLevelControl;
    if (index == MH_CLOSED_VOL) return &closedLevelControl;
#endif
    if (index == MH_OPEN_DECAY) return &openDecayControl;
    return index < MH_PARAM_COUNT ? &controls[index] : nullptr;
}

float modular_hat_value(unsigned index, unsigned value)
{
    const auto *control = modular_hat_control(index);
    if (!control) return 0;
    unsigned raw = std::min(value, unsigned(control->maximum));
    // Retain the 900 Hz default at 15 and the original upper curve.
    if (index == MH_LOW_CUT && raw < control->initial)
        return std::lerp(20.f, md::hatLowCutParameter.initial, float(raw) / control->initial);
    if (index == MH_OPEN_VOL || index == MH_CLOSED_VOL) return raw;
    if (index == MH_OPEN_DECAY) return 4.f * raw;
    if (index == MH_PITCH) {
        const int offset = int(raw) - control->initial;
        return md::hatPitchSpan * offset / (offset < 0 ? 64.0f : 63.0f);
    }
    return mapValue(raw, *control, md::hatParameters[index]);
}

float modular_hat_cutoff(unsigned raw, unsigned eq)
{
    if (eq == MH_EQ_CONTINUOUS) return modular_hat_value(MH_LOW_CUT, raw);
    raw = std::min(raw, 127u);
    return eq == MH_EQ_FULL && raw == 127 ? 0.f
        : mapValue(raw, controls[MH_LOW_CUT], md::hatLowCutParameter);
}

void modular_hat_reset(unsigned channel) { voices[channel] = {}; }

void modular_hat_trigger(unsigned channel, float rate, const uint8_t *bytes, float velocity, uint8_t open)
{
    auto& voice = voices[channel];
#ifdef FREAKIT_EURO_STANDARD
    if (bytes[MH_LEVEL_TAG_BYTE] == MH_LEVEL_TAG)
        velocity *= std::min<unsigned>(bytes[open ? MH_OPEN_VOL : MH_CLOSED_VOL], 100) * .01f;
#endif
    if (voice.retrigger(rate, bytes, velocity, open != 0)) return;
    md::Settings settings{};
    for (unsigned index = 0; index < MH_PARAM_COUNT; ++index)
        settings[index] = modular_hat_value(index, bytes[index]);
    // Zero is the unused byte in old kits: keep using their original decay.
    if (open && bytes[MH_OPEN_DECAY]) settings[MH_TAIL] = modular_hat_value(MH_OPEN_DECAY, bytes[MH_OPEN_DECAY]);
    settings[MH_PITCH] = md::hatPitchUnity * std::exp2(settings[MH_PITCH] / 12.0f);
    // Unmarked kits filtered only noise. 0x71 used 400 Hz and a bypass at 127.
    const bool continuous = bytes[MH_EQ_BYTE] == MH_EQ_CONTINUOUS;
    const bool previous = bytes[MH_EQ_BYTE] == MH_EQ_FULL;
    if (!continuous) settings[MH_LOW_CUT] = modular_hat_cutoff(bytes[MH_LOW_CUT], bytes[MH_EQ_BYTE]);
    voice.trigger(rate, settings, velocity, open ? 46 : 42, continuous || previous);
}

void modular_hat_render(unsigned channel, float *samples, unsigned frames)
{
    auto& voice = voices[channel];
    if (!voice.active()) {
        std::fill_n(samples, frames, 0.0f);
        return;
    }
    for (unsigned i = 0; i < frames; ++i)
        samples[i] = voice.next();
}
