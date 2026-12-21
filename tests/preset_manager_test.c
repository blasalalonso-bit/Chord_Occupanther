/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

/* Mock hardware hooks for testing preset_manager logic */
#ifndef NSLOT
#define NSLOT 8u
#endif
static uint8_t mock_flash_slots[NSLOT][16384];
static uint8_t mock_flash_blob0[4096];
static int mock_slot_load_rc = 0;
static int mock_slot_save_rc = 0;
static int mock_blob_load_rc = 0;
static int mock_blob_save_rc = 0;

static int slot_load(uint32_t i, void *p, uint32_t n) {
    if (mock_slot_load_rc != 0 || i >= NSLOT || n > sizeof(mock_flash_slots[0])) return -1;
    memcpy(p, mock_flash_slots[i], n);
    return 0;
}

static int slot_save(uint32_t i, const void *p, uint32_t n) {
    if (mock_slot_save_rc != 0 || i >= NSLOT || n > sizeof(mock_flash_slots[0])) return -1;
    memcpy(mock_flash_slots[i], p, n);
    return 0;
}

static int blob_load(uint32_t i, void *p, uint32_t n) {
    if (mock_blob_load_rc != 0) return -1;
    if (i == 0) {
        memcpy(p, mock_flash_blob0, n);
        return 0;
    }
    return -1;
}

static int blob_save(uint32_t i, const void *p, uint32_t n) {
    if (mock_blob_save_rc != 0) return -1;
    if (i == 0) {
        memcpy(mock_flash_blob0, p, n);
        return 0;
    }
    return -1;
}

static volatile uint32_t fm1_ms = 1000;
static int32_t mock_enc[8] = {0};
static int32_t fm1_enc_take(uint32_t id) {
    if (id < 8) {
        int32_t v = mock_enc[id];
        mock_enc[id] = 0;
        return v;
    }
    return 0;
}

/* Mock graphics stubs */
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
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c) {}
static void draw_text_box(uint32_t x, uint32_t y, uint32_t w, const felucca_font_t *f, const char *s, uint16_t c, int align) {}
static void cv_begin(uint32_t w, uint32_t h, uint16_t bg) {}
static void cv_text(int32_t x, int32_t y, const felucca_font_t *f, const char *s, uint16_t c) {}
static void cv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c) {}
static void cv_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t c) {}
static int32_t text_w(const felucca_font_t *f, const char *s) { (void)f; return (int32_t)strlen(s) * 7; }
static void cv_blit(uint32_t x, uint32_t y) {}
static void ui_draw_header(const char *title) { (void)title; }
static void ui_draw_list_row(int32_t y, const char *label, const char *val, int is_active, uint16_t val_col) {
    (void)y; (void)label; (void)val; (void)is_active; (void)val_col;
}

/* Button definitions for FM1 */
enum { BTN_OCT_DOWN = 0, BTN_OCT_UP = 1, BTN_FX = 2, BTN_SEL = 3, BTN_ENV = 4, BTN_LFO = 5, BTN_EDIT = 6,
       BTN_GLO = 7, BTN_HOME = 8, BTN_SAVE = 9, BTN_ARP = 10, BTN_SEQ = 11, BTN_PLAY = 12, BTN_REC = 13 };
enum { ENC_SELECT = 0, ENC_ALGORITHM = 1, ENC_KNOB1 = 2, ENC_KNOB2 = 3, ENC_KNOB3 = 4, ENC_KNOB4 = 5, ENC_PRESETS = 6 };

#ifndef C_BLACK
#define C_BLACK 0x0000u
#endif
#ifndef SYSEX_REAL_IMPL
char g_sysex_rx_status[24] = "READY";
uint32_t g_sysex_activity_seq = 0u;
uint8_t sysex_usb_connected(void) { return 1u; }
bool sysex_trigger_export(uint8_t cmd, int16_t slot) { (void)cmd; (void)slot; return true; }
bool sysex_trigger_export_buffer(uint8_t cmd, uint8_t arg0, const uint8_t *buf, uint32_t len)
{
    (void)cmd; (void)arg0; (void)buf; (void)len;
    return true;
}
#endif

#include "preset_manager.h"
#include "preset_manager.c"

/* Mock capture and recall */
static int16_t g_test_captured[38];
static int16_t g_test_recalled[38];
static char g_test_recalled_name[PRESET_NAME_LEN + 1];

static void test_capture(int16_t params[38]) {
    memcpy(params, g_test_captured, sizeof(g_test_captured));
}

static void test_recall(const int16_t params[38], const char *name) {
    memcpy(g_test_recalled, params, sizeof(g_test_recalled));
    if (name) {
        strncpy(g_test_recalled_name, name, sizeof(g_test_recalled_name) - 1);
        g_test_recalled_name[sizeof(g_test_recalled_name) - 1] = '\0';
    }
}

