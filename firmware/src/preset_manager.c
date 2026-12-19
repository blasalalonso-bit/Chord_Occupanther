/* SPDX-License-Identifier: GPL-3.0-only */
#include "preset_manager.h"
#include "store.h"
#include "sysex.h"
#if defined(DINGHY_HOST)
#include <string.h>
#else
void *memset(void *d, int c, unsigned n);
void *memcpy(void *d, const void *s, unsigned n);
#endif
#include <stddef.h>

/* Global preset memory buffers */

/* One flash slot holds 16 patch presets (16 x 552 B = 8832 B <= SLOT_MAX 16372 B).
 * All 64 patches occupy flash slots 0..3; the chord bank occupies flash slot 4
 * (freeing slots 5..7 for future expansion). Previously patches occupied slots 0..7
 * and collided with the chord bank in slot 1. */
#define PRESETS_PER_SLOT  16u
#define PATCH_SLOT_COUNT  (TOTAL_PATCH_PRESETS / PRESETS_PER_SLOT)
#define PATCH_SLOT_OF(preset) ((uint32_t)(preset) / PRESETS_PER_SLOT)
#define CHORD_FLASH_SLOT  4u

_Static_assert((TOTAL_PATCH_PRESETS % PRESETS_PER_SLOT) == 0u,
               "patch bank must divide evenly into flash slots");
_Static_assert(PATCH_SLOT_COUNT <= CHORD_FLASH_SLOT && CHORD_FLASH_SLOT < NSLOT,
               "chord flash slot must not overlap patch slots");
_Static_assert(PRESETS_PER_SLOT * sizeof(patch_preset_t) <= SLOT_MAX,
               "patch slot must fit one flash slot");
_Static_assert(TOTAL_CHORD_PRESETS * sizeof(chord_preset_t) <= SLOT_MAX,
               "chord bank must fit one flash slot");
_Static_assert(TOTAL_MODULES * TOTAL_SNAPSHOT_PRESETS * sizeof(snapshot_preset_t) <= SECTOR_MAX,
               "snapshot bank must fit one flash sector");
#if defined(DINGHY_HOST)
#define PRESET_POOL_ATTR __attribute__((aligned(4)))
#else
#define PRESET_POOL_ATTR __attribute__((section(".pool"), aligned(4)))
#endif
static patch_preset_t g_patch_bank[TOTAL_PATCH_PRESETS] PRESET_POOL_ATTR;
static chord_preset_t g_chord_bank[TOTAL_CHORD_PRESETS] PRESET_POOL_ATTR;
/* Snapshots: 6 modules x 8 slots */
static snapshot_preset_t g_snapshot_bank[TOTAL_MODULES][TOTAL_SNAPSHOT_PRESETS] PRESET_POOL_ATTR;

/* State Machine Variables */
static preset_category_t g_category = PRESET_CAT_PATCH;
static preset_ui_state_t g_ui_state = UI_STATE_PRESET_BROWSE;
static int16_t g_current_slot = 0;
static int16_t g_target_slot = 0;
static uint8_t g_cursor_pos = 0; /* 0..15 across 16 characters */
static bool g_active = false;
static uint32_t g_saved_flash_ms = 0;
static uint32_t g_last_drawn_hash = ~0u;

/* SysEx Dump UI state */
static uint8_t g_sysex_mode = 0;      /* 0=EXPORT, 1=IMPORT */
static uint8_t g_sysex_bank = 0;      /* 0=PATCH, 1=CHORD */
static int16_t g_sysex_slot = -1;     /* -1=ACTIVE, 0..N-1=slot index */
static uint8_t g_sysex_param_sel = 0; /* 0=Slot, 1=Bank, 2=Mode (focused param) */
static bool g_sysex_rx_staged = false;
static bool g_sysex_rx_is_patch = true;
static bool g_sysex_executed = false;   /* true after BTN_OCT_UP execution, shown in status */
static patch_preset_t g_sysex_staged_patch;
static chord_preset_t g_sysex_staged_chord;

/* Working name buffer for editing */
static char g_edit_name[PRESET_NAME_LEN + 1];

/* Callbacks for synth parameter capture and recall */
static preset_capture_fn_t g_legacy_capture_fn = NULL;
static preset_recall_fn_t g_legacy_recall_fn = NULL;
static patch_capture_fn_t g_patch_capture_fn = NULL;
static patch_recall_fn_t g_patch_recall_fn = NULL;
static chord_capture_fn_t g_chord_capture_fn = NULL;
static chord_recall_fn_t g_chord_recall_fn = NULL;
static snapshot_capture_fn_t g_snapshot_capture_fn = NULL;
static snapshot_recall_fn_t g_snapshot_recall_fn = NULL;

