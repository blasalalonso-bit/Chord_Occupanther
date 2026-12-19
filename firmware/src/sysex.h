/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include <stdbool.h>

/* SysEx command IDs */
#define CMD_DUMP_PATCH 0x10
#define CMD_DUMP_CHORD 0x11

void sysex_poll(void);
void sysex_trigger_export(uint8_t cmd, int16_t slot);
void sysex_trigger_export_buffer(uint8_t cmd, const uint8_t *buf, uint32_t len);
