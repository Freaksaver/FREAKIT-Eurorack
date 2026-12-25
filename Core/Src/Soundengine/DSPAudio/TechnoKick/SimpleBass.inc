// SPDX-License-Identifier: GPL-3.0-only
// AV Simple Bass. Reuse AKK's phase clock, waveform helpers and control rate.
// Trigger-only notes release at the end of decay. Chromatic notes follow their gate.
struct SimpleBass {
    struct Point { float freq, amp; };
    Point current{}, delta{};
    float dt = 0, targetIncrement = 0, bendSpan = 0, inverseBendFrames = 0, bendShape = 0;
    float duration = 0, inverseDuration = 0, inverseReleaseFrames = 0;
    float attack = 0, sustain = 0, releaseGain = 0;
    unsigned releaseAt = 0, releaseFrames = 0, autoReleaseAt = 0;
    bool held = false, released = false;

    void noteOff() {
        if (released || !remaining) return;
        releaseAt = clock;
        releaseGain = current.amp;
        released = true;
        remaining = releaseFrames + unsigned(.075f / dt);
        segment = 0;
    }
    float gain = 0, last = 0, bridge = 0, dcOut = 0, dcIn = 0, dcPole = 0;
    unsigned bendFrames = 0;
    unsigned clock = 0, remaining = 0, wave = 0, segment = 0, peakFrame = 0;
    uint32_t phase = 0;

    // A single low-pass provides the bass band. Add a signed fraction after
    // channel Drive. Keep the 0 dB path bit-transparent and skip its filter.
    float subLow = 0, subAmount = 0;
    unsigned subRaw = ASB_SUB_CENTER;

    void sub(float *samples, unsigned frames, unsigned raw, float rate) {
        if (!frames) return;
        if (!raw) raw = ASB_SUB_CENTER;
        if (raw == ASB_SUB_CENTER && subRaw == ASB_SUB_CENTER) return;
        constexpr float omega = 6.283185307f * 70.f;
        const float k = omega / (rate + .5f * omega);
        float low = subLow;
        if (raw == subRaw) {
            for (unsigned i = 0; i < frames; ++i) {
                low += k * (samples[i] - low);
                samples[i] += subAmount * low;
            }
        } else {
            // Ramp gain for one block on edits, modulation and bypass changes.
            const float db = techno_kick_value(ASB_SUB_DISPLAY, raw);
            const float target = std::exp2(db / 6.02059991f) - 1.f;
            const float step = (target - subAmount) / frames;
            for (unsigned i = 0; i < frames; ++i) {
                low += k * (samples[i] - low);
                subAmount += step;
                samples[i] += subAmount * low;
            }
            subAmount = target;
            subRaw = raw;
        }
        subLow = raw == ASB_SUB_CENTER || std::abs(low) < 1e-20f ? 0.f : low;
    }

    Point at(unsigned frame) const {
        const float t = frame * dt;
        float freq = targetIncrement;
        if (frame < bendFrames) {
            // Quadratic glide in Hz. Shape in [-1, 1] keeps both directions monotonic.
            const float x = frame * inverseBendFrames;
            freq -= bendSpan * ((1.f - x) * (1.f - bendShape * x));
        }
        if (released) {
            const float tail = std::max(0.f, 1.f - (frame-releaseAt)*inverseReleaseFrames);
            return {freq, releaseGain*tail};
        }
        const float amp = frame < peakFrame ? smooth(float(frame)/peakFrame)
            : sustain + (1.f-sustain)*std::clamp(1.f-(t-attack)*inverseDuration, 0.f, 1.f);
        return {freq, amp*gain};
    }