/* Knob-specific Character Sets */
static void preset_init_default(patch_preset_t *preset, bool mark_used);
static bool validate_patch_preset(const patch_preset_t *p);
/* Knob 1: Uppercase alphabet */
static const char CHARSET_UPPER[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
#define CHARSET_UPPER_LEN 26u

/* Knob 2: Lowercase alphabet */
static const char CHARSET_LOWER[] = "abcdefghijklmnopqrstuvwxyz";
#define CHARSET_LOWER_LEN 26u

/* Knob 3: Special characters */
static const char CHARSET_SPECIAL[] = " -_+*/?";
#define CHARSET_SPECIAL_LEN 7u

/* Knob 4: Numbers */
static const char CHARSET_NUM[] = "0123456789";
#define CHARSET_NUM_LEN 10u

/* Dash coordinate layout for 16 characters spanning across screen */
/* Screen width: 240px. 16 chars at 14px step (dash 10px, gap 4px), X: 8 to 226 */
static const struct { uint8_t x0; uint8_t x1; } DASH_COORDS_16[PRESET_NAME_LEN] = {
    {  8, 18 }, { 22, 32 }, { 36, 46 }, { 50, 60 },
    { 64, 74 }, { 78, 88 }, { 92, 102 }, { 106, 116 },
    { 120, 130 }, { 134, 144 }, { 148, 158 }, { 162, 172 },
    { 176, 186 }, { 190, 200 }, { 204, 214 }, { 218, 228 }
};

/* Character X placement centered above dashes */
static const uint8_t CHAR_X_16[PRESET_NAME_LEN] = {
     9,  23,  37,  51,  65,  79,  93, 107,
    121, 135, 149, 163, 177, 191, 205, 219
};

/* Category Headers */
static const char *CATEGORY_TITLES[] = {
    "SAVE PATCH",
    "CHORD SNAPSHOT",
    "EDIT SNAPSHOT",
    "FX SNAPSHOT",
    "OSC SNAPSHOT",
    "ENV SNAPSHOT",
    "LFO SNAPSHOT",
    "GLOBAL SNAPSHOT"
};

/* Fast rotational XOR checksum over struct (excluding the checksum field itself) */
uint16_t calculate_preset_checksum(const void *data, uint32_t total_size)
{
    if (!data || total_size <= sizeof(uint16_t)) return 0;
    const uint8_t *p = (const uint8_t *)data;
    uint32_t len = total_size - (uint32_t)sizeof(uint16_t);
    uint16_t cs = 0x5A3Cu;
    for (uint32_t i = 0; i < len; i++) {
        cs = (uint16_t)(((cs << 1) | (cs >> 15)) ^ p[i]);
    }
    return cs;
}

static inline int16_t get_category_max_slots(preset_category_t cat)
{
    switch (cat) {
        case PRESET_CAT_PATCH: return TOTAL_PATCH_PRESETS;
        case PRESET_CAT_CHORD: return TOTAL_CHORD_PRESETS;
        default:               return TOTAL_SNAPSHOT_PRESETS;
    }
}

static inline int get_module_index(preset_category_t cat)
{
    if (cat >= PRESET_CAT_EDIT && cat <= PRESET_CAT_GLOBAL) {
        return (int)(cat - PRESET_CAT_EDIT);
    }
    return 0;
}

/* Scans forward through active bank to locate the next empty slot */
int16_t find_next_available_category_slot(preset_category_t cat, int16_t current_slot)
{
    int16_t max_slots = get_category_max_slots(cat);
    if (current_slot < 0 || current_slot >= max_slots) {
        current_slot = 0;
    }

    /* First check current_slot itself if it is unused */
    if (cat == PRESET_CAT_PATCH) {
        if (!(g_patch_bank[current_slot].flags & PRESET_FLAG_USED)) return current_slot;
        for (int16_t step = 1; step <= max_slots; step++) {
            int16_t idx = (int16_t)((current_slot + step) % max_slots);
            if (!(g_patch_bank[idx].flags & PRESET_FLAG_USED)) {
                return idx;
            }
        }
    } else if (cat == PRESET_CAT_CHORD) {
        if (!(g_chord_bank[current_slot].flags & PRESET_FLAG_USED)) return current_slot;
        for (int16_t step = 1; step <= max_slots; step++) {
            int16_t idx = (int16_t)((current_slot + step) % max_slots);
            if (!(g_chord_bank[idx].flags & PRESET_FLAG_USED)) {
                return idx;
            }
        }
    } else {
        int m = get_module_index(cat);
        if (!(g_snapshot_bank[m][current_slot].flags & PRESET_FLAG_USED)) return current_slot;
        for (int16_t step = 1; step <= max_slots; step++) {
            int16_t idx = (int16_t)((current_slot + step) % max_slots);
            if (!(g_snapshot_bank[m][idx].flags & PRESET_FLAG_USED)) {
                return idx;
            }
        }
    }
    return (int16_t)((current_slot + 1) % max_slots);
}

int16_t find_next_available_slot(int16_t current_slot)
{
    return find_next_available_category_slot(g_category, current_slot);
}

/* Write one flash slot holding 16 patch presets to flash.
 * Slot s (0..PATCH_SLOT_COUNT-1) stores presets [16*s .. 16*s+15]; all are in RAM. */
static int save_patch_slot(uint32_t slot)
{
    if (slot >= PATCH_SLOT_COUNT) return -1;
    return slot_save(slot, &g_patch_bank[slot * PRESETS_PER_SLOT],
                     (uint32_t)(PRESETS_PER_SLOT * sizeof(patch_preset_t)));
}

/* Commit preset to flash storage */
void execute_category_save(preset_category_t cat, int16_t target_slot, const char *custom_name)
{
    int16_t max_slots = get_category_max_slots(cat);
    if (target_slot < 0 || target_slot >= max_slots) return;

    if (cat == PRESET_CAT_PATCH) {
        patch_preset_t *p = &g_patch_bank[target_slot];
        int i = 0;
        if (custom_name) {
            while (i < PRESET_NAME_LEN && custom_name[i] != '\0') {
                p->name[i] = custom_name[i];
                i++;
            }
        }
        while (i < PRESET_NAME_LEN) {
            p->name[i] = ' ';
            i++;
        }
        p->name[PRESET_NAME_LEN] = '\0';
        p->version = PRESET_SCHEMA_VERSION;
        p->flags = PRESET_FLAG_USED;

        if (g_patch_capture_fn) {
            g_patch_capture_fn(p);
        } else if (g_legacy_capture_fn) {
            int16_t params[38];
            g_legacy_capture_fn(params);
            memcpy(p->synth_parameters, params, sizeof(params));
        }
        p->checksum = calculate_preset_checksum(p, (uint32_t)sizeof(patch_preset_t));

        /* One flash slot holds 16 patch presets: write the slot that owns target_slot */
        if (save_patch_slot(PATCH_SLOT_OF(target_slot)) != 0)
            return;
    } else if (cat == PRESET_CAT_CHORD) {
        chord_preset_t *p = &g_chord_bank[target_slot];
        int i = 0;
        if (custom_name) {
            while (i < PRESET_NAME_LEN && custom_name[i] != '\0') {
                p->name[i] = custom_name[i];
                i++;
            }
        }
        while (i < PRESET_NAME_LEN) {
            p->name[i] = ' ';
            i++;
        }
        p->name[PRESET_NAME_LEN] = '\0';
        p->version = PRESET_SCHEMA_VERSION;
        p->flags = PRESET_FLAG_USED;

        if (g_chord_capture_fn) {
            g_chord_capture_fn(p);
        }
        p->checksum = calculate_preset_checksum(p, (uint32_t)sizeof(chord_preset_t));

        if (slot_save(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank)) != 0)
            return;
    } else {
        int m = get_module_index(cat);
        snapshot_preset_t *p = &g_snapshot_bank[m][target_slot];
        int i = 0;
        if (custom_name) {
            while (i < PRESET_NAME_LEN && custom_name[i] != '\0') {
                p->name[i] = custom_name[i];
                i++;
            }
        }
        while (i < PRESET_NAME_LEN) {
            p->name[i] = ' ';
            i++;
        }
        p->name[PRESET_NAME_LEN] = '\0';
        p->module_id = (uint8_t)cat;
        p->flags = PRESET_FLAG_USED;

        if (g_snapshot_capture_fn) {
            g_snapshot_capture_fn(cat, p);
        }
        p->checksum = calculate_preset_checksum(p, (uint32_t)sizeof(snapshot_preset_t));

        if (blob_save(0, g_snapshot_bank, (uint32_t)sizeof(g_snapshot_bank)) != 0)
            return;
    }

    g_saved_flash_ms = fm1_ms;
    g_last_drawn_hash = ~0u;
}

