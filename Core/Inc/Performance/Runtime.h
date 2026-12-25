/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_PERFORMANCE_RUNTIME_H
#define LXR_PERFORMANCE_RUNTIME_H

#include "Performance/Playback.h"

unsigned lxr_perf_active(void);
unsigned lxr_perf_pending(void);
unsigned lxr_perf_amount(void);
unsigned lxr_perf_internal_amount(void);
unsigned lxr_perf_legacy_active(void);
unsigned lxr_perf_source(void);
unsigned lxr_perf_range(void);
unsigned lxr_perf_invert(void);
unsigned lxr_perf_button_mode(void);
void lxr_perf_reset(void);
void lxr_perf_select(unsigned scene);
void lxr_perf_set_amount(unsigned permille);
void lxr_perf_configure(unsigned source, unsigned range, unsigned invert, unsigned mode);
/* Negative values indicate a parameter outside the sounding scene. */
int lxr_perf_edit_value(unsigned parameter);
int lxr_perf_override_parameter(unsigned parameter, uint8_t value);
void lxr_perf_update_cv(float normalized);
void lxr_perf_tick(void);
void lxr_perf_prepare_audio(void);
void lxr_perf_mutating(int busy);
int lxr_perf_editing(void);
int lxr_perf_begin_edit(unsigned index);
void lxr_perf_end_edit(int commit);
const LxrPlayScene *lxr_perf_draft(void);
void lxr_perf_remove(unsigned index);
#endif
