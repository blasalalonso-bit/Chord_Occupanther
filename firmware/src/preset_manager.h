/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "chord_mapper.h"
#include "macro_engine.h"
#include "sysex.h"

#define PRESET_NAME_LEN 16
#define TOTAL_PATCH_PRESETS   64
#define TOTAL_CHORD_PRESETS   32
#define TOTAL_SNAPSHOT_PRESETS 8
#define TOTAL_MODULES          6

/* Backwards compatibility */
#define TOTAL_PRESETS TOTAL_PATCH_PRESETS

#define PRESET_SCHEMA_VERSION 3

#define PRESET_FLAG_USED 0x01

#ifndef UI_COLOR_BG
#define UI_COLOR_BG     0x0000u
#define UI_COLOR_STATIC 0xFFFFu
#define UI_COLOR_CYAN   0x07FFu
#endif
#ifndef UI_COLOR_GREEN
#define UI_COLOR_GREEN  0x07E0u
#endif
#ifndef UI_COLOR_RED
#define UI_COLOR_RED    0xF800u
#endif
#ifndef UI_COLOR_DIM
#define UI_COLOR_DIM    0x7BEFu
#endif

typedef enum {
    PRESET_CAT_PATCH = 0,
    PRESET_CAT_CHORD,
    PRESET_CAT_EDIT,
    PRESET_CAT_FX,
    PRESET_CAT_OSC,
    PRESET_CAT_ENV,
    PRESET_CAT_LFO,
    PRESET_CAT_GLOBAL
} preset_category_t;

typedef enum {
    UI_STATE_PRESET_BROWSE = 0,
    UI_STATE_SAVE_CONFIRM,
    UI_STATE_SAVE_NAME,
    UI_STATE_CLEAR_ALL_CONFIRM,
    UI_STATE_SYSEX_DUMP
} preset_ui_state_t;

/* 1. Full Patch Preset Structure (Flash Slots 0..3, 16 patches per slot) */
typedef struct {
    char name[PRESET_NAME_LEN + 1];
    uint8_t version;
    uint8_t flags; /* Bit 0: Valid/Used flag */
    uint8_t reserved_align; /* Pad to even boundary */
    int16_t synth_parameters[38]; /* Packed voice/DSP/LFO/FX/Global params */
    chord_mapper_t chord_map;    /* 37 triggers (C3..C6) x 4 voice notes = 148 bytes */
    macro_system_t macros;       /* Active macros */
    uint16_t reserved_end;       /* Pad total struct to multiple of 4 bytes */
    uint16_t checksum;
} __attribute__((packed)) patch_preset_t;

/* Backwards-compatibility alias */
typedef patch_preset_t preset_t;

/* 2. Chord Preset Structure (Flash Slot 4, 32 chord snapshots) */
typedef struct {
    char name[PRESET_NAME_LEN + 1];
    uint8_t version;
    uint8_t flags;
    uint8_t reserved_align; /* Pad to even boundary */
    chord_mapper_t chord_map; /* 37 triggers (C3..C6) x 4 voice notes = 148 bytes */
    uint8_t reserved[6];
    uint16_t checksum;
} __attribute__((packed)) chord_preset_t;

/* 3. Snapshot Preset Structure (Flash Blob 0, 6 modules x 8 slots) */
typedef struct {
    char name[PRESET_NAME_LEN + 1];
    uint8_t module_id; /* preset_category_t (EDIT, FX, OSC, ENV, LFO, GLOBAL) */
    uint8_t flags;
    uint8_t reserved_align; /* Pad to even boundary */
    int16_t params[16]; /* Up to 32 bytes module payload */
    uint16_t reserved_end; /* Pad total struct to multiple of 4 bytes */
    uint16_t checksum;
} __attribute__((packed)) snapshot_preset_t;

/* Callback types for capturing and recalling active synth parameters */
typedef void (*patch_capture_fn_t)(patch_preset_t *preset);
typedef void (*patch_recall_fn_t)(const patch_preset_t *preset);

typedef void (*chord_capture_fn_t)(chord_preset_t *preset);
typedef void (*chord_recall_fn_t)(const chord_preset_t *preset);