void execute_preset_save(int16_t target_slot, const char *custom_name)
{
    execute_category_save(g_category, target_slot, custom_name);
}

/* Load preset from bank into active synth memory */
bool execute_category_load(preset_category_t cat, int16_t target_slot)
{
    int16_t max_slots = get_category_max_slots(cat);
    if (target_slot < 0 || target_slot >= max_slots) return false;

    if (cat == PRESET_CAT_PATCH) {
        const patch_preset_t *p = &g_patch_bank[target_slot];
        if (!validate_patch_preset(p)) return false;

        if (g_patch_recall_fn) {
            g_patch_recall_fn(p);
        } else if (g_legacy_recall_fn) {
            int16_t params[38];
            memcpy(params, p->synth_parameters, sizeof(params));
            g_legacy_recall_fn(params, p->name);
        }
        return true;
    } else if (cat == PRESET_CAT_CHORD) {
        const chord_preset_t *p = &g_chord_bank[target_slot];
        if (!(p->flags & PRESET_FLAG_USED)) return false;
        if (p->checksum != calculate_preset_checksum(p, (uint32_t)sizeof(chord_preset_t))) return false;

        if (g_chord_recall_fn) {
            g_chord_recall_fn(p);
        }
        return true;
    } else {
        int m = get_module_index(cat);
        const snapshot_preset_t *p = &g_snapshot_bank[m][target_slot];
        if (!(p->flags & PRESET_FLAG_USED)) return false;
        if (p->checksum != calculate_preset_checksum(p, (uint32_t)sizeof(snapshot_preset_t))) return false;

        if (g_snapshot_recall_fn) {
            g_snapshot_recall_fn(cat, p);
        }
        return true;
    }
}

bool execute_preset_load(int16_t target_slot)
{
    return execute_category_load(g_category, target_slot);
}

/* --- Sysex import/export --- */

/* Export: copy a preset from the bank into the caller's buffer */
bool preset_sysex_export_patch(int16_t slot, patch_preset_t *out_patch)
{
    if (slot < 0 || slot >= TOTAL_PATCH_PRESETS) return false;
    if (!(g_patch_bank[slot].flags & PRESET_FLAG_USED)) return false;
    if (g_patch_bank[slot].checksum != calculate_preset_checksum(&g_patch_bank[slot], (uint32_t)sizeof(patch_preset_t))) return false;
    memcpy(out_patch, &g_patch_bank[slot], sizeof(patch_preset_t));
    return true;
}

/* Import: store a received patch into the bank slot and persist to flash */
void preset_sysex_import_patch(int16_t slot, const patch_preset_t *in_patch)
{
    if (slot < 0 || slot >= TOTAL_PATCH_PRESETS) return;
    if (!in_patch) return;
    memcpy(&g_patch_bank[slot], in_patch, sizeof(patch_preset_t));
    g_patch_bank[slot].flags = PRESET_FLAG_USED;
    g_patch_bank[slot].checksum = calculate_preset_checksum(&g_patch_bank[slot], (uint32_t)sizeof(patch_preset_t));
    save_patch_slot(PATCH_SLOT_OF(slot));
    g_saved_flash_ms = fm1_ms;
    g_last_drawn_hash = ~0u;
}

/* Export: copy a chord preset from the bank into the caller's buffer */
bool preset_sysex_export_chord(int16_t slot, chord_preset_t *out_chord)
{
    if (slot < 0 || slot >= TOTAL_CHORD_PRESETS) return false;
    if (!(g_chord_bank[slot].flags & PRESET_FLAG_USED)) return false;
    if (g_chord_bank[slot].checksum != calculate_preset_checksum(&g_chord_bank[slot], (uint32_t)sizeof(chord_preset_t))) return false;
    memcpy(out_chord, &g_chord_bank[slot], sizeof(chord_preset_t));
    return true;
}

/* Import: store a received chord preset into the bank slot and persist to flash */
void preset_sysex_import_chord(int16_t slot, const chord_preset_t *in_chord)
{
    if (slot < 0 || slot >= TOTAL_CHORD_PRESETS) return;
    if (!in_chord) return;
    memcpy(&g_chord_bank[slot], in_chord, sizeof(chord_preset_t));
    g_chord_bank[slot].flags = PRESET_FLAG_USED;
    g_chord_bank[slot].checksum = calculate_preset_checksum(&g_chord_bank[slot], (uint32_t)sizeof(chord_preset_t));
    if (slot_save(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank)) != 0) return;
    g_saved_flash_ms = fm1_ms;
    g_last_drawn_hash = ~0u;
}

/* --- SysEx Dump UI helpers --- */

static int16_t sysex_slot_max(void)
{
    return g_sysex_bank == 0 ? TOTAL_PATCH_PRESETS : TOTAL_CHORD_PRESETS;
}

/* Capture the live synth state into a patch preset for ACTIVE export */
static bool preset_sysex_capture_active_patch(patch_preset_t *out)
{
    if (!g_patch_capture_fn) return false;
    memset(out, 0, sizeof(*out));
    memcpy(out->name, "ACTIVE PATCH    ", PRESET_NAME_LEN);
    out->name[PRESET_NAME_LEN] = '\0';
    out->version = PRESET_SCHEMA_VERSION;
    out->flags = PRESET_FLAG_USED;
    g_patch_capture_fn(out);
    out->checksum = calculate_preset_checksum(out, (uint32_t)sizeof(*out));
    return true;
}

/* Open the SysEx Dump screen in EXPORT mode */
void preset_sysex_open_dump(void)
{
    lcd_fill(0, 0, 240, 240, C_BLACK);
    g_active = true;
    g_ui_state = UI_STATE_SYSEX_DUMP;
    g_sysex_mode = 0;   /* EXPORT */
    g_sysex_bank = 0;   /* PATCH */
    g_sysex_slot = -1;  /* ACTIVE */
    g_sysex_param_sel = 0;
    g_sysex_rx_staged = false;
    g_sysex_executed = false;
    g_last_drawn_hash = ~0u;
}

/* Stage a received SysEx preset and switch to IMPORT mode */
void preset_sysex_stage_received(bool is_patch, const void *preset_data)
{
    g_sysex_rx_staged = true;
    g_sysex_rx_is_patch = is_patch;
    g_sysex_mode = 1;   /* IMPORT */
    g_ui_state = UI_STATE_SYSEX_DUMP;
    g_active = true;
    g_sysex_param_sel = 0;
    g_sysex_executed = false;
    g_last_drawn_hash = ~0u;

    if (is_patch)
        memcpy(&g_sysex_staged_patch, preset_data, sizeof(patch_preset_t));
    else
        memcpy(&g_sysex_staged_chord, preset_data, sizeof(chord_preset_t));
}

