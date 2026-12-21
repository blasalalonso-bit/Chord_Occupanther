/* SPDX-License-Identifier: GPL-3.0-only */
/* End-to-end host test for firmware/src/sysex.c + preset_manager.c.
 * Simulates usb.c's exact behavior: ota_frame_get() returns INNER bytes WITHOUT 0xF0 and 0xF7.
 *
 * Run normally for full protocol & flash-commit verification.
 * Run with --dump-golden to emit JSON golden frames & chord_name() vectors for tests/sysex_interop_test.mjs.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SYSEX_REAL_IMPL 1

#ifndef NSLOT
#define NSLOT 8u
#endif
static uint8_t mock_flash_slots[NSLOT][16384];
static uint8_t mock_flash_blob0[4096];
static uint32_t mock_slot_save_count[NSLOT];
static uint32_t mock_blob_save_count;
static uint32_t mock_total_flash_writes;
static uint32_t mock_silence_calls;
static uint32_t mock_toast_calls;
static char mock_last_toast[32];
static uint8_t mock_midi_ch = 3u;
static uint32_t mock_chord_recall_calls;
static uint32_t mock_patch_recall_calls;
static uint32_t mock_snap_recall_calls;
static int8_t mock_live_chord[4];

static int slot_load(uint32_t i, void *p, uint32_t n)
{
    if (i >= NSLOT || n > sizeof(mock_flash_slots[0])) return -1;
    /* Fresh blank flash returns -1 */
    uint8_t any = 0;
    for (uint32_t k = 0; k < n; k++) any |= mock_flash_slots[i][k];
    if (!any) return -1;
    memcpy(p, mock_flash_slots[i], n);
    return 0;
}

static int slot_save(uint32_t i, const void *p, uint32_t n)
{
    if (i >= NSLOT || n > sizeof(mock_flash_slots[0])) return -1;
    memcpy(mock_flash_slots[i], p, n);
    mock_slot_save_count[i]++;
    mock_total_flash_writes++;
    return 0;
}

static int blob_load(uint32_t i, void *p, uint32_t n)
{
    if (i != 0u) return -1;
    uint8_t any = 0;
    for (uint32_t k = 0; k < n; k++) any |= mock_flash_blob0[k];
    if (!any) return -1;
    memcpy(p, mock_flash_blob0, n);
    return 0;
}

static int blob_save(uint32_t i, const void *p, uint32_t n)
{
    if (i != 0u) return -1;
    memcpy(mock_flash_blob0, p, n);
    mock_blob_save_count++;
    mock_total_flash_writes++;
    return 0;
}

static volatile uint32_t fm1_ms = 1000;
static int32_t fm1_enc_take(uint32_t id) { (void)id; return 0; }

/* Minimal graphics stubs (Track 4 Dark Theme) */
typedef struct { uint8_t h; } felucca_font_t;
static const felucca_font_t FONT_L = { 24 };
static const felucca_font_t FONT_S = { 16 };
static const felucca_font_t FONT_XS = { 13 };
#define UI_BG 0x0000u
#define UI_CARD 0x0000u
#define UI_CARD_ACT 0x0000u
#define UI_TEXT 0xFFFFu
#define UI_TEXT_DIM 0x8410u
#define UI_ACCENT 0x07FFu
#define UI_OK 0x07E0u
#define UI_WARN 0xFFE0u
#define UI_DANGER 0xF800u
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
static void draw_text_box(uint32_t x, uint32_t y, uint32_t w, const felucca_font_t *f, const char *s, uint16_t c, int align) { (void)x; (void)y; (void)w; (void)f; (void)s; (void)c; (void)align; }
static void cv_begin(uint32_t w, uint32_t h, uint16_t bg) { (void)w; (void)h; (void)bg; }
static void cv_text(int32_t x, int32_t y, const felucca_font_t *f, const char *s, uint16_t c) { (void)x; (void)y; (void)f; (void)s; (void)c; }
static void cv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c) { (void)x0; (void)y0; (void)x1; (void)y1; (void)c; }
static void cv_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)r; (void)c; }
static int32_t text_w(const felucca_font_t *f, const char *s) { (void)f; return (int32_t)strlen(s) * 7; }
static void cv_blit(uint32_t x, uint32_t y) { (void)x; (void)y; }
static void ui_draw_header(const char *title) { (void)title; }
static void ui_draw_list_row(int32_t y, const char *label, const char *val, int is_active, uint16_t val_col) {
    (void)y; (void)label; (void)val; (void)is_active; (void)val_col;
}

