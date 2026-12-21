/* SPDX-License-Identifier: GPL-3.0-only */
#include "sysex.h"
#include "preset_manager.h"
#include <stddef.h>

/* Wire format: F0 7D 43 4F <CMD> <ARG0> <LEN_MSB> <LEN_LSB> <7BIT_DATA> <CHK7> F7
 * NOTE: usb.c's ota_frame_get(&p, &n) returns INNER bytes WITHOUT 0xF0 and 0xF7:
 *       p[0..2] = {0x7D, 0x43, 0x4F}
 *       p[3]    = <CMD>
 *       p[4]    = <ARG0>
 *       p[5]    = <LEN_MSB>
 *       p[6]    = <LEN_LSB>
 *       p[7..n-2] = <7BIT_DATA>
 *       p[n-1]  = <CHK7> (XOR of p[3..n-2] & 0x7F)
 */
#define SYSEX_HDR_LEN 4u
static const uint8_t SYSEX_HEADER[SYSEX_HDR_LEN] = {0xF0u, 0x7Du, 0x43u, 0x4Fu};

/* Static buffers to preserve stack depth on JieLi AC79 */
static uint8_t sysex_tx_buf[640];
static uint8_t sysex_unpack_buf[512];
static uint8_t sysex_dir_buf[16u * 17u];
static patch_preset_t sysex_temp_patch;
static chord_preset_t sysex_temp_chord;
static snapshot_preset_t sysex_temp_snap;

/* Exposed to preset_manager.c for rendering */
char g_sysex_rx_status[24] = "READY";
uint32_t g_sysex_activity_seq = 0u;

static void sysex_set_status(const char *msg)
{
    uint32_t i = 0;
    if (!msg) msg = "";
    while (msg[i] != '\0' && i < sizeof(g_sysex_rx_status) - 1u) {
        g_sysex_rx_status[i] = msg[i];
        i++;
    }
    g_sysex_rx_status[i] = '\0';
    g_sysex_activity_seq++;
}

static void sysex_set_rx_name_status(const char *name)
{
    uint32_t i = 0;
    g_sysex_rx_status[0] = 'R';
    g_sysex_rx_status[1] = 'X';
    g_sysex_rx_status[2] = ':';
    g_sysex_rx_status[3] = ' ';
    if (name) {
        while (i < 16u && name[i] != '\0' && (4u + i) < sizeof(g_sysex_rx_status) - 1u) {
            char c = name[i];
            g_sysex_rx_status[4u + i] = (c >= 32 && c <= 126) ? c : ' ';
            i++;
        }
    }
    g_sysex_rx_status[4u + i] = '\0';
    g_sysex_activity_seq++;
}

/* 7-bit packing: 7 raw bytes -> 8 MIDI bytes */
static uint32_t sysex_pack_7bit(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t max_dst)
{
    uint32_t src_idx = 0, dst_idx = 0;
    while (src_idx < src_len) {
        uint8_t msb_byte = 0;
        uint32_t chunk_len = (src_len - src_idx > 7u) ? 7u : (src_len - src_idx);
        if (dst_idx + chunk_len + 1u > max_dst) return 0u;
        uint32_t d_start = dst_idx + 1u;
        for (uint32_t i = 0; i < chunk_len; i++) {
            uint8_t b = src[src_idx++];
            dst[d_start + i] = b & 0x7Fu;
            if (b & 0x80u) msb_byte |= (uint8_t)(1u << i);
        }
        dst[dst_idx] = msb_byte;
        dst_idx += chunk_len + 1u;
    }
    return dst_idx;
}

/* 7-bit unpacking: 8 MIDI bytes -> 7 raw bytes */
static uint32_t sysex_unpack_7bit(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t max_dst)
{
    uint32_t src_idx = 0, dst_idx = 0;
    while (src_idx < src_len) {
        uint8_t msb_byte = src[src_idx++];
        uint32_t chunk_len = (src_len - src_idx > 7u) ? 7u : (src_len - src_idx);
        for (uint32_t i = 0; i < chunk_len; i++) {
            if (dst_idx >= max_dst) return 0u;
            uint8_t b = src[src_idx++];
            if (msb_byte & (1u << i)) b |= 0x80u;
            dst[dst_idx++] = b;
        }
    }
    return dst_idx;
}

uint8_t sysex_usb_connected(void)
{
#if defined(DINGHY_HOST)
    return 1u;
#else
    return (*(volatile uint8_t *)&usb.config && !*(volatile uint8_t *)&usb.suspended) ? 1u : 0u;
#endif
}