/* Execute an export: stream the selected bank+slot as SysEx */
static void preset_sysex_do_export(void)
{
    uint8_t cmd = g_sysex_bank == 0 ? CMD_DUMP_PATCH : CMD_DUMP_CHORD;

    if (g_sysex_slot < 0) {
        /* ACTIVE: capture live synth state, stream from buffer */
        if (g_sysex_bank == 0) {
            patch_preset_t active;
            if (!preset_sysex_capture_active_patch(&active)) return;
            sysex_trigger_export_buffer(CMD_DUMP_PATCH, (const uint8_t *)&active, sizeof(active));
        } else {
            chord_preset_t active;
            memset(&active, 0, sizeof(active));
            memcpy(active.name, "ACTIVE CHORD    ", PRESET_NAME_LEN);
            active.name[PRESET_NAME_LEN] = '\0';
            active.version = PRESET_SCHEMA_VERSION;
            active.flags = PRESET_FLAG_USED;
            if (g_chord_capture_fn) g_chord_capture_fn(&active);
            active.checksum = calculate_preset_checksum(&active, (uint32_t)sizeof(active));
            sysex_trigger_export_buffer(CMD_DUMP_CHORD, (const uint8_t *)&active, sizeof(active));
        }
    } else {
        /* Bank slot: stream from existing bank */
        sysex_trigger_export(cmd, g_sysex_slot);
    }
}

static int find_char_in_set(const char *set, uint32_t len, char c)
{
    for (uint32_t i = 0; i < len; i++) {
        if (set[i] == c) return (int)i;
    }
    return -1;
}

static void preset_init_default(patch_preset_t *preset, bool mark_used)
{
    memset(preset, 0, sizeof(patch_preset_t));
    memcpy(preset->name, "INIT PATCH      ", PRESET_NAME_LEN);
    preset->name[PRESET_NAME_LEN] = '\0';
    preset->version = PRESET_SCHEMA_VERSION;
    if (mark_used) preset->flags = PRESET_FLAG_USED;

    macro_system_t m;
    macro_system_init(&m);
    memcpy(&preset->macros, &m, sizeof(macro_system_t));
    chord_mapper_factory_init(&preset->chord_map);

    for (int k = 0; k < 4; k++) {
        preset->synth_parameters[0 + k] = 0;
        preset->synth_parameters[4 + k] = 0;
        preset->synth_parameters[8 + k] = 0;
        preset->synth_parameters[12 + k] = 36;
        preset->synth_parameters[16 + k] = 24;
        preset->synth_parameters[20 + k] = 0;
        preset->synth_parameters[24 + k] = 24;
    }
    preset->synth_parameters[36] = (int16_t)(((uint16_t)(0 + 100) & 0xFFu) | (((uint16_t)(0 + 100) & 0xFFu) << 8));
    preset->synth_parameters[37] = (int16_t)(((uint16_t)1 & 0x1Fu) | (((uint16_t)0 & 0x0Fu) << 5) | (((uint16_t)0 & 0x0Fu) << 9) | (((uint16_t)0 & 0x07u) << 13));
    preset->synth_parameters[28] = 0;
    preset->synth_parameters[29] = 0;
    preset->synth_parameters[30] = (int16_t)(((uint16_t)48 & 0x3F) | (((uint16_t)0 & 0x03) << 6) | ((((uint16_t)48 & 0x3F) | (((uint16_t)0 & 0x03) << 6)) << 8));
    preset->synth_parameters[31] = (int16_t)(((uint16_t)48 & 0x3F) | (((uint16_t)0 & 0x03) << 6) | ((((uint16_t)48 & 0x3F) | (((uint16_t)0 & 0x03) << 6)) << 8));
    preset->synth_parameters[32] = 0;
    preset->synth_parameters[33] = 0;
    preset->synth_parameters[34] = 0;
    preset->synth_parameters[35] = 0;

    preset->checksum = calculate_preset_checksum(preset, (uint32_t)sizeof(patch_preset_t));
}

static bool validate_patch_preset(const patch_preset_t *p)
{
    if (!(p->flags & PRESET_FLAG_USED)) return false;
    if (p->version != PRESET_SCHEMA_VERSION) return false;
    if (p->checksum != calculate_preset_checksum(p, (uint32_t)sizeof(patch_preset_t))) return false;
    if (p->name[PRESET_NAME_LEN] != '\0') return false;

    for (int m = 0; m < MACRO_SLOT_COUNT; m++) {
        for (int i = 0; i < MACRO_LINKS_PER_SLOT; i++) {
            if (p->macros.slots[m].links[i].dest_id >= MACRO_DEST_COUNT) return false;
        }
    }
    return true;
}


