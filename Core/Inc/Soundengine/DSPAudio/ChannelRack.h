/* GPL-3.0-only */
#pragma once
#include <stdint.h>
#include "AvClap.h"

typedef struct {
    const char *id;
    const char *name;
    const char *shortName;
} RackInstrument;
const RackInstrument *rack_instrument(unsigned engine);
enum { RACK_ENGINE_LIMIT = 2 };
int rack_safe_profile(void);
int rack_flexible_layout(void);
/* UI choice only. Both variants serialize as ACP with a fixed endpoint. */
enum { RACK_CHOICE_CLAP4 = 256 };
unsigned rack_choice(const uint8_t *kit, unsigned channel);
/* Standard panel index (4 * page + knob), or -1 for the original layout. */
int rack_acp_panel_position(unsigned index);
int rack_acp_control_active(const uint8_t *kit, unsigned channel, unsigned index);
int rack_value_allowed(const uint8_t *kit, unsigned id, unsigned value);
int rack_returns_allowed(const uint8_t *strips);
int rack_can_assign(const uint8_t *kit, unsigned channel, unsigned engine);
int rack_kit_allowed(const uint8_t *kit, unsigned count);
void rack_assign(uint8_t *kit,unsigned channel,unsigned engine);
int rack_mixer_drive_parameter(unsigned channel, unsigned engine);
int rack_native_control_key(unsigned engine, unsigned index);
int rack_native_control_index(unsigned engine, unsigned key);
int rack_randomizer_control_allowed(unsigned engine, unsigned index);
int rack_template_parameter(unsigned engine,unsigned index);
void rack_reset(void);

/* Stored MOD1 codes. Native controls use the rack's stable control keys. */
enum {
    MATRIX_LEGACY = 0, MATRIX_OFF, MATRIX_VOLUME, MATRIX_PAN, MATRIX_RATE, MATRIX_DRIVE,
    MATRIX_ENV_ATTACK, MATRIX_ENV_DECAY, MATRIX_ENV_AMOUNT,
    MATRIX_SEND_A, MATRIX_SEND_B, MATRIX_SEND_C, MATRIX_PITCH_CV, MATRIX_CUTOFF_OFFSET,
    MATRIX_NATIVE = 16, MATRIX_TECHNO = 56, MATRIX_HAT = 88, MATRIX_CLAP = 95, MATRIX_LIMIT = MATRIX_CLAP + ACP_COUNT
};
typedef struct {
    int id;
    const char *label;
    uint8_t min, max;
} MatrixTarget;
MatrixTarget Matrix_target(unsigned channel, unsigned engine, unsigned code);
MatrixTarget Matrix_kit_target(const uint8_t *kit, unsigned channel, unsigned code);
unsigned Matrix_code(const uint8_t *kit, unsigned slot);
void Matrix_set(uint8_t *kit, unsigned slot, unsigned code);
uint8_t rack_engine(const uint8_t *kit, unsigned channel);
int rack_parameter(unsigned channel, unsigned engine, unsigned index);
int rack_parameter_default(const uint8_t *kit, unsigned id);
int rack_techno_parameter_index(const uint8_t *kit, unsigned id);
uint8_t rack_techno_edit_value(const uint8_t *kit, unsigned id, unsigned index);
int rack_upgrade_techno_core(uint8_t *kit, unsigned channel);
/* Returns -1 for other parameters, 0 for no change, 1 for a written edit. */
int rack_adjust_techno_parameter(uint8_t *kit, unsigned id, int delta);
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
void rack_trigger_jack(unsigned channel, uint8_t velocity, uint8_t note);
#endif
void rack_trigger(unsigned channel, uint8_t open, uint8_t velocity, uint8_t note);
unsigned rack_filter_envelopes(const uint8_t *kit, float offsets[6]);
int rack_render(const uint8_t *kit, unsigned channel, unsigned selected, int16_t *buf, float *left, float *right, float cutoffOffset);