/* Build and transmit a complete F0..F7 frame via usb.c's priority SysEx queue */
static bool sysex_send_frame(uint8_t cmd, uint8_t arg0, const uint8_t *raw, uint32_t raw_len)
{
    if (raw_len > 0u && !raw) return false;
    if (raw_len > 16383u) return false;

    sysex_tx_buf[0] = SYSEX_HEADER[0];
    sysex_tx_buf[1] = SYSEX_HEADER[1];
    sysex_tx_buf[2] = SYSEX_HEADER[2];
    sysex_tx_buf[3] = SYSEX_HEADER[3];
    sysex_tx_buf[4] = cmd & 0x7Fu;
    sysex_tx_buf[5] = arg0 & 0x7Fu;
    sysex_tx_buf[6] = (uint8_t)((raw_len >> 7) & 0x7Fu);
    sysex_tx_buf[7] = (uint8_t)(raw_len & 0x7Fu);

    uint32_t packed_len = 0u;
    if (raw_len > 0u) {
        packed_len = sysex_pack_7bit(raw, raw_len, &sysex_tx_buf[8], sizeof(sysex_tx_buf) - 10u);
        if (packed_len == 0u) return false;
    }

    uint32_t pos = 8u + packed_len;
    if (pos + 2u > sizeof(sysex_tx_buf)) return false;

    uint8_t chk = 0u;
    for (uint32_t i = 4u; i < pos; i++) {
        chk ^= sysex_tx_buf[i];
    }
    sysex_tx_buf[pos++] = chk & 0x7Fu;
    sysex_tx_buf[pos++] = 0xF7u;

    return ota_wire_send(sysex_tx_buf, pos) == 0;
}

static void sysex_send_ack(uint8_t orig_cmd, uint8_t arg0, uint8_t status, uint8_t extra)
{
    uint8_t payload[3];
    payload[0] = orig_cmd;
    payload[1] = status;
    payload[2] = extra;
    sysex_send_frame(CMD_ACK, arg0, payload, 3u);
}

static void sysex_send_info(void)
{
    uint8_t info[16];
    uint32_t ps = (uint32_t)sizeof(patch_preset_t);
    uint32_t cs = (uint32_t)sizeof(chord_preset_t);
    uint32_t ss = (uint32_t)sizeof(snapshot_preset_t);

    info[0] = PRESET_SCHEMA_VERSION;
#if BOARD_SMK37
    info[1] = 1u;
#else
    info[1] = 0u;
#endif
    info[2] = TOTAL_PATCH_PRESETS;
    info[3] = TOTAL_CHORD_PRESETS;
    info[4] = TOTAL_MODULES;
    info[5] = TOTAL_SNAPSHOT_PRESETS;
    info[6] = CHORD_TRIGGER_FIRST;
    info[7] = CHORD_TRIGGER_LAST;
    info[8] = (uint8_t)(ps & 0xFFu);
    info[9] = (uint8_t)((ps >> 8) & 0xFFu);
    info[10] = (uint8_t)(cs & 0xFFu);
    info[11] = (uint8_t)((cs >> 8) & 0xFFu);
    info[12] = (uint8_t)(ss & 0xFFu);
    info[13] = (uint8_t)((ss >> 8) & 0xFFu);
    info[14] = 1u; /* protocol version */
    info[15] = preset_sysex_get_midi_ch();

    sysex_send_frame(CMD_INFO, 0u, info, sizeof(info));
    sysex_set_status("WEBAPP: LINKED");
}

/* Public export helpers called by preset_manager.c */
bool sysex_trigger_export(uint8_t cmd, int16_t slot)
{
    if (cmd == CMD_DUMP_PATCH) {
        if (!preset_sysex_export_patch(slot, &sysex_temp_patch)) return false;
        return sysex_send_frame(CMD_DUMP_PATCH, (uint8_t)(slot & 0x7F),
                                (const uint8_t *)&sysex_temp_patch, sizeof(patch_preset_t));
    } else if (cmd == CMD_DUMP_CHORD) {
        if (!preset_sysex_export_chord(slot, &sysex_temp_chord)) return false;
        return sysex_send_frame(CMD_DUMP_CHORD, (uint8_t)(slot & 0x7F),
                                (const uint8_t *)&sysex_temp_chord, sizeof(chord_preset_t));
    } else if (cmd == CMD_DUMP_SNAP) {
        uint8_t mod = (uint8_t)((slot >> 3) & 0x07);
        int16_t s = (int16_t)(slot & 0x07);
        if (!preset_sysex_export_snapshot(mod, s, &sysex_temp_snap)) return false;
        return sysex_send_frame(CMD_DUMP_SNAP, (uint8_t)(slot & 0x7F),
                                (const uint8_t *)&sysex_temp_snap, sizeof(snapshot_preset_t));
    }
    return false;
}