/* Initialization called at startup */
void preset_manager_init(preset_capture_fn_t legacy_capture, preset_recall_fn_t legacy_recall)
{
    g_legacy_capture_fn = legacy_capture;
    g_legacy_recall_fn = legacy_recall;
    g_active = false;
    g_category = PRESET_CAT_PATCH;
    g_ui_state = UI_STATE_PRESET_BROWSE;
    g_current_slot = 0;
    g_target_slot = 0;
    g_cursor_pos = 0;
    g_last_drawn_hash = ~0u;

    /* 1. Load Patch presets from flash slots 0..PATCH_SLOT_COUNT-1 (16 presets per slot) */
    for (uint32_t s = 0; s < PATCH_SLOT_COUNT; s++) {
        if (slot_load(s, &g_patch_bank[s * PRESETS_PER_SLOT],
                      (uint32_t)(PRESETS_PER_SLOT * sizeof(patch_preset_t))) != 0) {
            /* slot empty or corrupt: slot_load leaves rubbish on failure, so clear it */
            for (uint32_t i = 0; i < PRESETS_PER_SLOT; i++) {
                uint32_t p = s * PRESETS_PER_SLOT + i;
                memset(&g_patch_bank[p], 0, sizeof(patch_preset_t));
                g_patch_bank[p].flags = 0;
            }
        }
    }
    /* Validate every loaded preset and guarantee slot 0 holds the factory INIT PATCH */
    int slot0_valid = 0;
    for (int16_t i = 0; i < TOTAL_PATCH_PRESETS; i++) {
        if (validate_patch_preset(&g_patch_bank[i])) {
            if (i == 0)
                slot0_valid = 1;
            continue;
        }
        preset_init_default(&g_patch_bank[i], false);
    }
    if (!slot0_valid) {
        preset_init_default(&g_patch_bank[0], true);
    }

    /* 2. Load Chord presets from flash slot CHORD_FLASH_SLOT */
    if (slot_load(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank)) != 0) {
        for (int16_t i = 0; i < TOTAL_CHORD_PRESETS; i++) {
            memset(&g_chord_bank[i], 0, sizeof(chord_preset_t));
            g_chord_bank[i].flags = 0;
        }
        chord_preset_t *c0 = &g_chord_bank[0];
        c0->flags = PRESET_FLAG_USED;
        c0->version = 1;
        memcpy(c0->name, "INIT CHORDS     ", PRESET_NAME_LEN);
        c0->name[PRESET_NAME_LEN] = '\0';
        chord_mapper_factory_init(&c0->chord_map);
        c0->checksum = calculate_preset_checksum(c0, (uint32_t)sizeof(chord_preset_t));
    } else {
        for (int16_t i = 0; i < TOTAL_CHORD_PRESETS; i++) {
            if (g_chord_bank[i].flags & PRESET_FLAG_USED) {
                if (g_chord_bank[i].checksum != calculate_preset_checksum(&g_chord_bank[i], (uint32_t)sizeof(chord_preset_t))) {
                    g_chord_bank[i].flags = 0;
                }
            }
        }
    }

    /* 3. Load Snapshots from flash blob 0 */
    if (blob_load(0, g_snapshot_bank, (uint32_t)sizeof(g_snapshot_bank)) != 0) {
        for (int m = 0; m < TOTAL_MODULES; m++) {
            for (int s = 0; s < TOTAL_SNAPSHOT_PRESETS; s++) {
                memset(&g_snapshot_bank[m][s], 0, sizeof(snapshot_preset_t));
                g_snapshot_bank[m][s].flags = 0;
            }
        }
    } else {
        for (int m = 0; m < TOTAL_MODULES; m++) {
            for (int s = 0; s < TOTAL_SNAPSHOT_PRESETS; s++) {
                if (g_snapshot_bank[m][s].flags & PRESET_FLAG_USED) {
                    if (g_snapshot_bank[m][s].checksum != calculate_preset_checksum(&g_snapshot_bank[m][s], (uint32_t)sizeof(snapshot_preset_t))) {
                        g_snapshot_bank[m][s].flags = 0;
                    }
                }
            }
        }
    }
}

void preset_manager_register_hooks(patch_capture_fn_t patch_cap, patch_recall_fn_t patch_rec,
                                   chord_capture_fn_t chord_cap, chord_recall_fn_t chord_rec,
                                   snapshot_capture_fn_t snap_cap, snapshot_recall_fn_t snap_rec)
{
    g_patch_capture_fn = patch_cap;
    g_patch_recall_fn = patch_rec;
    g_chord_capture_fn = chord_cap;
    g_chord_recall_fn = chord_rec;
    g_snapshot_capture_fn = snap_cap;
    g_snapshot_recall_fn = snap_rec;
}

void preset_manager_open_category(preset_category_t cat)
{
    if (g_category != cat) {
        g_category = cat;
        g_current_slot = 0;
    }
    g_active = true;
    g_ui_state = UI_STATE_PRESET_BROWSE;
    g_cursor_pos = 0;
    g_last_drawn_hash = ~0u;
}

void preset_manager_open(void)
{
    preset_manager_open_category(PRESET_CAT_PATCH);
}

void preset_manager_close(void)
{
    g_active = false;
    g_last_drawn_hash = ~0u;
}

void preset_manager_invalidate(void)
{
    g_last_drawn_hash = ~0u;
}

bool preset_manager_is_active(void)
{
    return g_active;
}

preset_ui_state_t preset_manager_get_state(void)
{
    return g_ui_state;
}

preset_category_t preset_manager_get_current_category(void)
{
    return g_category;
}

int16_t preset_manager_get_current_slot(void)
{
    return g_current_slot;
}

const patch_preset_t *preset_manager_get_preset(int16_t slot)
{
    if (slot < 0 || slot >= TOTAL_PATCH_PRESETS) return NULL;
    return &g_patch_bank[slot];
}

/* Helper to get the name of preset in current category and slot */
static const char *get_current_preset_name(int16_t slot)
{
    if (g_category == PRESET_CAT_PATCH) {
        if (slot >= 0 && slot < TOTAL_PATCH_PRESETS && (g_patch_bank[slot].flags & PRESET_FLAG_USED)) {
            return g_patch_bank[slot].name;
        }
    } else if (g_category == PRESET_CAT_CHORD) {
        if (slot >= 0 && slot < TOTAL_CHORD_PRESETS && (g_chord_bank[slot].flags & PRESET_FLAG_USED)) {
            return g_chord_bank[slot].name;
        }
    } else {
        int m = get_module_index(g_category);
        if (slot >= 0 && slot < TOTAL_SNAPSHOT_PRESETS && (g_snapshot_bank[m][slot].flags & PRESET_FLAG_USED)) {
            return g_snapshot_bank[m][slot].name;
        }
    }
    return NULL;
}

