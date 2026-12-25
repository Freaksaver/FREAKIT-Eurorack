/* Modular Drums hi-hat integration for LXR Eurorack. */
#pragma once
#include <stdint.h>

enum { MH_ENGINE = 7 };
// Reserved rack byte. Unmarked kits retain the original noise-only cutoff.
enum { MH_EQ_BYTE = 28, MH_EQ_FULL = 0x71, MH_EQ_CONTINUOUS = 0x72 };
enum { MH_LEVEL_TAG = 0x76 };
enum ModularHatParameter {
    MH_BODY, MH_TONE, MH_TAIL, MH_PITCH, MH_LOW, MH_LOW_CUT, MH_SOURCE,
    MH_PARAM_COUNT,
    MH_CUTOFF = MH_PARAM_COUNT, MH_RESONANCE, MH_FILTER,
    MH_VOLUME, MH_PAN, MH_OUTPUT,
    MH_CLOSED_VOL = 24, MH_OPEN_VOL, MH_LEVEL_TAG_BYTE,
    MH_OPEN_DECAY = 31, MH_CONTROL_COUNT
};

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *label;
    const char *unit;
    uint8_t section, maximum, initial;
} ModularHatControl;

const ModularHatControl *modular_hat_control(unsigned index);
float modular_hat_value(unsigned index, unsigned value);
float modular_hat_cutoff(unsigned raw, unsigned eq);
void modular_hat_reset(unsigned channel);
void modular_hat_trigger(unsigned channel, float rate, const uint8_t *bytes, float velocity, uint8_t open);
void modular_hat_render(unsigned channel, float *samples, unsigned frames);

#ifdef __cplusplus
}
#endif