enum { BTN_OCT_DOWN = 0, BTN_OCT_UP = 1, BTN_FX = 2, BTN_SEL = 3, BTN_ENV = 4, BTN_LFO = 5, BTN_EDIT = 6,
       BTN_GLO = 7, BTN_HOME = 8, BTN_SAVE = 9, BTN_ARP = 10, BTN_SEQ = 11, BTN_PLAY = 12, BTN_REC = 13 };
enum { ENC_SELECT = 0, ENC_ALGORITHM = 1, ENC_KNOB1 = 2, ENC_KNOB2 = 3, ENC_KNOB3 = 4, ENC_KNOB4 = 5, ENC_PRESETS = 6 };

/* Mock usb.c / ota.c framing hooks */
static uint8_t mock_rx_inner[640];
static uint32_t mock_rx_len = 0;
static bool mock_rx_ready = false;

static uint8_t mock_tx_frames[8][640];
static uint32_t mock_tx_lens[8];
static uint32_t mock_tx_count = 0;

static int ota_frame_get(const uint8_t **p, uint32_t *n)
{
    if (!mock_rx_ready) return 0;
    *p = mock_rx_inner;
    *n = mock_rx_len;
    return 1;
}

static void ota_frame_done(void)
{
    mock_rx_ready = false;
}

static int ota_wire_send(const uint8_t *p, uint32_t n)
{
    assert(mock_tx_count < 8u);
    assert(n <= sizeof(mock_tx_frames[0]));
    assert(p[0] == 0xF0u && p[n - 1u] == 0xF7u);
    memcpy(mock_tx_frames[mock_tx_count], p, n);
    mock_tx_lens[mock_tx_count] = n;
    mock_tx_count++;
    return 0;
}

#include "chord_recognizer.h"
#include "note_names.h"
#include "preset_manager.h"
#include "sysex.c"
#include "preset_manager.c"

static void mock_capture_patch(patch_preset_t *p)
{
    preset_init_default(p, true);
    memcpy(p->name, "LIVE TEST PATCH ", PRESET_NAME_LEN);
    p->name[PRESET_NAME_LEN] = '\0';
}
static void mock_recall_patch(const patch_preset_t *p)
{
    (void)p;
    mock_patch_recall_calls++;
}
static void mock_capture_chord(chord_preset_t *c)
{
    chord_preset_init_default(c, true);
    memcpy(c->name, "LIVE TEST CHORD ", PRESET_NAME_LEN);
    c->name[PRESET_NAME_LEN] = '\0';
}
static void mock_recall_chord(const chord_preset_t *c)
{
    mock_chord_recall_calls++;
    memcpy(mock_live_chord, c->chord_map.voice_notes[60 - CHORD_TRIGGER_FIRST], 4);
}
static void mock_capture_snap(preset_category_t cat, snapshot_preset_t *s)
{
    memset(s, 0, sizeof(*s));
    s->module_id = (uint8_t)cat;
    s->flags = PRESET_FLAG_USED;
    memcpy(s->name, "LIVE SNAP       ", PRESET_NAME_LEN);
    s->params[0] = 77;
}
static void mock_recall_snap(preset_category_t cat, const snapshot_preset_t *s)
{
    (void)cat; (void)s;
    mock_snap_recall_calls++;
}
static void mock_silence(void) { mock_silence_calls++; }
static void mock_toast(const char *msg, uint8_t is_err)
{
    (void)is_err;
    mock_toast_calls++;
    strncpy(mock_last_toast, msg, sizeof(mock_last_toast) - 1);
    mock_last_toast[sizeof(mock_last_toast) - 1] = '\0';
}
static uint8_t mock_get_midi_ch(void) { return mock_midi_ch; }