/* Button handling inside preset manager */
void preset_manager_handle_buttons(uint32_t b)
{
    if (!g_active) return;

    switch (g_ui_state) {
        case UI_STATE_PRESET_BROWSE:
            if (b & (1u << BTN_OCT_DOWN)) {
                /* Recall preset into active synth memory and return to live view */
                execute_category_load(g_category, g_current_slot);
                preset_manager_close();
            } else if (b & (1u << BTN_OCT_UP)) {
                /* Transition to preset name input stage targeting current slot */
                g_target_slot = g_current_slot;
                const char *cur_name = get_current_preset_name(g_current_slot);
                if (cur_name) {
                    memcpy(g_edit_name, cur_name, PRESET_NAME_LEN);
                } else {
                    memcpy(g_edit_name, "NEW PRESET      ", PRESET_NAME_LEN);
                }
                g_edit_name[PRESET_NAME_LEN] = '\0';
                g_cursor_pos = 0;
                g_ui_state = UI_STATE_SAVE_NAME;
                g_last_drawn_hash = ~0u;
            } else if (b & (1u << BTN_SAVE)) {
                /* Enter SysEx Dump/Export-Import screen */
                preset_sysex_open_dump();
            }
            break;

        case UI_STATE_SAVE_CONFIRM:
            if (b & (1u << BTN_REC)) {
                g_ui_state = UI_STATE_CLEAR_ALL_CONFIRM;
                g_last_drawn_hash = ~0u;
            } else if (b & (1u << BTN_SAVE)) {
                preset_manager_close();
            }
            break;

        case UI_STATE_SAVE_NAME:
            if (b & (1u << BTN_REC)) {
                g_ui_state = UI_STATE_CLEAR_ALL_CONFIRM;
                g_last_drawn_hash = ~0u;
            } else if (b & (1u << BTN_OCT_UP)) {
                /* Confirm Save: commit preset with declared name into target slot */
                execute_category_save(g_category, g_target_slot, g_edit_name);
                g_current_slot = g_target_slot;
                g_ui_state = UI_STATE_PRESET_BROWSE;
                g_last_drawn_hash = ~0u;
            } else if (b & (1u << BTN_OCT_DOWN)) {
                /* Cancel without saving */
                preset_manager_close();
            } else if (b & (1u << BTN_SAVE)) {
                preset_manager_close();
            }
            break;

        case UI_STATE_CLEAR_ALL_CONFIRM:
            if (b & (1u << BTN_OCT_UP)) {
                /* Confirmed CLEAR ALL */
                for (int16_t i = 0; i < TOTAL_PATCH_PRESETS; i++) {
                    preset_init_default(&g_patch_bank[i], i == 0);
                }
                for (uint32_t s = 0; s < PATCH_SLOT_COUNT; s++) {
                    save_patch_slot(s);
                }

                for (int16_t i = 0; i < TOTAL_CHORD_PRESETS; i++) {
                    memset(&g_chord_bank[i], 0, sizeof(chord_preset_t));
                    g_chord_bank[i].flags = 0;
                }
                chord_preset_t *c0 = &g_chord_bank[0];
                c0->flags = PRESET_FLAG_USED;
                c0->version = 1;
                memcpy(c0->name, "INIT CHORDS     ", PRESET_NAME_LEN);
                c0->name[PRESET_NAME_LEN] = '\0';
                chord_mapper_factory_init(&c0->chord_map);
                c0->checksum = calculate_preset_checksum(c0, (uint32_t)sizeof(chord_preset_t));
                slot_save(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank));

                for (int m = 0; m < TOTAL_MODULES; m++) {
                    for (int s = 0; s < TOTAL_SNAPSHOT_PRESETS; s++) {
                        memset(&g_snapshot_bank[m][s], 0, sizeof(snapshot_preset_t));
                        g_snapshot_bank[m][s].flags = 0;
                    }
                }
                blob_save(0, g_snapshot_bank, (uint32_t)sizeof(g_snapshot_bank));

                g_ui_state = UI_STATE_PRESET_BROWSE;
                g_current_slot = 0;
                g_last_drawn_hash = ~0u;
                g_saved_flash_ms = fm1_ms;
                
                /* Refresh live synth if on slot 0 */
                execute_preset_load(0);
            } else if (b & (1u << BTN_OCT_DOWN) || b & (1u << BTN_SAVE)) {
                g_ui_state = UI_STATE_PRESET_BROWSE;
                g_last_drawn_hash = ~0u;
            }
            break;

        case UI_STATE_SYSEX_DUMP:
            if (b & (1u << BTN_OCT_DOWN) || b & (1u << BTN_SAVE)) {
                /* Close / cancel */
                preset_manager_close();
                g_sysex_rx_staged = false;
                g_sysex_executed = false;
            } else if (b & (1u << BTN_OCT_UP)) {
                /* Execute: export or import commit */
                if (g_sysex_mode == 0) {
                    /* EXPORT: send SysEx dump */
                    preset_sysex_do_export();
                } else {
                    /* IMPORT: commit staged data to destination */
                    if (g_sysex_rx_staged) {
                        if (g_sysex_rx_is_patch) {
                            if (g_sysex_slot < 0) {
                                /* ACTIVE: audition only, no flash write */
                                if (g_patch_recall_fn)
                                    g_patch_recall_fn(&g_sysex_staged_patch);
                            } else {
                                preset_sysex_import_patch(g_sysex_slot, &g_sysex_staged_patch);
                            }
                        } else {
                            if (g_sysex_slot < 0) {
                                if (g_chord_recall_fn)
                                    g_chord_recall_fn(&g_sysex_staged_chord);
                            } else {
                                preset_sysex_import_chord(g_sysex_slot, &g_sysex_staged_chord);
                            }
                        }
                        g_sysex_rx_staged = false;
                    }
                }
                g_sysex_executed = true;
                /* Stay on SYSEX_DUMP to show result; user closes with OCT- or SAVE */
                g_last_drawn_hash = ~0u;
            }
            break;
    }
}