bool sysex_trigger_export_buffer(uint8_t cmd, uint8_t arg0, const uint8_t *buf, uint32_t len)
{
    return sysex_send_frame(cmd, arg0, buf, len);
}

static void sysex_handle_rx(const uint8_t *p, uint32_t n)
{
    if (n < 8u) return;

    uint8_t cmd = p[3];
    uint8_t arg0 = p[4];

    /* Verify 7-bit XOR checksum across p[3 .. n-2] */
    uint8_t chk = 0u;
    for (uint32_t i = 3u; i < n - 1u; i++) {
        chk ^= p[i];
    }
    if ((chk & 0x7Fu) != (p[n - 1u] & 0x7Fu)) {
        sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_CHECKSUM, 0u);
        sysex_set_status("ERR: CHECKSUM");
        return;
    }

    uint32_t raw_expected = ((uint32_t)(p[5] & 0x7Fu) << 7) | (uint32_t)(p[6] & 0x7Fu);
    if (raw_expected > sizeof(sysex_unpack_buf)) {
        sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_LEN, 0u);
        return;
    }

    uint32_t decoded = 0u;
    if (n > 8u) {
        decoded = sysex_unpack_7bit(&p[7], n - 8u, sysex_unpack_buf, sizeof(sysex_unpack_buf));
    }
    if (decoded != raw_expected) {
        sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_LEN, 0u);
        return;
    }

    switch (cmd) {
        case CMD_PING:
            sysex_send_info();
            break;

        case CMD_LIST_REQ:
            if (arg0 > 8u) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_SLOT, 0u);
                return;
            }
            preset_sysex_get_dir_page(arg0, sysex_dir_buf);
            sysex_send_frame(CMD_LIST_RESP, arg0, sysex_dir_buf, sizeof(sysex_dir_buf));
            break;

        case CMD_GET_PATCH:
            if (arg0 == SYSEX_SLOT_ACTIVE) {
                if (!preset_sysex_capture_active_patch_pub(&sysex_temp_patch)) {
                    sysex_send_ack(cmd, arg0, SYSEX_ERR_EMPTY, 0u);
                    return;
                }
            } else if (arg0 >= TOTAL_PATCH_PRESETS) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_SLOT, 0u);
                return;
            } else if (!preset_sysex_export_patch((int16_t)arg0, &sysex_temp_patch)) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_EMPTY, 0u);
                return;
            }
            sysex_send_frame(CMD_DUMP_PATCH, arg0,
                             (const uint8_t *)&sysex_temp_patch, sizeof(patch_preset_t));
            break;

        case CMD_GET_CHORD:
            if (arg0 == SYSEX_SLOT_ACTIVE) {
                if (!preset_sysex_capture_active_chord_pub(&sysex_temp_chord)) {
                    sysex_send_ack(cmd, arg0, SYSEX_ERR_EMPTY, 0u);
                    return;
                }
            } else if (arg0 >= TOTAL_CHORD_PRESETS) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_SLOT, 0u);
                return;
            } else if (!preset_sysex_export_chord((int16_t)arg0, &sysex_temp_chord)) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_EMPTY, 0u);
                return;
            }
            sysex_send_frame(CMD_DUMP_CHORD, arg0,
                             (const uint8_t *)&sysex_temp_chord, sizeof(chord_preset_t));
            break;

        case CMD_GET_SNAP: {
            if (arg0 & 0x40u) {
                uint8_t mod = arg0 & 0x07u;
                if (mod >= TOTAL_MODULES) {
                    sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_SLOT, 0u);
                    return;
                }
                if (!preset_sysex_capture_active_snapshot_pub(mod, &sysex_temp_snap)) {
                    sysex_send_ack(cmd, arg0, SYSEX_ERR_EMPTY, 0u);
                    return;
                }
            } else {
                uint8_t mod = (arg0 >> 3) & 0x07u;
                uint8_t slot = arg0 & 0x07u;
                if (mod >= TOTAL_MODULES) {
                    sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_SLOT, 0u);
                    return;
                }
                if (!preset_sysex_export_snapshot(mod, (int16_t)slot, &sysex_temp_snap)) {
                    sysex_send_ack(cmd, arg0, SYSEX_ERR_EMPTY, 0u);
                    return;
                }
            }
            sysex_send_frame(CMD_DUMP_SNAP, arg0,
                             (const uint8_t *)&sysex_temp_snap, sizeof(snapshot_preset_t));
            break;
        }

        case CMD_PUT_PATCH: {
            if (decoded != sizeof(patch_preset_t)) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_LEN, 0u);
                return;
            }
            const patch_preset_t *pt = (const patch_preset_t *)sysex_unpack_buf;
            int16_t target = (arg0 == SYSEX_SLOT_ACTIVE) ? -1 : (int16_t)arg0;
            uint8_t rc = preset_sysex_put_patch_ram(target, pt);
            sysex_send_ack(cmd, arg0, rc, preset_sysex_get_dirty_mask());
            break;
        }

        case CMD_PUT_CHORD: {
            if (decoded != sizeof(chord_preset_t)) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_LEN, 0u);
                return;
            }
            const chord_preset_t *ct = (const chord_preset_t *)sysex_unpack_buf;
            int16_t target = (arg0 == SYSEX_SLOT_ACTIVE) ? -1 : (int16_t)arg0;
            uint8_t rc = preset_sysex_put_chord_ram(target, ct);
            sysex_send_ack(cmd, arg0, rc, preset_sysex_get_dirty_mask());
            break;
        }

        case CMD_PUT_SNAP: {
            if (decoded != sizeof(snapshot_preset_t)) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_LEN, 0u);
                return;
            }
            const snapshot_preset_t *st = (const snapshot_preset_t *)sysex_unpack_buf;
            bool audition = (arg0 & 0x40u) != 0u;
            uint8_t mod = audition ? (arg0 & 0x07u) : ((arg0 >> 3) & 0x07u);
            int16_t slot = audition ? -1 : (int16_t)(arg0 & 0x07u);
            uint8_t rc = preset_sysex_put_snapshot_ram(mod, slot, audition, st);
            sysex_send_ack(cmd, arg0, rc, preset_sysex_get_dirty_mask());
            break;
        }

        case CMD_DELETE: {
            if (decoded != 1u) {
                sysex_send_ack(cmd, arg0, SYSEX_ERR_BAD_LEN, 0u);
                return;
            }
            uint8_t rc = preset_sysex_delete_ram(arg0, sysex_unpack_buf[0]);
            sysex_send_ack(cmd, arg0, rc, preset_sysex_get_dirty_mask());
            break;
        }

        case CMD_COMMIT_FLASH: {
            uint8_t committed = 0u;
            uint8_t rc = preset_sysex_commit_flash(arg0, &committed);
            sysex_send_ack(cmd, arg0, rc, committed);
            break;
        }

        /* Legacy / standalone .syx import -> stage onto on-device SYSEX / USB UI */
        case CMD_DUMP_PATCH:
            if (decoded == sizeof(patch_preset_t)) {
                const patch_preset_t *pt = (const patch_preset_t *)sysex_unpack_buf;
                if (pt->version == PRESET_SCHEMA_VERSION &&
                    pt->checksum == calculate_preset_checksum(pt, sizeof(patch_preset_t))) {
                    preset_sysex_stage_received(0u, pt);
                    sysex_set_rx_name_status(pt->name);
                } else {
                    sysex_set_status("ERR: BAD PATCH");
                }
            }
            break;

        case CMD_DUMP_CHORD:
            if (decoded == sizeof(chord_preset_t)) {
                const chord_preset_t *ct = (const chord_preset_t *)sysex_unpack_buf;
                if (ct->version == PRESET_SCHEMA_VERSION &&
                    ct->checksum == calculate_preset_checksum(ct, sizeof(chord_preset_t))) {
                    preset_sysex_stage_received(1u, ct);
                    sysex_set_rx_name_status(ct->name);
                } else {
                    sysex_set_status("ERR: BAD CHORD");
                }
            }
            break;

        case CMD_DUMP_SNAP:
            if (decoded == sizeof(snapshot_preset_t)) {
                const snapshot_preset_t *st = (const snapshot_preset_t *)sysex_unpack_buf;
                uint8_t cat = st->module_id;
                if (cat >= PRESET_CAT_EDIT && cat <= PRESET_CAT_GLOBAL &&
                    st->checksum == calculate_preset_checksum(st, sizeof(snapshot_preset_t))) {
                    uint8_t bank_idx = (uint8_t)(2u + (cat - PRESET_CAT_EDIT));
                    preset_sysex_stage_received(bank_idx, st);
                    sysex_set_rx_name_status(st->name);
                } else {
                    sysex_set_status("ERR: BAD SNAP");
                }
            }
            break;

        default:
            sysex_send_ack(cmd, arg0, SYSEX_ERR_UNKNOWN_CMD, 0u);
            break;
    }
}

void sysex_poll(void)
{
    const uint8_t *p;
    uint32_t n;
    if (ota_frame_get(&p, &n)) {
        if (n >= 3u && p[0] == SYSEX_HEADER[1] && p[1] == SYSEX_HEADER[2] && p[2] == SYSEX_HEADER[3]) {
            sysex_handle_rx(p, n);
            ota_frame_done(); /* Claim custom SysEx immediately so ota_service() skips it */
        }
    }
}
