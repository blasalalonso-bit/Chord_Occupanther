/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include <stdbool.h>

/* SysEx command IDs: F0 7D 43 4F <CMD> <ARG0> <LEN_MSB> <LEN_LSB> <7BIT_DATA> <CHK7> F7 */
#define CMD_PING         0x01u
#define CMD_INFO         0x02u
#define CMD_LIST_REQ     0x03u
#define CMD_LIST_RESP    0x04u

#define CMD_DUMP_PATCH   0x10u
#define CMD_DUMP_CHORD   0x11u
#define CMD_DUMP_SNAP    0x12u

#define CMD_GET_PATCH    0x20u
#define CMD_GET_CHORD    0x21u
#define CMD_GET_SNAP     0x22u

#define CMD_PUT_PATCH    0x30u
#define CMD_PUT_CHORD    0x31u
#define CMD_PUT_SNAP     0x32u
#define CMD_DELETE       0x33u
#define CMD_COMMIT_FLASH 0x34u

#define CMD_ACK          0x7Eu

/* Special slot value for live RAM audition / capture */
#define SYSEX_SLOT_ACTIVE 0x7Fu

/* ACK status codes */
#define SYSEX_OK               0x00u
#define SYSEX_ERR_BAD_SLOT     0x01u
#define SYSEX_ERR_EMPTY        0x02u
#define SYSEX_ERR_BAD_LEN      0x03u
#define SYSEX_ERR_BAD_SCHEMA   0x04u
#define SYSEX_ERR_BAD_CHECKSUM 0x05u
#define SYSEX_ERR_FLASH_FAIL   0x06u
#define SYSEX_ERR_UNKNOWN_CMD  0x07u

/* Status telemetry exposed to preset_manager.c */
extern char g_sysex_rx_status[24];
extern uint32_t g_sysex_activity_seq;

void sysex_poll(void);
bool sysex_trigger_export(uint8_t cmd, int16_t slot);
bool sysex_trigger_export_buffer(uint8_t cmd, uint8_t arg0, const uint8_t *buf, uint32_t len);
uint8_t sysex_usb_connected(void);
