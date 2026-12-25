/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

typedef enum { LXR_DEVICE_RANDOM_ROLL, LXR_DEVICE_RANDOM_UNDO, LXR_DEVICE_RANDOM_REVERT } LxrRandomDeviceAction;
int lxr_random_device_action(unsigned target, unsigned amount, unsigned type, unsigned locks,
                             LxrRandomDeviceAction action);
unsigned lxr_random_device_kit_voices(void);
unsigned lxr_random_device_revert_mask(void);
int lxr_random_device_busy(void);
void lxr_random_device_prepare_audio(void);
void lxr_random_device_reset(void);
void lxr_random_device_commit(void);
void lxr_random_device_forget_voice(unsigned voice);
