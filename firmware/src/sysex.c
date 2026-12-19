/* SPDX-License-Identifier: GPL-3.0-only */
#include "sysex.h"
#include "preset_manager.h"
#include <stddef.h>

/* F0 7D 43 4F <CMD> <SLOT> <LEN_MSB> <LEN_LSB> <DATA> <CHK7> F7 */
#define SYSEX_HEADER_LEN 4
static const uint8_t SYSEX_HEADER[SYSEX_HEADER_LEN] = {0xF0, 0x7D, 0x43, 0x4F};

/* Static buffers to preserve stack depth on Jieli AC79 */
static uint8_t sysex_tx_buf[640];
static uint32_t sysex_tx_len = 0;
static uint32_t sysex_tx_pos = 0;
static bool sysex_tx_active = false;

static uint8_t sysex_unpack_buf[512];
static patch_preset_t sysex_temp_patch;
static chord_preset_t sysex_temp_chord;

/* Exposed to preset_manager.c for rendering */
char g_sysex_rx_status[16] = "WAITING...     ";
bool g_sysex_rx_updated = false;

/* 7-bit packing: 7 raw bytes -> 8 MIDI bytes */
static uint32_t sysex_pack_7bit(const uint8_t *src, uint32_t src_len, uint8_t *dst) {
    uint32_t src_idx = 0, dst_idx = 0;
    while (src_idx < src_len) {
        uint8_t msb_byte = 0;
        uint32_t chunk_len = (src_len - src_idx > 7) ? 7 : (src_len - src_idx);
        uint32_t d_start = dst_idx + 1;
        for (uint32_t i = 0; i < chunk_len; i++) {
            uint8_t b = src[src_idx++];
            dst[d_start + i] = b & 0x7F;
            if (b & 0x80) msb_byte |= (1 << i);
        }
        dst[dst_idx] = msb_byte;
        dst_idx += chunk_len + 1;
    }
    return dst_idx;
}

/* 7-bit unpacking: 8 MIDI bytes -> 7 raw bytes */
static uint32_t sysex_unpack_7bit(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t max_dst) {
    uint32_t src_idx = 0, dst_idx = 0;
    while (src_idx < src_len) {
        uint8_t msb_byte = src[src_idx++];
        uint32_t chunk_len = (src_len - src_idx > 7) ? 7 : (src_len - src_idx);
        for (uint32_t i = 0; i < chunk_len; i++) {
            if (dst_idx >= max_dst) return 0; /* Guard overflow */
            uint8_t b = src[src_idx++];
            if (msb_byte & (1 << i)) b |= 0x80;
            dst[dst_idx++] = b;
        }
    }
    return dst_idx;
}

/* Export API called from MENU_SAVE (preset_manager.c) */
void sysex_trigger_export(uint8_t cmd, int16_t slot) {
    if (sysex_tx_active) return; /* Already sending */
    
    uint32_t raw_len = 0;
    uint8_t *raw_src = NULL;

    if (cmd == CMD_DUMP_PATCH) {
        if (preset_sysex_export_patch(slot, &sysex_temp_patch)) {
            raw_src = (uint8_t *)&sysex_temp_patch;
            raw_len = sizeof(patch_preset_t);
        }
    } else if (cmd == CMD_DUMP_CHORD) {
        if (preset_sysex_export_chord(slot, &sysex_temp_chord)) {
            raw_src = (uint8_t *)&sysex_temp_chord;
            raw_len = sizeof(chord_preset_t);
        }
    }

    if (!raw_src) return;

    /* Build Frame */
    for (int i = 0; i < SYSEX_HEADER_LEN; i++) sysex_tx_buf[i] = SYSEX_HEADER[i];
    sysex_tx_buf[4] = cmd;
    sysex_tx_buf[5] = slot & 0x7F;
    sysex_tx_buf[6] = (raw_len >> 7) & 0x7F;
    sysex_tx_buf[7] = raw_len & 0x7F;

    uint32_t packed_len = sysex_pack_7bit(raw_src, raw_len, &sysex_tx_buf[8]);
    uint32_t pos = 8 + packed_len;

    /* Compute 7-bit payload checksum */
    uint8_t chk = 0;
    for (uint32_t i = 4; i < pos; i++) chk ^= sysex_tx_buf[i];
    
    sysex_tx_buf[pos++] = chk & 0x7F;
    sysex_tx_buf[pos++] = 0xF7; /* End SysEx */

    sysex_tx_len = pos;
    sysex_tx_pos = 0;
    sysex_tx_active = true;
}

