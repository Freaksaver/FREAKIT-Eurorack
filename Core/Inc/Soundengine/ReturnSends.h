/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

/* Same FXR1 payload as the editor: pan and sends A/B/C for each return. */
enum { RETURN_SEND_BYTES = 16 };
unsigned return_send_get(unsigned source, unsigned dest);
unsigned return_send_pan(unsigned bus);
int return_send_set_pan(unsigned bus, unsigned pan);
int return_send_set(unsigned source, unsigned dest, unsigned amount);
void return_send_load(const uint8_t *extension);
unsigned return_send_store(uint8_t *extension);
void return_send_saved(void);
int return_send_dirty(void);

void return_send_prepare(void);
int return_send_incoming(unsigned bus);
int return_send_outgoing(unsigned bus);
void return_send_feed(int16_t *const inputs[3], unsigned active);
int return_send_strip(unsigned bus);
void return_send_tap(unsigned bus, int16_t *wet, unsigned frames, unsigned level);