    void hit(const uint8_t *values, float velocity, float rate) {
        const auto value = [values](unsigned i) { return techno_kick_value(asb_display_index(i), values[i]); };
        const float interval = 1.f / rate;
        if (dt != interval) {
            dt = interval;
            dcPole = std::exp(-6.283185307f * 2.f * dt);
        }
        bridge = remaining ? last : 0.f;
        phase = clock = segment = 0;
        gain = velocity * velocity;
        const unsigned octave = std::min<unsigned>(values[ASB_OCTAVE], 3);
        const float start = value(TK_TUNE) * dt * float(1u << octave);
        const float depth = value(TK_DEPTH);
        bendFrames = depth == 0.f ? 0u : unsigned(std::lround(value(TK_SWEEP)*.001f*rate));
        targetIncrement = start;
        if (bendFrames) {
            const float octaves = depth * (value(TK_DIRECTION) > 0 ? 1.f/12.f : -1.f/12.f);
            targetIncrement = start * std::exp2(octaves);
            bendSpan = targetIncrement - start;
            inverseBendFrames = 1.f / bendFrames;
            const float curve = value(TK_PITCH_CURVE);
            bendShape = (curve - 1.f) * (curve < 1.f ? 2.f : .5f);
        }
        wave = unsigned(value(TK_WAVE));
        peakFrame = unsigned(std::lround(value(TK_ATTACK)*.001f*rate));
        attack = peakFrame * dt;
        duration = value(TK_DECAY) * .001f;
        inverseDuration = 1.f / duration;
        sustain = value(ASB_SUSTAIN) * .01f;
        releaseFrames = std::max(1u, unsigned(std::lround(value(TK_RELEASE)*.001f*rate)));
        inverseReleaseFrames = 1.f/releaseFrames;
        autoReleaseAt = peakFrame + unsigned(std::lround(duration*rate));
        held = released = false;
        remaining = gain > 0 ? UINT32_MAX : 0;
        // Always start on the played note, including retriggers.
        current = {start, peakFrame ? 0.f : gain};
    }

    void render(float *out, unsigned frames, float ratio) {
        unsigned i = 0;
        for (; i < frames && remaining; ++i, ++clock, --remaining) {
            if (!segment) {
                // Land on the peak even when the attack is shorter than one control interval.
                segment = clock < peakFrame ? std::min(controlFrames, peakFrame-clock) : controlFrames;
                if (clock < bendFrames) segment = std::min(segment, bendFrames-clock);
                if (!held && !released) {
                    if (clock >= autoReleaseAt) {
                        noteOff();
                        segment = controlFrames;
                    } else segment = std::min(segment, autoReleaseAt-clock);
                }
                if (released && clock-releaseAt < releaseFrames)
                    segment = std::min(segment, releaseFrames-(clock-releaseAt));
                const Point target = at(clock + segment);
                const float inverse = 1.f / segment;
                delta = {(target.freq-current.freq)*inverse, (target.amp-current.amp)*inverse};
            }
            const float step = std::clamp(current.freq * ratio, 1e-8f, .18f);
            phase += uint32_t(step * phaseScale);
            const float pos = (phase >> 8) * (1.f/16777216.f);
            float tone = wave == TK_SINE ? sine(phase) : wave == TK_SAW
                ? kick::Oscillator::saw(pos, step) : kick::Oscillator::square(pos, step);
            float sample = tone * current.amp;
            // Keep a 1 ms de-click on zero attack and on early retriggers.
            if (clock*dt < .001f) sample = bridge + (sample-bridge)*smooth(clock*dt*1000.f);
            last = sample;
            dcOut = sample - dcIn + dcPole * dcOut;
            dcIn = sample;
            float sampleOut = .5011872f * dcOut;
            if (released) {
                const float tail = (remaining-1u)*dt;
                if (tail < .015f) sampleOut *= tail/.015f;
            }
            out[i] = std::clamp(sampleOut, -.98f, .98f);
            current.freq += delta.freq;
            current.amp += delta.amp;
            --segment;
        }
        if (!remaining) dcIn = dcOut = 0.f;
        std::fill(out+i, out+frames, 0.f);
    }
};
