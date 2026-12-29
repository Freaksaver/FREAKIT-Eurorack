/* GPL-3.0-only. Share hardware settings; override only STM32 placement. */
#pragma once
#include LXR_FIRMWARE_CONFIG
#undef INDTCM
#undef INDTCMZ
#undef IN_ITCM_RAM
#define INDTCM
#define INDTCMZ
#define IN_ITCM_RAM