static void send_to_fw(uint8_t cmd, uint8_t arg0, const uint8_t *raw, uint32_t raw_len)
{
    mock_tx_count = 0;
    mock_rx_inner[0] = 0x7Du;
    mock_rx_inner[1] = 0x43u;
    mock_rx_inner[2] = 0x4Fu;
    mock_rx_inner[3] = cmd & 0x7Fu;
    mock_rx_inner[4] = arg0 & 0x7Fu;
    mock_rx_inner[5] = (uint8_t)((raw_len >> 7) & 0x7Fu);
    mock_rx_inner[6] = (uint8_t)(raw_len & 0x7Fu);
    uint32_t packed = raw_len ? sysex_pack_7bit(raw, raw_len, &mock_rx_inner[7], sizeof(mock_rx_inner) - 8u) : 0u;
    uint32_t pos = 7u + packed;
    uint8_t chk = 0;
    for (uint32_t i = 3u; i < pos; i++) chk ^= mock_rx_inner[i];
    mock_rx_inner[pos++] = chk & 0x7Fu;
    mock_rx_len = pos;
    mock_rx_ready = true;
    sysex_poll();
    assert(!mock_rx_ready); /* Firmware must consume and clear the frame */
}

static uint32_t decode_tx_frame(uint32_t idx, uint8_t *cmd, uint8_t *arg0, uint8_t *raw_out, uint32_t max_out)
{
    assert(idx < mock_tx_count);
    const uint8_t *f = mock_tx_frames[idx];
    uint32_t n = mock_tx_lens[idx];
    assert(n >= 10u && f[0] == 0xF0u && f[1] == 0x7Du && f[2] == 0x43u && f[3] == 0x4Fu && f[n - 1u] == 0xF7u);
    uint8_t chk = 0;
    for (uint32_t i = 4u; i < n - 2u; i++) chk ^= f[i];
    assert((chk & 0x7Fu) == f[n - 2u]);
    *cmd = f[4];
    *arg0 = f[5];
    uint32_t expected = ((uint32_t)f[6] << 7) | f[7];
    uint32_t decoded = (n > 10u) ? sysex_unpack_7bit(&f[8], n - 10u, raw_out, max_out) : 0u;
    assert(decoded == expected);
    return decoded;
}

static void print_hex(const uint8_t *p, uint32_t n)
{
    printf("\"");
    for (uint32_t i = 0; i < n; i++) printf("%02x", p[i]);
    printf("\"");
}

