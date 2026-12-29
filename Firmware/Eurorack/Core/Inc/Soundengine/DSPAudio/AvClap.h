/* AV Clap&Snare — shared LXR voice adapter for Modular Drums. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { ACP_ENGINE = 11 };
enum {
    ACP_SNARE_MIX,
    ACP_CLAP_PITCH,
    ACP_BODY_PITCH,
    ACP_NOISE_PITCH,
    ACP_DECAY_TIME,
    ACP_GATE_TIME,
    ACP_GATE_AMOUNT,
    ACP_CLAP_SPACING,
    ACP_ACCENT,
    ACP_CLAP_ROOM,
    ACP_SNARE_BODY,
    ACP_HEAD_SHAPE,
    ACP_WIRES,
    ACP_CLAP_TONE,
    ACP_SNARE_TONE,
    ACP_SNARE_SNAP,
    ACP_COUNT, ACP_CUTOFF = ACP_COUNT, ACP_RESONANCE, ACP_FILTER
};

typedef struct {
    const char *label, *unit;
    uint8_t section, initial, bipolar;
} AcpControl;
typedef union { uint32_t alignment; unsigned char data[352]; } AcpStorage;

const AcpControl *acp_control(unsigned index);
float acp_value(unsigned index, unsigned raw);
void acp_reset(AcpStorage *storage, float rate);
void acp_render(AcpStorage *storage, float rate, const uint8_t *values, unsigned hit, float *out, unsigned frames);

#ifdef __cplusplus
}
#endif