/* Encoder handling inside preset manager */
void preset_manager_handle_encoders(void)
{
    if (!g_active) return;

    int16_t max_slots = get_category_max_slots(g_category);

    if (g_ui_state == UI_STATE_PRESET_BROWSE) {
        int32_t e = fm1_enc_take(ENC_PRESETS);
        if (e != 0) {
            int32_t slot = (int32_t)g_current_slot + e;
            while (slot < 0) slot += max_slots;
            g_current_slot = (int16_t)(slot % max_slots);
        }
    } else if (g_ui_state == UI_STATE_SAVE_NAME) {
        /* ENC_SELECT moves cursor horizontally across 16 character slots (0..15) */
        int32_t es = fm1_enc_take(ENC_SELECT);
        if (es != 0) {
            int32_t cpos = (int32_t)g_cursor_pos + es;
            while (cpos < 0) cpos += PRESET_NAME_LEN;
            g_cursor_pos = (uint8_t)(cpos % PRESET_NAME_LEN);
        }

        /* Dedicated Knob Control Entry for Active Slot (g_cursor_pos):
         * Knob 1: Uppercase alphabet ('A'..'Z')
         * Knob 2: Lowercase alphabet ('a'..'z')
         * Knob 3: Special characters
         * Knob 4: Numbers ('0'..'9')
         */
        int32_t ek1 = fm1_enc_take(ENC_KNOB1);
        if (ek1 != 0) {
            char cur_c = g_edit_name[g_cursor_pos];
            int idx = find_char_in_set(CHARSET_UPPER, CHARSET_UPPER_LEN, cur_c);
            int32_t new_idx = (idx >= 0) ? ((int32_t)idx + ek1) : ((ek1 > 0) ? (ek1 - 1) : 0);
            while (new_idx < 0) new_idx += (int32_t)CHARSET_UPPER_LEN;
            new_idx = new_idx % (int32_t)CHARSET_UPPER_LEN;
            g_edit_name[g_cursor_pos] = CHARSET_UPPER[new_idx];
        }

        int32_t ek2 = fm1_enc_take(ENC_KNOB2);
        if (ek2 != 0) {
            char cur_c = g_edit_name[g_cursor_pos];
            int idx = find_char_in_set(CHARSET_LOWER, CHARSET_LOWER_LEN, cur_c);
            int32_t new_idx = (idx >= 0) ? ((int32_t)idx + ek2) : ((ek2 > 0) ? (ek2 - 1) : 0);
            while (new_idx < 0) new_idx += (int32_t)CHARSET_LOWER_LEN;
            new_idx = new_idx % (int32_t)CHARSET_LOWER_LEN;
            g_edit_name[g_cursor_pos] = CHARSET_LOWER[new_idx];
        }

        int32_t ek3 = fm1_enc_take(ENC_KNOB3);
        if (ek3 != 0) {
            char cur_c = g_edit_name[g_cursor_pos];
            int idx = find_char_in_set(CHARSET_SPECIAL, CHARSET_SPECIAL_LEN, cur_c);
            int32_t new_idx = (idx >= 0) ? ((int32_t)idx + ek3) : ((ek3 > 0) ? (ek3 - 1) : 0);
            while (new_idx < 0) new_idx += (int32_t)CHARSET_SPECIAL_LEN;
            new_idx = new_idx % (int32_t)CHARSET_SPECIAL_LEN;
            g_edit_name[g_cursor_pos] = CHARSET_SPECIAL[new_idx];
        }

        int32_t ek4 = fm1_enc_take(ENC_KNOB4);
        if (ek4 != 0) {
            char cur_c = g_edit_name[g_cursor_pos];
            int idx = find_char_in_set(CHARSET_NUM, CHARSET_NUM_LEN, cur_c);
            int32_t new_idx = (idx >= 0) ? ((int32_t)idx + ek4) : ((ek4 > 0) ? (ek4 - 1) : 0);
            while (new_idx < 0) new_idx += (int32_t)CHARSET_NUM_LEN;
            new_idx = new_idx % (int32_t)CHARSET_NUM_LEN;
            g_edit_name[g_cursor_pos] = CHARSET_NUM[new_idx];
        }
    } else if (g_ui_state == UI_STATE_SYSEX_DUMP) {
        /* ENC_SELECT: jump between parameters (Slot -> Bank -> Mode -> Slot) */
        int32_t es = fm1_enc_take(ENC_SELECT);
        if (es != 0) {
            int32_t sel = (int32_t)g_sysex_param_sel + es;
            sel %= 3;
            if (sel < 0) sel += 3;
            g_sysex_param_sel = (uint8_t)sel;
            g_sysex_executed = false;
            g_last_drawn_hash = ~0u;
        }

        /* ENC_ALGORITHM: change the value of the currently selected parameter */
        int32_t ea = fm1_enc_take(ENC_ALGORITHM);
        if (ea != 0) {
            if (g_sysex_param_sel == 0) {   /* Slot */
                int16_t max_slots = sysex_slot_max();
                int16_t new_slot = g_sysex_slot + (int16_t)ea;
                if (new_slot < -1) new_slot = -1;
                if (new_slot >= max_slots) new_slot = max_slots - 1;
                g_sysex_slot = new_slot;
            } else if (g_sysex_param_sel == 1) {   /* Bank */
                g_sysex_bank = (g_sysex_bank == 0) ? 1 : 0;
                int16_t max_slots = sysex_slot_max();
                if (g_sysex_slot >= max_slots) g_sysex_slot = max_slots - 1;
            } else if (g_sysex_param_sel == 2) {   /* Mode */
                g_sysex_mode = (g_sysex_mode == 0) ? 1 : 0;
            }
            g_sysex_executed = false;
            g_last_drawn_hash = ~0u;
        }
    }
}

/* Integer to 3-digit zero-padded string */
static void format_slot_str(char *buf, int16_t slot, int16_t max_slots)
{
    if (slot < 0) slot = 0;
    if (slot >= max_slots) slot = max_slots - 1;
    uint16_t s = (uint16_t)slot;
    buf[0] = (char)('0' + (s / 100u) % 10u);
    buf[1] = (char)('0' + (s / 10u) % 10u);
    buf[2] = (char)('0' + s % 10u);
    buf[3] = '\0';
}