int main(void)
{
    printf("Starting comprehensive preset_manager tests...\n");

    /* 1. Test Checksum calculation */
    patch_preset_t p1;
    memset(&p1, 0, sizeof(p1));
    memcpy(p1.name, "TEST0001        ", 16);
    p1.version = 1;
    p1.flags = PRESET_FLAG_USED;
    p1.synth_parameters[0] = 1234;
    p1.synth_parameters[31] = -5678;

    uint16_t cs1 = calculate_preset_checksum(&p1, sizeof(patch_preset_t));
    assert(cs1 != 0);

    /* Changing checksum field in struct does not alter calculated checksum */
    p1.checksum = 0xFFFF;
    assert(calculate_preset_checksum(&p1, sizeof(patch_preset_t)) == cs1);

    /* Changing a single data bit changes the checksum */
    p1.name[0] = 'B';
    assert(calculate_preset_checksum(&p1, sizeof(patch_preset_t)) != cs1);
    p1.name[0] = 'T';
    p1.synth_parameters[0] = 1235;
    assert(calculate_preset_checksum(&p1, sizeof(patch_preset_t)) != cs1);
    p1.synth_parameters[0] = 1234;
    assert(calculate_preset_checksum(&p1, sizeof(patch_preset_t)) == cs1);

    /* 2. Test initialization with uninitialized flash */
    mock_slot_load_rc = -1; /* simulate empty flash */
    mock_blob_load_rc = -1;
    preset_manager_init(test_capture, test_recall);
    assert(!preset_manager_is_active());
    assert(preset_manager_get_state() == UI_STATE_PRESET_BROWSE);

    /* Slot 0 should have default INIT PATCH preset */
    const patch_preset_t *slot0 = preset_manager_get_preset(0);
    assert(slot0 != NULL);
    assert(slot0->flags & PRESET_FLAG_USED);
    assert(strncmp(slot0->name, "INIT PATCH", 10) == 0);
    assert(slot0->checksum == calculate_preset_checksum(slot0, sizeof(patch_preset_t)));

    /* Slots 1-63 should be empty */
    for (int i = 1; i < TOTAL_PATCH_PRESETS; i++) {
        const patch_preset_t *pi = preset_manager_get_preset(i);
        assert(pi != NULL);
        assert(!(pi->flags & PRESET_FLAG_USED));
    }

    /* 3. Test find_next_available_slot */
    mock_slot_load_rc = 0; /* flash ok now */
    mock_blob_load_rc = 0;
    int16_t next_slot = find_next_available_slot(0);
    assert(next_slot == 1);

    /* Fill slot 1 */
    g_test_captured[0] = 42;
    execute_preset_save(1, "SECOND PATCH    ");
    next_slot = find_next_available_slot(0);
    assert(next_slot == 2);
    next_slot = find_next_available_slot(1);
    assert(next_slot == 2);

    /* 4. Test execute_preset_load and recall */
    memset(g_test_recalled, 0, sizeof(g_test_recalled));
    bool loaded = execute_preset_load(1);
    assert(loaded == true);
    assert(g_test_recalled[0] == 42);
    assert(strncmp(g_test_recalled_name, "SECOND PATCH", 12) == 0);

    /* Loading empty slot returns false */
    loaded = execute_preset_load(2);
    assert(loaded == false);

    /* 5. Test State Machine Transitions:
     * - Open preset browser via BTN_SAVE (or preset_manager_open)
     * - Turn ENC_PRESETS to browse slot 1
     * - Press BTN_OCT_DOWN (OCT-) to recall
     */
    preset_manager_open();
    assert(preset_manager_is_active());
    assert(preset_manager_get_state() == UI_STATE_PRESET_BROWSE);

    /* Turn encoder to select slot 1 */
    mock_enc[ENC_PRESETS] = 1;
    preset_manager_handle_encoders();
    assert(preset_manager_get_current_slot() == 1);

    /* Recall slot 1 via BTN_OCT_DOWN (OCT-) */
    g_test_recalled[0] = 0;
    preset_manager_handle_buttons(1u << BTN_OCT_DOWN);
    assert(!preset_manager_is_active()); /* Closes and returns to live view */
    assert(g_test_recalled[0] == 42);

    /* 6. Test 16-Character Multi-Knob Naming Workflow:
     * - Open -> Press BTN_OCT_UP (OCT+) -> UI_STATE_SAVE_NAME
     * - ENC_SELECT navigates 0..15
     * - Knob 1 cycles 'A'..'Z'
     * - Knob 2 cycles 'a'..'z'
     * - Knob 3 cycles special chars
     * - Knob 4 cycles '0'..'9'
     */
    preset_manager_open();
    assert(preset_manager_get_current_slot() == 1);

    preset_manager_handle_buttons(1u << BTN_OCT_UP);
    assert(preset_manager_get_state() == UI_STATE_SAVE_NAME);
    assert(g_cursor_pos == 0);

    /* Pos 0 starts as 'S' from 'SECOND PATCH    '.
     * Knob 1 turns +1 from 'S' (index 18) -> 'T' (index 19) */
    mock_enc[ENC_KNOB1] = 1;
    preset_manager_handle_encoders();
    assert(g_edit_name[0] == 'T');

    /* Move cursor to pos 1 via ENC_SELECT */
    mock_enc[ENC_SELECT] = 1;
    preset_manager_handle_encoders();
    assert(g_cursor_pos == 1);

    /* Knob 2 test at pos 1: set lowercase 'b' */
    mock_enc[ENC_KNOB2] = 2;
    preset_manager_handle_encoders();
    assert(g_edit_name[1] == 'b');

    /* Move cursor to pos 2 */
    mock_enc[ENC_SELECT] = 1;
    preset_manager_handle_encoders();
    assert(g_cursor_pos == 2);

    /* Knob 3 test at pos 2: special char */
    mock_enc[ENC_KNOB3] = 2; /* index 1 in ' -_+*?/' is '-' */
    preset_manager_handle_encoders();
    assert(g_edit_name[2] == '-');

    /* Move cursor to pos 3 */
    mock_enc[ENC_SELECT] = 1;
    preset_manager_handle_encoders();
    assert(g_cursor_pos == 3);

    /* Knob 4 test at pos 3: number '9' */
    mock_enc[ENC_KNOB4] = 10; /* wraps to '9' */
    preset_manager_handle_encoders();
    assert(g_edit_name[3] == '9');

    /* Test cursor wrap-around at 16 positions: es = 13 (3 + 13 = 16 = 0) */
    mock_enc[ENC_SELECT] = 13;
    preset_manager_handle_encoders();
    assert(g_cursor_pos == 0);

    /* Confirm save with new name via BTN_OCT_UP (OCT+) */
    preset_manager_handle_buttons(1u << BTN_OCT_UP);
    assert(preset_manager_get_state() == UI_STATE_PRESET_BROWSE);
    assert(preset_manager_get_current_slot() == 1);
    assert(g_patch_bank[1].name[0] == 'T');
    assert(g_patch_bank[1].name[1] == 'b');
    assert(g_patch_bank[1].name[2] == '-');
    assert(g_patch_bank[1].name[3] == '9');

    /* 8. Test 3-Tier Hierarchy: Chords and Module Snapshots */
    /* Category: CHORD (16 slots) */
    preset_manager_open_category(PRESET_CAT_CHORD);
    assert(preset_manager_is_active());
    assert(preset_manager_get_current_category() == PRESET_CAT_CHORD);
    int16_t next_chord_slot = find_next_available_category_slot(PRESET_CAT_CHORD, 0);
    assert(next_chord_slot == 1);

    execute_category_save(PRESET_CAT_CHORD, 1, "MY CHORD MAP    ");
    assert(g_chord_bank[1].flags & PRESET_FLAG_USED);
    assert(strncmp(g_chord_bank[1].name, "MY CHORD MAP", 12) == 0);
    assert(execute_category_load(PRESET_CAT_CHORD, 1) == true);
    preset_manager_close();

    /* Category: EDIT SNAPSHOT (8 slots) */
    preset_manager_open_category(PRESET_CAT_EDIT);
    assert(preset_manager_get_current_category() == PRESET_CAT_EDIT);
    int16_t next_edit_slot = find_next_available_category_slot(PRESET_CAT_EDIT, 0);
    assert(next_edit_slot == 0);

    execute_category_save(PRESET_CAT_EDIT, 0, "WARM JUNO       ");
    assert(g_snapshot_bank[0][0].flags & PRESET_FLAG_USED);
    assert(strncmp(g_snapshot_bank[0][0].name, "WARM JUNO", 9) == 0);
    assert(execute_category_load(PRESET_CAT_EDIT, 0) == true);
    preset_manager_close();

    /* Category: FX SNAPSHOT (8 slots) */
    preset_manager_open_category(PRESET_CAT_FX);
    assert(preset_manager_get_current_category() == PRESET_CAT_FX);
    int16_t next_fx_slot = find_next_available_category_slot(PRESET_CAT_FX, 0);
    assert(next_fx_slot == 0);

    execute_category_save(PRESET_CAT_FX, 0, "DUB DELAY       ");
    assert(g_snapshot_bank[1][0].flags & PRESET_FLAG_USED);
    assert(strncmp(g_snapshot_bank[1][0].name, "DUB DELAY", 9) == 0);
    assert(execute_category_load(PRESET_CAT_FX, 0) == true);
    preset_manager_close();

    /* Category: OSC SNAPSHOT (8 slots) */
    preset_manager_open_category(PRESET_CAT_OSC);
    execute_category_save(PRESET_CAT_OSC, 0, "SUPER SAW       ");
    assert(g_snapshot_bank[2][0].flags & PRESET_FLAG_USED);
    assert(execute_category_load(PRESET_CAT_OSC, 0) == true);
    preset_manager_close();

    /* 9. Regression test: patches (slots 0..3) and chords (slot 4, 32 slots) do not collide */
    assert(PRESET_SCHEMA_VERSION == 3);
    assert(TOTAL_CHORD_PRESETS == 32);
    assert(g_chord_bank[0].version == PRESET_SCHEMA_VERSION);
    assert(sizeof(patch_preset_t) == 348u);
    assert(sizeof(chord_preset_t) == 176u);
    assert(sizeof(snapshot_preset_t) == 56u);

    g_test_captured[0] = 100; execute_category_save(PRESET_CAT_PATCH, 8,  "PATCH SLOT0_8   ");
    g_test_captured[0] = 101; execute_category_save(PRESET_CAT_PATCH, 16, "PATCH SLOT1_16  ");
    g_test_captured[0] = 102; execute_category_save(PRESET_CAT_PATCH, 32, "PATCH SLOT2_32  ");
    g_test_captured[0] = 103; execute_category_save(PRESET_CAT_PATCH, 48, "PATCH SLOT3_48  ");
    execute_category_save(PRESET_CAT_CHORD, 2, "CHORD SLOT4_2   ");
    execute_category_save(PRESET_CAT_CHORD, 31, "CHORD SLOT4_31  ");

    /* Re-initialize from mock flash to prove persistence across all non-overlapping slots */
    mock_slot_load_rc = 0;
    mock_blob_load_rc = 0;
    preset_manager_init(test_capture, test_recall);

    assert(execute_category_load(PRESET_CAT_PATCH, 8)  && g_test_recalled[0] == 100 && strncmp(g_test_recalled_name, "PATCH SLOT0_8",  13) == 0);
    assert(execute_category_load(PRESET_CAT_PATCH, 16) && g_test_recalled[0] == 101 && strncmp(g_test_recalled_name, "PATCH SLOT1_16", 14) == 0);
    assert(execute_category_load(PRESET_CAT_PATCH, 32) && g_test_recalled[0] == 102 && strncmp(g_test_recalled_name, "PATCH SLOT2_32", 14) == 0);
    assert(execute_category_load(PRESET_CAT_PATCH, 48) && g_test_recalled[0] == 103 && strncmp(g_test_recalled_name, "PATCH SLOT3_48", 14) == 0);
    assert(execute_category_load(PRESET_CAT_CHORD, 2));
    assert(strncmp(g_chord_bank[2].name, "CHORD SLOT4_2", 13) == 0);
    assert(execute_category_load(PRESET_CAT_CHORD, 31));
    assert(strncmp(g_chord_bank[31].name, "CHORD SLOT4_31", 14) == 0);

    /* 10. Test UI_STATE_SYSEX_DUMP focus/encoder mapping (0=Mode, 1=Bank, 2=Slot) */
    preset_sysex_open_dump();
    assert(g_ui_state == UI_STATE_SYSEX_DUMP && g_sysex_param_sel == 0);
    mock_enc[ENC_ALGORITHM] = 1;
    preset_manager_handle_encoders();
    assert(g_sysex_mode == 1); /* sel 0 == Mode */
    mock_enc[ENC_SELECT] = 1;
    preset_manager_handle_encoders();
    assert(g_sysex_param_sel == 1);
    mock_enc[ENC_ALGORITHM] = 2;
    preset_manager_handle_encoders();
    assert(g_sysex_bank == 2); /* sel 1 == Bank (0..7) */
    mock_enc[ENC_SELECT] = 1;
    preset_manager_handle_encoders();
    assert(g_sysex_param_sel == 2);
    mock_enc[ENC_ALGORITHM] = 5;
    preset_manager_handle_encoders();
    assert(g_sysex_slot == 4); /* -1 + 5 == 4 */
    preset_manager_render(1);
    preset_manager_render(0);
    preset_manager_close();

    /* 11. Test Render does not crash */
    preset_manager_open_category(PRESET_CAT_PATCH);
    preset_manager_render(1);
    preset_manager_render(0);
    preset_manager_open_category(PRESET_CAT_FX);
    preset_manager_render(1);
    preset_manager_close();

    printf("All preset_manager tests passed successfully!\n");
    return 0;
}
