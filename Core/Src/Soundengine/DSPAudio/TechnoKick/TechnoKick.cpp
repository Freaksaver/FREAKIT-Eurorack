// Parameter metadata shared by the Core engine and legacy desktop kits.
#include "Soundengine/DSPAudio/TechnoKick.h"
#include <algorithm>
#include <cmath>
#include <iterator>

namespace {
static constexpr TechnoKickControl controls[] = {
    {"Pitch",           0, 127, 64, 30, 52, 90, "Hz"},
    {"Waveform",        0,   2,  0, 0, 0, 2, ""},
    {"Pitch depth",     0, 100, 65, 0, 65, 100, "%"},
    {"Pitch decay",     0,  95, 33, 5, 38, 100, "ms"},
    {"Pitch curve",     0, 127, 64, .3f, 1, 3, ""},
    {"Pitch direction", 0,   1,  0, 0, 0, 1, ""},
    {"Decay",           1, 127, 64, 80, 420, 1800, "ms"},
    {"Amp curve",       1, 127, 64, .5f, 1, 2, ""},
    {"Release",         1, 127,  0, 0, 0, 1000, "ms"},
    {"Attack",          4, 100, 35, 0, 35, 100, "%"},
    {"Attack type",     4,   4,  1, 0, 1, 4, ""},
    {"Attack pitch",    4,  48, 24, -24, 0, 24, "st"},
    {"Body",            4, 100, 20, 0, 20, 100, "%"},
    {"Drive",           3, 100,  0, 0, 0, 100, "%"},
    {"Drive type",      3,   7,  0, 0, 0, 7, ""},
    {"Drive mix",       3, 100, 100, 0, 100, 100, "%"},
    {"Drive low cut",   3, 127,  0, 20, 20, 300, "Hz"},
    {"Drive high cut",  3, 127, 127, 200, 20000, 20000, "Hz"},
    {"Low cut routing", 3,   1,  0, 0, 0, 1, ""},
    {"Drive symmetry",  3,   1,  0, 0, 0, 1, ""},
    {"Saturation",      4, 100, 15, 0, 15, 100, "%"},
    {"Clip amount",     3, 100,  0, 0, 0, 100, "%"},
    {"Clip mode",       3,   1,  0, 0, 0, 1, ""},
    {"Post compensation", 3, 1,  1, 0, 1, 1, ""},
    {"Mix boost",       3,   1,  0, 0, 0, 1, ""},
    {"Extra wet gain",  3,  48,  0, 0, 0, 12, "dB"},
    {"Transient",       4, 127, 64, -100, 0, 100, "%", 1},
    {"FAT",             1, 100,  0, 0, 0, 100, "%"},
};
static_assert(std::size(controls) == TK_PARAM_COUNT);
static_assert(TK_PARAM_COUNT <= 32, "LXR1 per-channel parameter capacity");
constexpr const char *waveNames[] = {"Sine", "Saw", "Square"};
constexpr const char *attackNames[] = {"Soft", "Punch", "Snap", "Tick", "Noise"};
constexpr const char *driveNames[] = {"Core", "Soft", "Hard", "Fold", "Tube", "Grit", "Iron", "Crush"};
constexpr const char *directionNames[] = {"Down", "Up"};
constexpr const char *routingNames[] = {"Pre", "Post"};
constexpr const char *clipNames[] = {"Soft", "Hard"};
constexpr const char *toggleNames[] = {"Off", "On"};
constexpr const char *symmetryNames[] = {"Biased", "Symmetric"};
}

const TechnoKickControl *techno_kick_control(unsigned index) {
#ifdef FREAKIT_EURO_STANDARD
    static constexpr TechnoKickControl bass[] = {
        {"Attack",     1, 100, 25, 0, 25, 500, "ms"},
        {"Bend depth", 2, 100, 20, 0,  2,  12, "st"},
        {"Bend time",  2, 127,  3, 0, 9000.f/127.f, 3000, "ms"},
        {"Bend curve", 2, 127, 64, .5f, 1, 3, ""},
        {"SUB",        0, 127, ASB_SUB_CENTER, -12, 0, 6, "dB", 1},
        {"Octave",     0,   3,  0, 0, 0,   3, ""},
        {"Sustain",    1, 101, 71, 0, 70, 100, "%", 1},
    };
    if (index >= ASB_ATTACK_DISPLAY && index <= ASB_SUSTAIN_DISPLAY)
        return &bass[index - ASB_ATTACK_DISPLAY];
#endif
    return index < TK_PARAM_COUNT ? &controls[index] : nullptr;
}

const char *techno_kick_option(unsigned index, unsigned value) {
#ifdef FREAKIT_EURO_STANDARD
    if (index == ASB_OCTAVE_DISPLAY) {
        static constexpr const char *octaves[] = {"0", "+1", "+2", "+3"};
        return value < std::size(octaves) ? octaves[value] : nullptr;
    }
#endif
    if (index >= TK_PARAM_COUNT || value > controls[index].maximum) return nullptr;
    switch (index) {
    case TK_WAVE: return waveNames[value];
    case TK_ATTACK_TYPE: return attackNames[value];
    case TK_DRIVE_TYPE: return driveNames[value];
    case TK_DIRECTION: return directionNames[value];
    case TK_LOW_CUT_POST: return routingNames[value];
    case TK_SYMMETRIC: return symmetryNames[value];
    case TK_CLIP_MODE: return clipNames[value];
    case TK_POST_COMP:
    case TK_WET_BOOST: return toggleNames[value];
    default: return nullptr;
    }
}

float techno_kick_value(unsigned index, unsigned value) {
    const auto *descriptor = techno_kick_control(index);
    if (!descriptor) return 0;
    const auto& p = *descriptor;
    value = techno_kick_edit_value(index, value);
#ifdef FREAKIT_EURO_STANDARD
    if (index == ASB_TIME_DISPLAY) return p.high * value / p.maximum;
#endif
    if (value == p.initial) return p.center;
    if (value < p.initial) return std::lerp(p.low, p.center, float(value-p.minimum)/(p.initial-p.minimum));
    return std::lerp(p.center, p.high, float(value-p.initial)/(p.maximum-p.initial));
}

uint8_t techno_kick_edit_value(unsigned index, unsigned storedValue) {
    const auto *descriptor = techno_kick_control(index);
    if (!descriptor) return 0;
    const auto& p = *descriptor;
    // Old LXR1 kits contain zero in the previously unused Transient slot.
    if (storedValue < p.minimum) return p.initial;
    return std::min<unsigned>(storedValue, p.maximum);
}

#ifndef LXR_NO_LEGACY_KICK
#error "Eurorack application requires LXR_NO_LEGACY_KICK"
#endif