/* Screen Rendering */
void preset_manager_render(uint32_t blink_on)
{
    if (!g_active) return;

    int16_t max_slots = get_category_max_slots(g_category);

    /* Build state hash for selective redraw */
    uint32_t current_hash = ((uint32_t)g_category << 28) ^
                            ((uint32_t)g_ui_state << 24) ^
                            ((uint32_t)g_current_slot << 16) ^
                            ((uint32_t)g_cursor_pos << 8);

    if (g_ui_state == UI_STATE_SAVE_NAME) {
        current_hash ^= (blink_on ? 0xAA55AA55u : 0u);
        for (uint8_t i = 0; i < PRESET_NAME_LEN; i++) {
            current_hash = (current_hash * 33u) ^ (uint8_t)g_edit_name[i];
        }
    }

    if (current_hash == g_last_drawn_hash) {
        return;
    }

    bool full_redraw = (g_last_drawn_hash == ~0u) ||
                       ((g_last_drawn_hash >> 24) != ((current_hash >> 24)));

    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        if (g_ui_state == UI_STATE_SYSEX_DUMP) {
            draw_text_box(10, 12, 220, &FONT_L, "SYSEX DUMP", UI_COLOR_CYAN, 0);
        } else {
            const char *title = CATEGORY_TITLES[(int)g_category];
            draw_text_box(10, 12, 220, &FONT_L, title, UI_COLOR_CYAN, 0);
        }
    }

    /* Slot and Name strings */
    if (g_ui_state != UI_STATE_SYSEX_DUMP) {
        char slot_num[4];
        format_slot_str(slot_num, g_current_slot, max_slots);

        char name_disp[PRESET_NAME_LEN + 1];
        if (g_ui_state == UI_STATE_SAVE_NAME) {
            memcpy(name_disp, g_edit_name, PRESET_NAME_LEN);
            name_disp[PRESET_NAME_LEN] = '\0';
        } else {
            const char *cur_name = get_current_preset_name(g_current_slot);
            if (cur_name) {
                memcpy(name_disp, cur_name, PRESET_NAME_LEN);
                name_disp[PRESET_NAME_LEN] = '\0';
            } else {
                memcpy(name_disp, "<EMPTY>         ", PRESET_NAME_LEN);
                name_disp[PRESET_NAME_LEN] = '\0';
            }
        }

        /* Name Line (Y: 66) */
        char name_line[16];
        name_line[0] = 'N'; name_line[1] = 'a'; name_line[2] = 'm'; name_line[3] = 'e';
        name_line[4] = ':'; name_line[5] = ' '; name_line[6] = '\0';
        draw_text_box(10, 66, 50, &FONT_S, name_line, UI_COLOR_STATIC, 0);
        draw_text_box(60, 66, 170, &FONT_S, name_disp, UI_COLOR_CYAN, 0);

        /* Slot Line (Y: 101) */
        char slot_line[16];
        slot_line[0] = 'S'; slot_line[1] = 'l'; slot_line[2] = 'o'; slot_line[3] = 't';
        slot_line[4] = ':'; slot_line[5] = ' '; slot_line[6] = '\0';
        draw_text_box(10, 101, 50, &FONT_S, slot_line, UI_COLOR_STATIC, 0);
        draw_text_box(60, 101, 170, &FONT_S, slot_num, UI_COLOR_CYAN, 0);
    }

    /* Status / Notice Line (Y: 145) */
    if (fm1_ms - g_saved_flash_ms < 1500u) {
        draw_text_box(10, 145, 220, &FONT_S, "preset saved at destination", UI_COLOR_CYAN, 0);
    } else {
        switch (g_ui_state) {
            case UI_STATE_PRESET_BROWSE:
                draw_text_box(10, 145, 220, &FONT_S, "[OCT-] Load  [OCT+] Save", UI_COLOR_STATIC, 0);
                break;
            case UI_STATE_SAVE_CONFIRM:
                draw_text_box(10, 138, 220, &FONT_S, "Overwrite preset?", UI_COLOR_CYAN, 0);
                draw_text_box(10, 154, 220, &FONT_S, "[OCT+] Yes    [OCT-] No", UI_COLOR_STATIC, 0);
                break;
            case UI_STATE_SAVE_NAME:
                draw_text_box(10, 145, 220, &FONT_S, "K1:A-Z K2:a-z K3:sym K4:num", UI_COLOR_STATIC, 0);
                break;
            case UI_STATE_CLEAR_ALL_CONFIRM:
                draw_text_box(10, 138, 220, &FONT_S, "CLEAR ALL PRESETS?", UI_COLOR_CYAN, 0);
                draw_text_box(10, 154, 220, &FONT_S, "[OCT+] Yes    [OCT-] No", UI_COLOR_STATIC, 0);
                break;
            case UI_STATE_SYSEX_DUMP: {
                const char *mode_str = g_sysex_mode == 0 ? "EXPORT" : "IMPORT";
                const char *bank_str = g_sysex_bank == 0 ? "PATCH" : "CHORD";
                char slot_str[16];
                if (g_sysex_slot < 0)
                    memcpy(slot_str, "ACTIVE", 7);
                else
                    format_slot_str(slot_str, g_sysex_slot, sysex_slot_max());

                const char *status_str;
                if (g_sysex_executed) {
                    status_str = g_sysex_mode == 0 ? "SENT" : "APPLIED";
                } else if (g_sysex_mode == 1 && g_sysex_rx_staged) {
                    status_str = "RX: staged";
                } else if (g_sysex_mode == 1) {
                    status_str = "WAITING...";
                } else {
                    status_str = "READY TO SEND";
                }

                /* Parameter 0: Mode at Y:56 */
                {
                    uint16_t col = (g_sysex_param_sel == 0 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
                    cv_begin(220, 22, UI_COLOR_BG);
                    cv_text(0, 2, &FONT_S, "Mode:", UI_COLOR_STATIC);
                    cv_text(80, 2, &FONT_S, mode_str, col);
                    cv_blit(10, 56);
                }
                /* Parameter 1: Bank at Y:78 */
                {
                    uint16_t col = (g_sysex_param_sel == 1 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
                    cv_begin(220, 22, UI_COLOR_BG);
                    cv_text(0, 2, &FONT_S, "Bank:", UI_COLOR_STATIC);
                    cv_text(80, 2, &FONT_S, bank_str, col);
                    cv_blit(10, 78);
                }
                /* Parameter 2: Slot at Y:100 */
                {
                    uint16_t col = (g_sysex_param_sel == 2 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
                    cv_begin(220, 22, UI_COLOR_BG);
                    cv_text(0, 2, &FONT_S, "Slot:", UI_COLOR_STATIC);
                    cv_text(80, 2, &FONT_S, slot_str, col);
                    cv_blit(10, 100);
                }
                /* Parameter 3: Status at Y:122 */
                {
                    cv_begin(220, 22, UI_COLOR_BG);
                    cv_text(0, 2, &FONT_S, "Status:", UI_COLOR_STATIC);
                    cv_text(80, 2, &FONT_S, status_str, UI_COLOR_CYAN);
                    cv_blit(10, 122);
                }
                /* Footer hint at Y:144 */
                draw_text_box(10, 144, 220, &FONT_S, "OCT- [cancel]   OCT+ [OK]", UI_COLOR_STATIC, 0);
                break;
            }
        }
    }

    /* Bottom Character and Underline Area (Y: 180 to 240, H = 60) */
    if (g_ui_state != UI_STATE_SYSEX_DUMP) {
        cv_begin(240, 60, UI_COLOR_BG);

        /* 1. In SAVE_NAME state, draw 16 characters above underlines at local Y = 2 (screen Y = 182) */
        if (g_ui_state == UI_STATE_SAVE_NAME) {
            char single_char[2] = {0, 0};
            for (uint8_t i = 0; i < PRESET_NAME_LEN; i++) {
                single_char[0] = g_edit_name[i];
                bool is_active_slot = (i == g_cursor_pos);
                uint16_t c_col;
                if (is_active_slot) {
                    c_col = blink_on ? UI_COLOR_CYAN : UI_COLOR_BG;
                } else {
                    c_col = UI_COLOR_STATIC;
                }
                cv_text((int32_t)CHAR_X_16[i], 2, &FONT_S, single_char, c_col);
            }
        }

        /* 2. Draw 16 underlines at local Y = 20 (screen Y = 200) */
        for (uint8_t i = 0; i < PRESET_NAME_LEN; i++) {
            uint16_t dash_col;
            if (g_ui_state == UI_STATE_SAVE_NAME) {
                bool is_active_slot = (i == g_cursor_pos);
                dash_col = is_active_slot ? UI_COLOR_CYAN : UI_COLOR_STATIC;
            } else {
                dash_col = UI_COLOR_CYAN;
            }
            cv_line((int32_t)DASH_COORDS_16[i].x0, 20, (int32_t)DASH_COORDS_16[i].x1, 20, dash_col);
        }

        /* 3. Draw "SAVE?" prompt below the 16 character dashes at local Y = 36 (screen Y = 216) */
        cv_text(96, 36, &FONT_S, "SAVE?", UI_COLOR_CYAN);

        /* Blit bottom strip */
        cv_blit(0, 180);
    }

    g_last_drawn_hash = current_hash;
}
