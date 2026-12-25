/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_COMPONENT_BROWSER_H
#define LXR_COMPONENT_BROWSER_H

#include "Preset/ComponentPreset.h"

int lxr_component_browser_begin(LxrComponentKind kind, unsigned slot, int saving, int quick);
int lxr_component_browser_active(void);
void lxr_component_browser_cancel(void);
void lxr_component_browser_save_button(void);
void lxr_component_browser_encoder(int increment, int clicked);
int lxr_component_browser_name_knob(unsigned pot, int increment);
int lxr_component_browser_name_cursor(void);
int lxr_component_browser_tick(uint32_t now);
void lxr_component_browser_lines(char first[17], char second[17]);
int lxr_component_browser_masks(unsigned parameter);
uint32_t lxr_component_browser_revision(void);

#endif