static void dump_golden(void)
{
    uint8_t cmd, arg0, raw[512];
    preset_manager_init(NULL, NULL);
    preset_manager_register_hooks(mock_capture_patch, mock_recall_patch,
                                  mock_capture_chord, mock_recall_chord,
                                  mock_capture_snap, mock_recall_snap);
    preset_manager_register_sysex_hooks(mock_silence, mock_toast, mock_get_midi_ch);

    printf("{\n");

    /* INFO frame */
    send_to_fw(CMD_PING, 0, NULL, 0);
    assert(mock_tx_count == 1u);
    printf("  \"info_frame\": "); print_hex(mock_tx_frames[0], mock_tx_lens[0]); printf(",\n");

    /* Chord preset raw + frame (slot 0 INIT CHORDS) */
    chord_preset_t cp;
    assert(preset_sysex_export_chord(0, &cp));
    send_to_fw(CMD_GET_CHORD, 0, NULL, 0);
    assert(mock_tx_count == 1u);
    printf("  \"chord_raw\": "); print_hex((const uint8_t *)&cp, sizeof(cp)); printf(",\n");
    printf("  \"chord_frame\": "); print_hex(mock_tx_frames[0], mock_tx_lens[0]); printf(",\n");
    printf("  \"chord_checksum\": %u,\n", cp.checksum);

    /* Patch preset raw + frame (slot 0 INIT PATCH) */
    patch_preset_t pp;
    assert(preset_sysex_export_patch(0, &pp));
    send_to_fw(CMD_GET_PATCH, 0, NULL, 0);
    assert(mock_tx_count == 1u);
    printf("  \"patch_raw\": "); print_hex((const uint8_t *)&pp, sizeof(pp)); printf(",\n");
    printf("  \"patch_frame\": "); print_hex(mock_tx_frames[0], mock_tx_lens[0]); printf(",\n");
    printf("  \"patch_checksum\": %u,\n", pp.checksum);

    /* Snapshot preset raw + frame */
    snapshot_preset_t sp;
    memset(&sp, 0, sizeof(sp));
    memcpy(sp.name, "GOLDEN SNAP     ", PRESET_NAME_LEN);
    sp.module_id = PRESET_CAT_FX;
    sp.flags = PRESET_FLAG_USED;
    sp.params[0] = 320;
    sp.params[1] = 45;
    sp.checksum = calculate_preset_checksum(&sp, sizeof(sp));
    send_to_fw(CMD_PUT_SNAP, (1u << 3) | 2u, (const uint8_t *)&sp, sizeof(sp));
    assert(mock_tx_count == 1u);
    printf("  \"ack_frame\": "); print_hex(mock_tx_frames[0], mock_tx_lens[0]); printf(",\n");
    send_to_fw(CMD_GET_SNAP, (1u << 3) | 2u, NULL, 0);
    assert(mock_tx_count == 1u);
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    printf("  \"snap_raw\": "); print_hex((const uint8_t *)&sp, sizeof(sp)); printf(",\n");
    printf("  \"snap_frame\": "); print_hex(mock_tx_frames[0], mock_tx_lens[0]); printf(",\n");
    printf("  \"snap_checksum\": %u,\n", sp.checksum);

    /* LIST_RESP page 0 */
    send_to_fw(CMD_LIST_REQ, 0, NULL, 0);
    assert(mock_tx_count == 1u);
    printf("  \"list0_frame\": "); print_hex(mock_tx_frames[0], mock_tx_lens[0]); printf(",\n");

    /* Golden chord_name() outputs covering all qualities, slash inversions, va, jazz!, N.C. */
    static const int8_t VECTORS[][4] = {
        {60, 64, 67, -1},   /* Cmaj */
        {60, 64, 67, 72},   /* Cmaj va */
        {64, 67, 72, -1},   /* Cmaj/E */
        {60, 63, 67, -1},   /* Cm */
        {60, 64, 68, -1},   /* Caug */
        {60, 63, 66, -1},   /* Cdim */
        {60, 65, 67, -1},   /* Csus4 */
        {60, 62, 67, -1},   /* Csus2 */
        {60, 67, -1, -1},   /* C5 */
        {60, 64, 67, 71},   /* Cmaj7 */
        {60, 64, 67, 70},   /* C7 */
        {60, 63, 67, 70},   /* Cm7 */
        {60, 63, 66, 70},   /* Cm7b5 */
        {60, 63, 66, 69},   /* Cdim7 */
        {60, 63, 67, 71},   /* Cm(maj7) */
        {60, 64, 67, 69},   /* C6 */
        {60, 63, 67, 69},   /* Cm6 */
        {60, 64, 66, 70},   /* C7b5 */
        {60, 64, 68, 70},   /* C7#5 */
        {60, 64, 68, 71},   /* Cmaj7#5 */
        {60, 64, 66, 71},   /* Cmaj7b5 */
        {60, 65, 67, 70},   /* C7sus4 */
        {60, 65, 67, 71},   /* Cmaj7sus4 */
        {60, 62, 67, 70},   /* C7sus2 */
        {60, 62, 67, 71},   /* Cmaj7sus2 */
        {60, 62, 64, 67},   /* Cadd9 */
        {60, 62, 63, 67},   /* Cmadd9 */
        {60, 64, 65, 67},   /* Cadd4 */
        {60, 63, 65, 67},   /* Cmadd4 */
        {60, 64, 69, 74},   /* C6/9 */
        {60, 63, 69, 74},   /* Cm6/9 */
        {60, 61, 64, 70},   /* C7(b9) */
        {60, 63, 64, 70},   /* C7(#9) */
        {60, 61, -1, -1},   /* jazz! */
        {-1, -1, -1, -1},   /* N.C. */
        {62, 65, 69, 72},   /* Dm7 */
        {65, 69, 72, 62},   /* Dm7/F */
    };
    printf("  \"chord_names\": [\n");
    uint32_t nv = (uint32_t)(sizeof(VECTORS) / sizeof(VECTORS[0]));
    for (uint32_t i = 0; i < nv; i++) {
        char nm[24];
        chord_name(VECTORS[i], nm);
        printf("    {\"notes\":[%d,%d,%d,%d],\"name\":\"%s\"}%s\n",
               VECTORS[i][0], VECTORS[i][1], VECTORS[i][2], VECTORS[i][3],
               nm, (i + 1u < nv) ? "," : "");
    }
    printf("  ],\n");

    /* Verify hardware shortcut outputs for interop */
    chord_mapper_t cm;
    chord_mapper_factory_init(&cm);
    int8_t inv_up[4], inv_dn[4], third_s[4], fifth_s[4], ext_s[4];
    chord_shortcut_invert_octave(&cm, 60, 1);
    memcpy(inv_up, cm.voice_notes[60 - CHORD_TRIGGER_FIRST], 4);
    chord_shortcut_invert_octave(&cm, 60, -1);
    memcpy(inv_dn, cm.voice_notes[60 - CHORD_TRIGGER_FIRST], 4);
    chord_shortcut_set_third_sus(&cm, 60, 1);
    memcpy(third_s, cm.voice_notes[60 - CHORD_TRIGGER_FIRST], 4);
    chord_shortcut_set_fifth(&cm, 60, 1);
    memcpy(fifth_s, cm.voice_notes[60 - CHORD_TRIGGER_FIRST], 4);
    chord_shortcut_set_ext(&cm, 60, 1);
    memcpy(ext_s, cm.voice_notes[60 - CHORD_TRIGGER_FIRST], 4);
    printf("  \"shortcuts\": {\n");
    printf("    \"inv_up\": [%d,%d,%d,%d],\n", inv_up[0], inv_up[1], inv_up[2], inv_up[3]);
    printf("    \"inv_dn\": [%d,%d,%d,%d],\n", inv_dn[0], inv_dn[1], inv_dn[2], inv_dn[3]);
    printf("    \"third_up\": [%d,%d,%d,%d],\n", third_s[0], third_s[1], third_s[2], third_s[3]);
    printf("    \"fifth_up\": [%d,%d,%d,%d],\n", fifth_s[0], fifth_s[1], fifth_s[2], fifth_s[3]);
    printf("    \"ext_up\": [%d,%d,%d,%d]\n", ext_s[0], ext_s[1], ext_s[2], ext_s[3]);
    printf("  }\n}\n");
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--dump-golden") == 0) {
        dump_golden();
        return 0;
    }

    printf("Starting bidirectional SysEx protocol tests...\n");
    preset_manager_init(NULL, NULL);
    preset_manager_register_hooks(mock_capture_patch, mock_recall_patch,
                                  mock_capture_chord, mock_recall_chord,
                                  mock_capture_snap, mock_recall_snap);
    preset_manager_register_sysex_hooks(mock_silence, mock_toast, mock_get_midi_ch);

    uint8_t cmd, arg0, raw[512];
    uint32_t len;

    /* 1. PING -> INFO */
    send_to_fw(CMD_PING, 0, NULL, 0);
    len = decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_INFO && len == 16u);
    assert(raw[0] == PRESET_SCHEMA_VERSION);
    assert(raw[2] == 64u && raw[3] == 32u && raw[4] == 6u && raw[5] == 8u);
    assert(raw[6] == 48u && raw[7] == 84u);
    assert((uint16_t)(raw[8] | (raw[9] << 8)) == 348u);
    assert((uint16_t)(raw[10] | (raw[11] << 8)) == 176u);
    assert((uint16_t)(raw[12] | (raw[13] << 8)) == 56u);
    assert(raw[14] == 1u && raw[15] == mock_midi_ch);

    /* 2. LIST_REQ across all 9 pages (0..8) */
    for (uint8_t pg = 0; pg < 9u; pg++) {
        send_to_fw(CMD_LIST_REQ, pg, NULL, 0);
        len = decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
        assert(cmd == CMD_LIST_RESP && arg0 == pg && len == 272u);
        if (pg == 0u || pg == 4u) assert(raw[0] == PRESET_FLAG_USED);
    }
    send_to_fw(CMD_LIST_REQ, 9u, NULL, 0);
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_ERR_BAD_SLOT);

    /* 3. PUT_CHORD audition (SYSEX_SLOT_ACTIVE) touches live RAM only, zero flash writes */
    chord_preset_t aud_c;
    chord_preset_init_default(&aud_c, true);
    memcpy(aud_c.name, "AUDITION CHORD  ", PRESET_NAME_LEN);
    aud_c.chord_map.voice_notes[60 - CHORD_TRIGGER_FIRST][0] = 60;
    aud_c.chord_map.voice_notes[60 - CHORD_TRIGGER_FIRST][1] = 63;
    aud_c.chord_map.voice_notes[60 - CHORD_TRIGGER_FIRST][2] = 67;
    aud_c.chord_map.voice_notes[60 - CHORD_TRIGGER_FIRST][3] = 70;
    aud_c.checksum = calculate_preset_checksum(&aud_c, sizeof(aud_c));
    send_to_fw(CMD_PUT_CHORD, SYSEX_SLOT_ACTIVE, (const uint8_t *)&aud_c, sizeof(aud_c));
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);
    assert(mock_chord_recall_calls == 1u);
    assert(mock_live_chord[0] == 60 && mock_live_chord[1] == 63 && mock_live_chord[3] == 70);
    assert(mock_total_flash_writes == 0u);
    assert(preset_sysex_get_dirty_mask() == 0u);

    /* 4. Batch PUT across Patch slots 0 & 2, Chord slot 4 (including slot 31), and Snap blob 0 -> 0 flash writes until COMMIT */
    patch_preset_t p;
    preset_init_default(&p, true);
    memcpy(p.name, "BATCH P03       ", PRESET_NAME_LEN);
    p.synth_parameters[24] = 33;
    p.checksum = calculate_preset_checksum(&p, sizeof(p));
    send_to_fw(CMD_PUT_PATCH, 3u, (const uint8_t *)&p, sizeof(p));
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);

    memcpy(p.name, "BATCH P35       ", PRESET_NAME_LEN);
    p.checksum = calculate_preset_checksum(&p, sizeof(p));
    send_to_fw(CMD_PUT_PATCH, 35u, (const uint8_t *)&p, sizeof(p));
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);

    memcpy(p.name, "BATCH P36       ", PRESET_NAME_LEN);
    p.checksum = calculate_preset_checksum(&p, sizeof(p));
    send_to_fw(CMD_PUT_PATCH, 36u, (const uint8_t *)&p, sizeof(p));
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);

    for (uint8_t cs = 1; cs < 32; cs += 3) {
        chord_preset_t c;
        chord_preset_init_default(&c, true);
        snprintf(c.name, sizeof(c.name), "CHORD %02u        ", cs);
        c.checksum = calculate_preset_checksum(&c, sizeof(c));
        send_to_fw(CMD_PUT_CHORD, cs, (const uint8_t *)&c, sizeof(c));
        decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
        assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);
    }
    /* Explicit slot 31 */
    chord_preset_t c31;
    chord_preset_init_default(&c31, true);
    memcpy(c31.name, "TOP CHORD 31    ", PRESET_NAME_LEN);
    c31.checksum = calculate_preset_checksum(&c31, sizeof(c31));
    send_to_fw(CMD_PUT_CHORD, 31u, (const uint8_t *)&c31, sizeof(c31));
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);

    snapshot_preset_t sn;
    memset(&sn, 0, sizeof(sn));
    memcpy(sn.name, "FX BATCH        ", PRESET_NAME_LEN);
    sn.module_id = PRESET_CAT_FX;
    sn.flags = PRESET_FLAG_USED;
    sn.params[0] = 440;
    sn.checksum = calculate_preset_checksum(&sn, sizeof(sn));
    send_to_fw(CMD_PUT_SNAP, (1u << 3) | 5u, (const uint8_t *)&sn, sizeof(sn));
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);

    assert(mock_total_flash_writes == 0u);
    assert(preset_sysex_get_dirty_mask() == ((1u << 0) | (1u << 2) | (1u << 4) | (1u << 5)));

    /* 5. COMMIT_FLASH writes EXACTLY 4 flash areas (patch 0, patch 2, chord 4, blob 0) */
    send_to_fw(CMD_COMMIT_FLASH, 0x7Fu, NULL, 0);
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);
    assert(mock_total_flash_writes == 4u);
    assert(mock_slot_save_count[0] == 1u && mock_slot_save_count[2] == 1u);
    assert(mock_slot_save_count[4] == 1u && mock_blob_save_count == 1u);
    assert(mock_silence_calls == 1u && mock_toast_calls == 1u);
    assert(preset_sysex_get_dirty_mask() == 0u);

    /* 6. Reload from mock flash and verify persistence via GET */
    preset_manager_init(NULL, NULL);
    send_to_fw(CMD_GET_PATCH, 35u, NULL, 0);
    len = decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_DUMP_PATCH && len == sizeof(patch_preset_t));
    assert(strncmp(((const patch_preset_t *)raw)->name, "BATCH P35", 9) == 0);
    assert(((const patch_preset_t *)raw)->synth_parameters[24] == 33);

    send_to_fw(CMD_GET_CHORD, 31u, NULL, 0);
    len = decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_DUMP_CHORD && len == sizeof(chord_preset_t));
    assert(strncmp(((const chord_preset_t *)raw)->name, "TOP CHORD 31", 12) == 0);

    send_to_fw(CMD_GET_SNAP, (1u << 3) | 5u, NULL, 0);
    len = decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_DUMP_SNAP && len == sizeof(snapshot_preset_t));
    assert(((const snapshot_preset_t *)raw)->params[0] == 440);

    /* 7. DELETE slot 0 resets to factory default instead of empty */
    uint8_t del_slot = 0u;
    send_to_fw(CMD_DELETE, 1u, &del_slot, 1u);
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_OK);
    assert((g_chord_bank[0].flags & PRESET_FLAG_USED) != 0);
    assert(strncmp(g_chord_bank[0].name, "INIT CHORDS", 11) == 0);

    /* 8. Error handling: bad checksum, bad schema, empty slot, unknown cmd */
    send_to_fw(CMD_GET_CHORD, 2u, NULL, 0);
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_ERR_EMPTY);

    chord_preset_t bad_schema = c31;
    bad_schema.version = 2;
    bad_schema.checksum = calculate_preset_checksum(&bad_schema, sizeof(bad_schema));
    send_to_fw(CMD_PUT_CHORD, 2u, (const uint8_t *)&bad_schema, sizeof(bad_schema));
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_ERR_BAD_SCHEMA);

    /* Bad wire checksum */
    mock_tx_count = 0;
    mock_rx_inner[0] = 0x7Du; mock_rx_inner[1] = 0x43u; mock_rx_inner[2] = 0x4Fu;
    mock_rx_inner[3] = CMD_PING; mock_rx_inner[4] = 0; mock_rx_inner[5] = 0; mock_rx_inner[6] = 0;
    mock_rx_inner[7] = (CMD_PING ^ 0x7Fu); /* intentionally wrong */
    mock_rx_len = 8u; mock_rx_ready = true;
    sysex_poll();
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_ERR_BAD_CHECKSUM);

    send_to_fw(0x55u, 0, NULL, 0);
    decode_tx_frame(0, &cmd, &arg0, raw, sizeof(raw));
    assert(cmd == CMD_ACK && raw[1] == SYSEX_ERR_UNKNOWN_CMD);

    /* 9. Legacy CMD_DUMP_CHORD stages onto UI_STATE_SYSEX_DUMP with null-terminated status */
    send_to_fw(CMD_DUMP_CHORD, 0, (const uint8_t *)&c31, sizeof(c31));
    assert(preset_manager_get_state() == UI_STATE_SYSEX_DUMP);
    assert(g_sysex_rx_staged && g_sysex_rx_bank == 1u);
    assert(strncmp(g_sysex_rx_status, "RX: TOP CHORD 31", 16) == 0);
    assert(g_sysex_rx_status[sizeof(g_sysex_rx_status) - 1u] == '\0');

    printf("All bidirectional SysEx protocol tests passed!\n");
    return 0;
}