/* Export from a direct buffer (for ACTIVE/live-state dump) */
void sysex_trigger_export_buffer(uint8_t cmd, const uint8_t *buf, uint32_t len)
{
    if (sysex_tx_active) return;
    if (!buf) return;

    for (int i = 0; i < SYSEX_HEADER_LEN; i++) sysex_tx_buf[i] = SYSEX_HEADER[i];
    sysex_tx_buf[4] = cmd;
    sysex_tx_buf[5] = 0; /* slot 0 for ACTIVE */
    sysex_tx_buf[6] = (len >> 7) & 0x7F;
    sysex_tx_buf[7] = len & 0x7F;

    uint32_t packed_len = sysex_pack_7bit(buf, len, &sysex_tx_buf[8]);
    uint32_t pos = 8 + packed_len;

    /* Compute 7-bit payload checksum */
    uint8_t chk = 0;
    for (uint32_t i = 4; i < pos; i++) chk ^= sysex_tx_buf[i];

    sysex_tx_buf[pos++] = chk & 0x7F;
    sysex_tx_buf[pos++] = 0xF7; /* End SysEx */

    sysex_tx_len = pos;
    sysex_tx_pos = 0;
    sysex_tx_active = true;
}

static void sysex_handle_rx(const uint8_t *p, uint32_t n) {
    if (n < 11 || p[n-1] != 0xF7) return;

    uint8_t chk = 0;
    for (uint32_t i = 4; i < n - 2; i++) chk ^= p[i];
    if ((chk & 0x7F) != p[n - 2]) return;

    uint8_t cmd = p[4];
    uint32_t raw_expected = ((uint32_t)p[6] << 7) | p[7];
    
    uint32_t decoded = sysex_unpack_7bit(&p[8], n - 10, sysex_unpack_buf, sizeof(sysex_unpack_buf));
    if (decoded != raw_expected) return;

    if (cmd == CMD_DUMP_PATCH && decoded == sizeof(patch_preset_t)) {
        patch_preset_t *pt = (patch_preset_t *)sysex_unpack_buf;
        if (pt->version == PRESET_SCHEMA_VERSION && pt->checksum == calculate_preset_checksum(pt, sizeof(patch_preset_t))) {
            preset_sysex_stage_received(true, pt);
            /* Copy up to 15 chars for status */
            for (int i=0; i<11 && pt->name[i]; i++) g_sysex_rx_status[i+4] = pt->name[i];
            g_sysex_rx_status[0]='R'; g_sysex_rx_status[1]='X'; g_sysex_rx_status[2]=':'; g_sysex_rx_status[3]=' ';
            g_sysex_rx_updated = true;
        }
    } else if (cmd == CMD_DUMP_CHORD && decoded == sizeof(chord_preset_t)) {
        chord_preset_t *ct = (chord_preset_t *)sysex_unpack_buf;
        if (ct->version == PRESET_SCHEMA_VERSION && ct->checksum == calculate_preset_checksum(ct, sizeof(chord_preset_t))) {
            preset_sysex_stage_received(false, ct);
            for (int i=0; i<11 && ct->name[i]; i++) g_sysex_rx_status[i+4] = ct->name[i];
            g_sysex_rx_status[0]='R'; g_sysex_rx_status[1]='X'; g_sysex_rx_status[2]=':'; g_sysex_rx_status[3]=' ';
            g_sysex_rx_updated = true;
        }
    }
}

void sysex_poll(void) {
    if (sysex_tx_active) {
        /* Non-blocking background chunk stream into USB MIDI queue */
        while (sysex_tx_pos < sysex_tx_len) {
            if (!*(volatile uint8_t *)&usb.config) { sysex_tx_active = false; break; }
            if (mo_w - mo_r >= (MQ - 8u)) break; /* Wait for room */

            uint32_t rem = sysex_tx_len - sysex_tx_pos;
            uint32_t k = (rem >= 3u) ? 3u : rem;
            uint32_t cin = (sysex_tx_pos == 0) ? 4u : (rem > 3u ? 4u : (4u + k));
            
            uint32_t pkt = cin | ((uint32_t)sysex_tx_buf[sysex_tx_pos] << 8) |
                           (k > 1 ? ((uint32_t)sysex_tx_buf[sysex_tx_pos + 1] << 16) : 0) |
                           (k > 2 ? ((uint32_t)sysex_tx_buf[sysex_tx_pos + 2] << 24) : 0);

            midi_out_q[mo_w % MQ] = pkt;
            RING_PUBLISH();
            mo_w++;
            sysex_tx_pos += k;
        }
        if (sysex_tx_pos >= sysex_tx_len) sysex_tx_active = false;
    } else {
        const uint8_t *p;
        uint32_t n;
        if (ota_frame_get(&p, &n)) {
            if (n >= SYSEX_HEADER_LEN && p[0] == SYSEX_HEADER[0] && p[1] == SYSEX_HEADER[1] &&
                p[2] == SYSEX_HEADER[2] && p[3] == SYSEX_HEADER[3]) {
                sysex_handle_rx(p, n);
                ota_frame_done(); /* Claim custom SysEx immediately */
            }
        }
    }
}
