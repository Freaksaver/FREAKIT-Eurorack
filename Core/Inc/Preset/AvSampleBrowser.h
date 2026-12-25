/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

extern volatile uint8_t av_sample_sd_reading;
#ifdef FREAKIT_SAFE4
extern volatile uint8_t av_page_active;
void av_page_begin(void);
#endif
void av_sample_sd_service_audio(void);
unsigned av_sample_sd_max_us(void);
unsigned av_sample_sd_errors(void);
unsigned av_disk_errors(void);
#ifdef FREAKIT_SAFE5
void av_sd_timing(uint32_t *peaks, uint32_t *phase, uint32_t *code, uint32_t *ms);
extern uint32_t av_panel_gap_ms, av_service_ms;
#endif
const char *av_sample_sd_status(const uint8_t *kit, unsigned voice);
void av_sample_browser_begin(unsigned voice, const uint8_t *kit, uint32_t now);
int av_sample_browser_active(void);
void av_sample_browser_cancel(void);
int av_sample_browser_tick(const uint8_t *kit, uint32_t now);
void av_sample_browser_encoder(uint8_t *kit, int move, int click, uint32_t now);
void av_sample_browser_lines(char first[17], char second[17]);
int av_sample_sd_sync(const uint8_t *kit, int cardPresent);