typedef void (*snapshot_capture_fn_t)(preset_category_t cat, snapshot_preset_t *preset);
typedef void (*snapshot_recall_fn_t)(preset_category_t cat, const snapshot_preset_t *preset);

/* SysEx safety/UI callbacks */
typedef void (*sysex_silence_fn_t)(void);
typedef void (*sysex_toast_fn_t)(const char *msg, uint8_t is_err);
typedef uint8_t (*sysex_midi_ch_fn_t)(void);

/* Legacy callback types */
typedef void (*preset_capture_fn_t)(int16_t params[38]);
typedef void (*preset_recall_fn_t)(const int16_t params[38], const char *name);

/* Public API */
void preset_manager_init(preset_capture_fn_t legacy_capture, preset_recall_fn_t legacy_recall);
void preset_manager_register_hooks(patch_capture_fn_t patch_cap, patch_recall_fn_t patch_rec,
                                   chord_capture_fn_t chord_cap, chord_recall_fn_t chord_rec,
                                   snapshot_capture_fn_t snap_cap, snapshot_recall_fn_t snap_rec);
void preset_manager_register_sysex_hooks(sysex_silence_fn_t silence_fn,
                                         sysex_toast_fn_t toast_fn,
                                         sysex_midi_ch_fn_t midi_ch_fn);

void preset_manager_open(void);
void preset_manager_open_category(preset_category_t cat);
void preset_manager_close(void);
bool preset_manager_is_active(void);
preset_ui_state_t preset_manager_get_state(void);
preset_category_t preset_manager_get_current_category(void);
int16_t preset_manager_get_current_slot(void);
const patch_preset_t *preset_manager_get_preset(int16_t slot);

/* Helper Functions */
int16_t find_next_available_slot(int16_t current_slot);
int16_t find_next_available_category_slot(preset_category_t cat, int16_t current_slot);
uint16_t calculate_preset_checksum(const void *data, uint32_t total_size);
void execute_preset_save(int16_t target_slot, const char *custom_name);
bool execute_preset_load(int16_t target_slot);
void execute_category_save(preset_category_t cat, int16_t target_slot, const char *custom_name);
bool execute_category_load(preset_category_t cat, int16_t target_slot);

/* Input and Rendering */
void preset_manager_handle_buttons(uint32_t pressed_buttons);
void preset_manager_handle_encoders(void);
void preset_manager_render(uint32_t blink_on);
void preset_manager_invalidate(void);

bool preset_sysex_export_patch(int16_t slot, patch_preset_t *out_patch);
void preset_sysex_import_patch(int16_t slot, const patch_preset_t *in_patch);
bool preset_sysex_export_chord(int16_t slot, chord_preset_t *out_chord);
void preset_sysex_import_chord(int16_t slot, const chord_preset_t *in_chord);
bool preset_sysex_export_snapshot(uint8_t mod, int16_t slot, snapshot_preset_t *out_snap);

/* Bidirectional SysEx Bank / RAM Staging / Commit APIs */
uint8_t preset_sysex_get_midi_ch(void);
void preset_sysex_get_dir_page(uint8_t page, uint8_t out_entries[16 * 17]);
bool preset_sysex_capture_active_patch_pub(patch_preset_t *out);
bool preset_sysex_capture_active_chord_pub(chord_preset_t *out);
bool preset_sysex_capture_active_snapshot_pub(uint8_t mod, snapshot_preset_t *out);
uint8_t preset_sysex_put_patch_ram(int16_t slot, const patch_preset_t *in_patch);
uint8_t preset_sysex_put_chord_ram(int16_t slot, const chord_preset_t *in_chord);
uint8_t preset_sysex_put_snapshot_ram(uint8_t mod, int16_t slot, bool audition, const snapshot_preset_t *in_snap);
uint8_t preset_sysex_delete_ram(uint8_t bank, uint8_t slot);
uint8_t preset_sysex_commit_flash(uint8_t mask, uint8_t *committed_out);
uint8_t preset_sysex_get_dirty_mask(void);
void preset_sysex_notify_activity(const char *status_msg, bool trigger_toast, bool is_err);

/* SysEx Dump UI */
void preset_sysex_open_dump(void);
void preset_sysex_stage_received(uint8_t bank_type, const void *preset_data);

