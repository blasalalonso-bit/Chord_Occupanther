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

/* One flash slot holds 16 patch presets (16 x 348 B = 5568 B <= SLOT_MAX 16372 B).
 * All 64 patches occupy flash slots 0..3; 32 chord presets occupy flash slot 4
 * (32 x 176 B = 5632 B <= SLOT_MAX 16372 B), freeing slots 5..7 for future expansion. */
#define PRESETS_PER_SLOT  16u
#define PATCH_SLOT_COUNT  (TOTAL_PATCH_PRESETS / PRESETS_PER_SLOT)
#define PATCH_SLOT_OF(preset) ((uint32_t)(preset) / PRESETS_PER_SLOT)
#define CHORD_FLASH_SLOT  4u

#define DIRTY_BIT_CHORD   (1u << 4)
#define DIRTY_BIT_SNAP    (1u << 5)

_Static_assert(sizeof(chord_mapper_t) == 148u, "chord_mapper_t must be 148 B (37 x 4)");
_Static_assert(sizeof(patch_preset_t) == 348u, "patch_preset_t must be 348 B");
_Static_assert(sizeof(chord_preset_t) == 176u, "chord_preset_t must be 176 B");
_Static_assert(sizeof(snapshot_preset_t) == 56u, "snapshot_preset_t must be 56 B");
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
static patch_preset_t g_patch_bank[TOTAL_PATCH_PRESETS] __attribute__((aligned(4)));
static chord_preset_t g_chord_bank[TOTAL_CHORD_PRESETS] __attribute__((aligned(4)));
/* Snapshots: 6 modules x 8 slots */
static snapshot_preset_t g_snapshot_bank[TOTAL_MODULES][TOTAL_SNAPSHOT_PRESETS] __attribute__((aligned(4)));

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
static uint8_t g_sysex_bank = 0;      /* 0=PATCH, 1=CHORD, 2..7=EDIT/FX/OSC/ENV/LFO/GLOBAL */
static int16_t g_sysex_slot = -1;     /* -1=ACTIVE, 0..N-1=slot index */
static uint8_t g_sysex_param_sel = 0; /* 0=Mode, 1=Bank, 2=Slot (focused param) */
static bool g_sysex_rx_staged = false;
static uint8_t g_sysex_rx_bank = 0;   /* 0=PATCH, 1=CHORD, 2..7=snapshot bank */
static bool g_sysex_executed = false;   /* true after BTN_OCT_UP execution, shown in status */
static bool g_sysex_exec_failed = false;
static uint8_t g_sysex_dirty_flash_mask = 0; /* bits 0..3: patch slots, bit 4: chord slot 4, bit 5: blob 0 */
static patch_preset_t g_sysex_staged_patch;
static chord_preset_t g_sysex_staged_chord;
static snapshot_preset_t g_sysex_staged_snap;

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
static sysex_silence_fn_t g_sysex_silence_fn = NULL;
static sysex_toast_fn_t g_sysex_toast_fn = NULL;
static sysex_midi_ch_fn_t g_sysex_midi_ch_fn = NULL;

/* Knob-specific Character Sets */
static void preset_init_default(patch_preset_t *preset, bool mark_used);
static bool validate_patch_preset(const patch_preset_t *p);
static bool validate_chord_map_notes(const chord_mapper_t *cm);
static bool validate_chord_preset(const chord_preset_t *c);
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
    int rc = slot_save(slot, &g_patch_bank[slot * PRESETS_PER_SLOT],
                       (uint32_t)(PRESETS_PER_SLOT * sizeof(patch_preset_t)));
    if (rc == 0) g_sysex_dirty_flash_mask &= (uint8_t)~(1u << slot);
    return rc;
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
        } else if (!validate_chord_map_notes(&p->chord_map)) {
            chord_mapper_factory_init(&p->chord_map);
        }
        p->checksum = calculate_preset_checksum(p, (uint32_t)sizeof(chord_preset_t));

        if (slot_save(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank)) != 0)
            return;
        g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_CHORD;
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
        g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_SNAP;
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
        if (!validate_chord_preset(p)) return false;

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

/* --- Sysex import/export & bidirectional bank management --- */

static void sanitize_preset_name(char name[PRESET_NAME_LEN + 1])
{
    for (uint32_t i = 0; i < PRESET_NAME_LEN; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c == 0u) {
            for (; i < PRESET_NAME_LEN; i++) name[i] = ' ';
            break;
        }
        if (c < 32u || c > 126u) name[i] = ' ';
    }
    name[PRESET_NAME_LEN] = '\0';
}

static bool validate_chord_map_notes(const chord_mapper_t *cm)
{
    for (uint32_t t = 0; t < CHORD_TRIGGER_COUNT; t++) {
        for (uint32_t v = 0; v < CHORD_VOICE_COUNT; v++) {
            int8_t n = cm->voice_notes[t][v];
            if (n != NOTE_NONE && (n < 21 || n > 108)) return false;
        }
    }
    return true;
}

static bool validate_chord_preset(const chord_preset_t *c)
{
    if (!(c->flags & PRESET_FLAG_USED)) return false;
    if (c->version != PRESET_SCHEMA_VERSION) return false;
    if (c->checksum != calculate_preset_checksum(c, (uint32_t)sizeof(chord_preset_t))) return false;
    if (c->name[PRESET_NAME_LEN] != '\0') return false;
    if (!validate_chord_map_notes(&c->chord_map)) return false;
    return true;
}

static bool validate_snapshot_preset(const snapshot_preset_t *s, uint8_t expected_mod)
{
    if (!(s->flags & PRESET_FLAG_USED)) return false;
    if (s->module_id != (uint8_t)(PRESET_CAT_EDIT + expected_mod)) return false;
    if (s->checksum != calculate_preset_checksum(s, (uint32_t)sizeof(snapshot_preset_t))) return false;
    if (s->name[PRESET_NAME_LEN] != '\0') return false;
    return true;
}

static void chord_preset_init_default(chord_preset_t *c, bool mark_used)
{
    memset(c, 0, sizeof(*c));
    memcpy(c->name, "INIT CHORDS     ", PRESET_NAME_LEN);
    c->name[PRESET_NAME_LEN] = '\0';
    c->version = PRESET_SCHEMA_VERSION;
    c->flags = mark_used ? PRESET_FLAG_USED : 0u;
    chord_mapper_factory_init(&c->chord_map);
    c->checksum = calculate_preset_checksum(c, (uint32_t)sizeof(chord_preset_t));
}

void preset_sysex_notify_activity(const char *status_msg, bool trigger_toast, bool is_err)
{
    if (status_msg) {
        uint32_t i = 0;
        while (status_msg[i] != '\0' && i < sizeof(g_sysex_rx_status) - 1u) {
            g_sysex_rx_status[i] = status_msg[i];
            i++;
        }
        g_sysex_rx_status[i] = '\0';
    }
    g_sysex_activity_seq++;
    g_last_drawn_hash = ~0u;
    if (trigger_toast && g_sysex_toast_fn && g_ui_state != UI_STATE_SYSEX_DUMP && status_msg) {
        g_sysex_toast_fn(status_msg, is_err ? 1u : 0u);
    }
}

uint8_t preset_sysex_get_midi_ch(void)
{
    return g_sysex_midi_ch_fn ? g_sysex_midi_ch_fn() : 0u;
}

uint8_t preset_sysex_get_dirty_mask(void)
{
    return g_sysex_dirty_flash_mask;
}

/* Directory pages (16 entries x 17 B = 272 B):
 *   pages 0..3: patches 0..63
 *   pages 4..5: chords  0..31
 *   pages 6..8: snapshots (6 modules x 8 slots = 48 entries, linear m*8 + s)
 */
void preset_sysex_get_dir_page(uint8_t page, uint8_t out_entries[16 * 17])
{
    memset(out_entries, 0, 16u * 17u);
    for (uint32_t i = 0; i < 16u; i++) {
        uint8_t *dst = &out_entries[i * 17u];
        if (page < 4u) {
            uint32_t idx = (uint32_t)page * 16u + i;
            if (idx < TOTAL_PATCH_PRESETS) {
                dst[0] = g_patch_bank[idx].flags & PRESET_FLAG_USED;
                if (dst[0]) memcpy(dst + 1, g_patch_bank[idx].name, PRESET_NAME_LEN);
            }
        } else if (page < 6u) {
            uint32_t idx = (uint32_t)(page - 4u) * 16u + i;
            if (idx < TOTAL_CHORD_PRESETS) {
                dst[0] = g_chord_bank[idx].flags & PRESET_FLAG_USED;
                if (dst[0]) memcpy(dst + 1, g_chord_bank[idx].name, PRESET_NAME_LEN);
            }
        } else if (page < 9u) {
            uint32_t lin = (uint32_t)(page - 6u) * 16u + i;
            uint32_t mod = lin / TOTAL_SNAPSHOT_PRESETS;
            uint32_t slt = lin % TOTAL_SNAPSHOT_PRESETS;
            if (mod < TOTAL_MODULES) {
                dst[0] = g_snapshot_bank[mod][slt].flags & PRESET_FLAG_USED;
                if (dst[0]) memcpy(dst + 1, g_snapshot_bank[mod][slt].name, PRESET_NAME_LEN);
            }
        }
    }
}

/* Export: copy a preset from the bank into the caller's buffer */
bool preset_sysex_export_patch(int16_t slot, patch_preset_t *out_patch)
{
    if (slot < 0 || slot >= TOTAL_PATCH_PRESETS || !out_patch) return false;
    if (!(g_patch_bank[slot].flags & PRESET_FLAG_USED)) return false;
    if (g_patch_bank[slot].checksum != calculate_preset_checksum(&g_patch_bank[slot], (uint32_t)sizeof(patch_preset_t))) return false;
    memcpy(out_patch, &g_patch_bank[slot], sizeof(patch_preset_t));
    return true;
}

/* Import: store a received patch into the bank slot and persist to flash */
void preset_sysex_import_patch(int16_t slot, const patch_preset_t *in_patch)
{
    if (slot < 0 || slot >= TOTAL_PATCH_PRESETS || !in_patch) return;
    memcpy(&g_patch_bank[slot], in_patch, sizeof(patch_preset_t));
    sanitize_preset_name(g_patch_bank[slot].name);
    g_patch_bank[slot].version = PRESET_SCHEMA_VERSION;
    g_patch_bank[slot].flags = PRESET_FLAG_USED;
    g_patch_bank[slot].checksum = calculate_preset_checksum(&g_patch_bank[slot], (uint32_t)sizeof(patch_preset_t));
    save_patch_slot(PATCH_SLOT_OF(slot));
    g_saved_flash_ms = fm1_ms;
    g_last_drawn_hash = ~0u;
}

/* Export: copy a chord preset from the bank into the caller's buffer */
bool preset_sysex_export_chord(int16_t slot, chord_preset_t *out_chord)
{
    if (slot < 0 || slot >= TOTAL_CHORD_PRESETS || !out_chord) return false;
    if (!(g_chord_bank[slot].flags & PRESET_FLAG_USED)) return false;
    if (g_chord_bank[slot].checksum != calculate_preset_checksum(&g_chord_bank[slot], (uint32_t)sizeof(chord_preset_t))) return false;
    memcpy(out_chord, &g_chord_bank[slot], sizeof(chord_preset_t));
    return true;
}

/* Import: store a received chord preset into the bank slot and persist to flash */
void preset_sysex_import_chord(int16_t slot, const chord_preset_t *in_chord)
{
    if (slot < 0 || slot >= TOTAL_CHORD_PRESETS || !in_chord) return;
    memcpy(&g_chord_bank[slot], in_chord, sizeof(chord_preset_t));
    sanitize_preset_name(g_chord_bank[slot].name);
    g_chord_bank[slot].version = PRESET_SCHEMA_VERSION;
    g_chord_bank[slot].flags = PRESET_FLAG_USED;
    g_chord_bank[slot].checksum = calculate_preset_checksum(&g_chord_bank[slot], (uint32_t)sizeof(chord_preset_t));
    if (slot_save(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank)) != 0) return;
    g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_CHORD;
    g_saved_flash_ms = fm1_ms;
    g_last_drawn_hash = ~0u;
}

bool preset_sysex_export_snapshot(uint8_t mod, int16_t slot, snapshot_preset_t *out_snap)
{
    if (mod >= TOTAL_MODULES || slot < 0 || slot >= TOTAL_SNAPSHOT_PRESETS || !out_snap) return false;
    if (!(g_snapshot_bank[mod][slot].flags & PRESET_FLAG_USED)) return false;
    if (g_snapshot_bank[mod][slot].checksum != calculate_preset_checksum(&g_snapshot_bank[mod][slot], (uint32_t)sizeof(snapshot_preset_t))) return false;
    memcpy(out_snap, &g_snapshot_bank[mod][slot], sizeof(snapshot_preset_t));
    return true;
}

static void preset_sysex_import_snapshot(uint8_t mod, int16_t slot, const snapshot_preset_t *in_snap)
{
    if (mod >= TOTAL_MODULES || slot < 0 || slot >= TOTAL_SNAPSHOT_PRESETS || !in_snap) return;
    memcpy(&g_snapshot_bank[mod][slot], in_snap, sizeof(snapshot_preset_t));
    sanitize_preset_name(g_snapshot_bank[mod][slot].name);
    g_snapshot_bank[mod][slot].module_id = (uint8_t)(PRESET_CAT_EDIT + mod);
    g_snapshot_bank[mod][slot].flags = PRESET_FLAG_USED;
    g_snapshot_bank[mod][slot].checksum = calculate_preset_checksum(&g_snapshot_bank[mod][slot], (uint32_t)sizeof(snapshot_preset_t));
    if (blob_save(0, g_snapshot_bank, (uint32_t)sizeof(g_snapshot_bank)) != 0) return;
    g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_SNAP;
    g_saved_flash_ms = fm1_ms;
    g_last_drawn_hash = ~0u;
}

/* RAM-only staging / live audition handlers for bidirectional WebMIDI sync */
uint8_t preset_sysex_put_patch_ram(int16_t slot, const patch_preset_t *in_patch)
{
    if (!in_patch) return SYSEX_ERR_BAD_LEN;
    if (in_patch->version != PRESET_SCHEMA_VERSION) return SYSEX_ERR_BAD_SCHEMA;
    if (in_patch->checksum != calculate_preset_checksum(in_patch, (uint32_t)sizeof(patch_preset_t)))
        return SYSEX_ERR_BAD_CHECKSUM;
    if (!validate_patch_preset(in_patch)) return SYSEX_ERR_BAD_SCHEMA;

    patch_preset_t clean;
    memcpy(&clean, in_patch, sizeof(clean));
    sanitize_preset_name(clean.name);
    clean.flags = PRESET_FLAG_USED;
    clean.checksum = calculate_preset_checksum(&clean, (uint32_t)sizeof(clean));

    if (slot < 0) {
        if (g_patch_recall_fn) g_patch_recall_fn(&clean);
        preset_sysex_notify_activity("WEBAPP: AUDITION", false, false);
        return SYSEX_OK;
    }
    if (slot >= TOTAL_PATCH_PRESETS) return SYSEX_ERR_BAD_SLOT;
    memcpy(&g_patch_bank[slot], &clean, sizeof(clean));
    g_sysex_dirty_flash_mask |= (uint8_t)(1u << PATCH_SLOT_OF(slot));
    preset_sysex_notify_activity("WEBAPP: PATCH STAGED", false, false);
    return SYSEX_OK;
}

uint8_t preset_sysex_put_chord_ram(int16_t slot, const chord_preset_t *in_chord)
{
    if (!in_chord) return SYSEX_ERR_BAD_LEN;
    if (in_chord->version != PRESET_SCHEMA_VERSION) return SYSEX_ERR_BAD_SCHEMA;
    if (in_chord->checksum != calculate_preset_checksum(in_chord, (uint32_t)sizeof(chord_preset_t)))
        return SYSEX_ERR_BAD_CHECKSUM;
    if (!validate_chord_preset(in_chord)) return SYSEX_ERR_BAD_SCHEMA;

    chord_preset_t clean;
    memcpy(&clean, in_chord, sizeof(clean));
    sanitize_preset_name(clean.name);
    clean.flags = PRESET_FLAG_USED;
    clean.checksum = calculate_preset_checksum(&clean, (uint32_t)sizeof(clean));

    if (slot < 0) {
        if (g_chord_recall_fn) g_chord_recall_fn(&clean);
        preset_sysex_notify_activity("WEBAPP: AUDITION", false, false);
        return SYSEX_OK;
    }
    if (slot >= TOTAL_CHORD_PRESETS) return SYSEX_ERR_BAD_SLOT;
    memcpy(&g_chord_bank[slot], &clean, sizeof(clean));
    g_sysex_dirty_flash_mask |= (uint8_t)DIRTY_BIT_CHORD;
    preset_sysex_notify_activity("WEBAPP: CHORD STAGED", false, false);
    return SYSEX_OK;
}

uint8_t preset_sysex_put_snapshot_ram(uint8_t mod, int16_t slot, bool audition, const snapshot_preset_t *in_snap)
{
    if (!in_snap) return SYSEX_ERR_BAD_LEN;
    if (mod >= TOTAL_MODULES) return SYSEX_ERR_BAD_SLOT;
    if (in_snap->checksum != calculate_preset_checksum(in_snap, (uint32_t)sizeof(snapshot_preset_t)))
        return SYSEX_ERR_BAD_CHECKSUM;
    if (!validate_snapshot_preset(in_snap, mod)) return SYSEX_ERR_BAD_SCHEMA;

    snapshot_preset_t clean;
    memcpy(&clean, in_snap, sizeof(clean));
    sanitize_preset_name(clean.name);
    clean.module_id = (uint8_t)(PRESET_CAT_EDIT + mod);
    clean.flags = PRESET_FLAG_USED;
    clean.checksum = calculate_preset_checksum(&clean, (uint32_t)sizeof(clean));

    if (audition) {
        if (g_snapshot_recall_fn) g_snapshot_recall_fn((preset_category_t)(PRESET_CAT_EDIT + mod), &clean);
        preset_sysex_notify_activity("WEBAPP: AUDITION", false, false);
        return SYSEX_OK;
    }
    if (slot < 0 || slot >= TOTAL_SNAPSHOT_PRESETS) return SYSEX_ERR_BAD_SLOT;
    memcpy(&g_snapshot_bank[mod][slot], &clean, sizeof(clean));
    g_sysex_dirty_flash_mask |= (uint8_t)DIRTY_BIT_SNAP;
    preset_sysex_notify_activity("WEBAPP: SNAP STAGED", false, false);
    return SYSEX_OK;
}

uint8_t preset_sysex_delete_ram(uint8_t bank, uint8_t slot)
{
    if (bank == 0u) { /* PATCH */
        if (slot >= TOTAL_PATCH_PRESETS) return SYSEX_ERR_BAD_SLOT;
        preset_init_default(&g_patch_bank[slot], slot == 0u);
        g_sysex_dirty_flash_mask |= (uint8_t)(1u << PATCH_SLOT_OF(slot));
    } else if (bank == 1u) { /* CHORD */
        if (slot >= TOTAL_CHORD_PRESETS) return SYSEX_ERR_BAD_SLOT;
        chord_preset_init_default(&g_chord_bank[slot], slot == 0u);
        g_sysex_dirty_flash_mask |= (uint8_t)DIRTY_BIT_CHORD;
    } else if (bank == 2u) { /* SNAPSHOT (slot = mod*8 + s) */
        uint8_t mod = slot >> 3;
        uint8_t s = slot & 7u;
        if (mod >= TOTAL_MODULES) return SYSEX_ERR_BAD_SLOT;
        memset(&g_snapshot_bank[mod][s], 0, sizeof(snapshot_preset_t));
        g_sysex_dirty_flash_mask |= (uint8_t)DIRTY_BIT_SNAP;
    } else {
        return SYSEX_ERR_BAD_SLOT;
    }
    preset_sysex_notify_activity("WEBAPP: SLOT CLEARED", false, false);
    return SYSEX_OK;
}

uint8_t preset_sysex_commit_flash(uint8_t mask, uint8_t *committed_out)
{
    uint8_t todo = (mask == 0x7Fu) ? g_sysex_dirty_flash_mask : (uint8_t)(mask & 0x3Fu);
    uint8_t committed = 0u;
    bool any_fail = false;

    if (todo == 0u) {
        if (committed_out) *committed_out = 0u;
        preset_sysex_notify_activity("NOTHING TO SAVE", false, false);
        return SYSEX_OK;
    }

    if (g_sysex_silence_fn) g_sysex_silence_fn();

    for (uint32_t s = 0; s < PATCH_SLOT_COUNT; s++) {
        if (todo & (1u << s)) {
            if (save_patch_slot(s) == 0) committed |= (uint8_t)(1u << s);
            else any_fail = true;
        }
    }
    if (todo & DIRTY_BIT_CHORD) {
        if (slot_save(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank)) == 0) {
            g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_CHORD;
            committed |= (uint8_t)DIRTY_BIT_CHORD;
        } else {
            any_fail = true;
        }
    }
    if (todo & DIRTY_BIT_SNAP) {
        if (blob_save(0, g_snapshot_bank, (uint32_t)sizeof(g_snapshot_bank)) == 0) {
            g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_SNAP;
            committed |= (uint8_t)DIRTY_BIT_SNAP;
        } else {
            any_fail = true;
        }
    }

    if (committed_out) *committed_out = committed;
    g_saved_flash_ms = fm1_ms;
    g_last_drawn_hash = ~0u;

    if (any_fail) {
        preset_sysex_notify_activity("FLASH SAVE ERR", true, true);
        return SYSEX_ERR_FLASH_FAIL;
    }
    preset_sysex_notify_activity("FLASH SAVED!", true, false);
    return SYSEX_OK;
}

/* --- SysEx Dump UI helpers --- */

static int16_t sysex_slot_max(void)
{
    if (g_sysex_bank == 0u) return TOTAL_PATCH_PRESETS;
    if (g_sysex_bank == 1u) return TOTAL_CHORD_PRESETS;
    return TOTAL_SNAPSHOT_PRESETS;
}

/* Capture the live synth state into a patch preset for ACTIVE export */
bool preset_sysex_capture_active_patch_pub(patch_preset_t *out)
{
    if (!out || !g_patch_capture_fn) return false;
    memset(out, 0, sizeof(*out));
    memcpy(out->name, "ACTIVE PATCH    ", PRESET_NAME_LEN);
    out->name[PRESET_NAME_LEN] = '\0';
    out->version = PRESET_SCHEMA_VERSION;
    out->flags = PRESET_FLAG_USED;
    g_patch_capture_fn(out);
    out->checksum = calculate_preset_checksum(out, (uint32_t)sizeof(*out));
    return true;
}

bool preset_sysex_capture_active_chord_pub(chord_preset_t *out)
{
    if (!out || !g_chord_capture_fn) return false;
    memset(out, 0, sizeof(*out));
    memcpy(out->name, "ACTIVE CHORD    ", PRESET_NAME_LEN);
    out->name[PRESET_NAME_LEN] = '\0';
    out->version = PRESET_SCHEMA_VERSION;
    out->flags = PRESET_FLAG_USED;
    g_chord_capture_fn(out);
    out->checksum = calculate_preset_checksum(out, (uint32_t)sizeof(*out));
    return true;
}

bool preset_sysex_capture_active_snapshot_pub(uint8_t mod, snapshot_preset_t *out)
{
    if (!out || !g_snapshot_capture_fn || mod >= TOTAL_MODULES) return false;
    memset(out, 0, sizeof(*out));
    memcpy(out->name, "ACTIVE SNAPSHOT ", PRESET_NAME_LEN);
    out->name[PRESET_NAME_LEN] = '\0';
    out->module_id = (uint8_t)(PRESET_CAT_EDIT + mod);
    out->flags = PRESET_FLAG_USED;
    g_snapshot_capture_fn((preset_category_t)(PRESET_CAT_EDIT + mod), out);
    out->checksum = calculate_preset_checksum(out, (uint32_t)sizeof(*out));
    return true;
}

/* Open the SysEx Dump screen in EXPORT mode */
void preset_sysex_open_dump(void)
{
    lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
    g_active = true;
    g_ui_state = UI_STATE_SYSEX_DUMP;
    g_sysex_mode = 0;   /* EXPORT */
    g_sysex_bank = 0;   /* PATCH */
    g_sysex_slot = -1;  /* ACTIVE */
    g_sysex_param_sel = 0;
    g_sysex_rx_staged = false;
    g_sysex_executed = false;
    g_sysex_exec_failed = false;
    g_last_drawn_hash = ~0u;
}

/* Stage a received SysEx preset (bank_type: 0=PATCH, 1=CHORD, 2..7=snapshots) and switch to IMPORT mode */
void preset_sysex_stage_received(uint8_t bank_type, const void *preset_data)
{
    if (!preset_data || bank_type > 7u) return;
    g_sysex_rx_staged = true;
    g_sysex_rx_bank = bank_type;
    g_sysex_bank = bank_type;
    if (g_sysex_slot >= sysex_slot_max()) g_sysex_slot = sysex_slot_max() - 1;
    g_sysex_mode = 1;   /* IMPORT */
    g_ui_state = UI_STATE_SYSEX_DUMP;
    g_active = true;
    g_sysex_param_sel = 2; /* Focus Slot so user picks destination quickly */
    g_sysex_executed = false;
    g_sysex_exec_failed = false;
    g_last_drawn_hash = ~0u;

    if (bank_type == 0u)
        memcpy(&g_sysex_staged_patch, preset_data, sizeof(patch_preset_t));
    else if (bank_type == 1u)
        memcpy(&g_sysex_staged_chord, preset_data, sizeof(chord_preset_t));
    else
        memcpy(&g_sysex_staged_snap, preset_data, sizeof(snapshot_preset_t));
}

/* Execute an export: stream the selected bank+slot as SysEx */
static bool preset_sysex_do_export(void)
{
    bool ok = false;
    if (g_sysex_bank == 0u) {
        if (g_sysex_slot < 0) {
            patch_preset_t active;
            if (!preset_sysex_capture_active_patch_pub(&active)) return false;
            ok = sysex_trigger_export_buffer(CMD_DUMP_PATCH, SYSEX_SLOT_ACTIVE, (const uint8_t *)&active, sizeof(active));
        } else {
            ok = sysex_trigger_export(CMD_DUMP_PATCH, g_sysex_slot);
        }
    } else if (g_sysex_bank == 1u) {
        if (g_sysex_slot < 0) {
            chord_preset_t active;
            if (!preset_sysex_capture_active_chord_pub(&active)) return false;
            ok = sysex_trigger_export_buffer(CMD_DUMP_CHORD, SYSEX_SLOT_ACTIVE, (const uint8_t *)&active, sizeof(active));
        } else {
            ok = sysex_trigger_export(CMD_DUMP_CHORD, g_sysex_slot);
        }
    } else {
        uint8_t mod = (uint8_t)(g_sysex_bank - 2u);
        if (g_sysex_slot < 0) {
            snapshot_preset_t active;
            if (!preset_sysex_capture_active_snapshot_pub(mod, &active)) return false;
            ok = sysex_trigger_export_buffer(CMD_DUMP_SNAP, (uint8_t)(0x40u | mod), (const uint8_t *)&active, sizeof(active));
        } else {
            int16_t packed_slot = (int16_t)(((uint16_t)mod << 3) | ((uint16_t)g_sysex_slot & 7u));
            ok = sysex_trigger_export(CMD_DUMP_SNAP, packed_slot);
        }
    }
    return ok;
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
    preset->synth_parameters[28] = 20; /* STEREO_FX_MIN_DELAY_MS */
    preset->synth_parameters[29] = 0;
    preset->synth_parameters[30] = (int16_t)(((uint16_t)48 & 0x3Fu) | ((((uint16_t)48 & 0x3Fu)) << 8));
    preset->synth_parameters[31] = (int16_t)(((uint16_t)48 & 0x3Fu) | ((((uint16_t)48 & 0x3Fu)) << 8));
    preset->synth_parameters[32] = 0; /* FX send V1/V2 + bypass=0 */
    preset->synth_parameters[33] = 0; /* FX send V3/V4 */
    preset->synth_parameters[34] = (int16_t)(1u | (1u << 4)); /* LFO1=Tri, LFO2=Tri, free run */
    preset->synth_parameters[35] = (int16_t)(20u | (40u << 8)); /* LFO1=2.0Hz, LFO2=4.0Hz */
    preset->synth_parameters[36] = 0; /* LFO1/2 delay=0 */
    preset->synth_parameters[37] = (int16_t)(((uint16_t)1 & 0x1Fu) | (((uint16_t)0 & 0x07u) << 13));

    preset->checksum = calculate_preset_checksum(preset, (uint32_t)sizeof(patch_preset_t));
}

static bool validate_patch_preset(const patch_preset_t *p)
{
    if (!(p->flags & PRESET_FLAG_USED)) return false;
    if (p->version != PRESET_SCHEMA_VERSION) return false;
    if (p->checksum != calculate_preset_checksum(p, (uint32_t)sizeof(patch_preset_t))) return false;
    if (p->name[PRESET_NAME_LEN] != '\0') return false;
    if (!validate_chord_map_notes(&p->chord_map)) return false;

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
    g_sysex_dirty_flash_mask = 0u;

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
            chord_preset_init_default(&g_chord_bank[i], i == 0);
        }
    } else {
        int chord0_valid = 0;
        for (int16_t i = 0; i < TOTAL_CHORD_PRESETS; i++) {
            if (validate_chord_preset(&g_chord_bank[i])) {
                if (i == 0) chord0_valid = 1;
                continue;
            }
            chord_preset_init_default(&g_chord_bank[i], false);
        }
        if (!chord0_valid) {
            chord_preset_init_default(&g_chord_bank[0], true);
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
                    if (!validate_snapshot_preset(&g_snapshot_bank[m][s], (uint8_t)m)) {
                        memset(&g_snapshot_bank[m][s], 0, sizeof(snapshot_preset_t));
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

void preset_manager_register_sysex_hooks(sysex_silence_fn_t silence_fn,
                                         sysex_toast_fn_t toast_fn,
                                         sysex_midi_ch_fn_t midi_ch_fn)
{
    g_sysex_silence_fn = silence_fn;
    g_sysex_toast_fn = toast_fn;
    g_sysex_midi_ch_fn = midi_ch_fn;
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
                    chord_preset_init_default(&g_chord_bank[i], i == 0);
                }
                if (slot_save(CHORD_FLASH_SLOT, g_chord_bank, (uint32_t)sizeof(g_chord_bank)) == 0) {
                    g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_CHORD;
                }

                for (int m = 0; m < TOTAL_MODULES; m++) {
                    for (int s = 0; s < TOTAL_SNAPSHOT_PRESETS; s++) {
                        memset(&g_snapshot_bank[m][s], 0, sizeof(snapshot_preset_t));
                        g_snapshot_bank[m][s].flags = 0;
                    }
                }
                if (blob_save(0, g_snapshot_bank, (uint32_t)sizeof(g_snapshot_bank)) == 0) {
                    g_sysex_dirty_flash_mask &= (uint8_t)~DIRTY_BIT_SNAP;
                }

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
                g_sysex_exec_failed = false;
            } else if (b & (1u << BTN_OCT_UP)) {
                /* Execute: export or import commit */
                g_sysex_exec_failed = false;
                if (g_sysex_mode == 0u) {
                    bool ok = preset_sysex_do_export();
                    g_sysex_executed = true;
                    g_sysex_exec_failed = !ok;
                    preset_sysex_notify_activity(ok ? "SENT OK" : "USB TIMEOUT", false, !ok);
                } else if (g_sysex_rx_staged) {
                    if (g_sysex_rx_bank == 0u) {
                        if (g_sysex_slot < 0) {
                            if (g_patch_recall_fn) g_patch_recall_fn(&g_sysex_staged_patch);
                        } else {
                            preset_sysex_import_patch(g_sysex_slot, &g_sysex_staged_patch);
                        }
                    } else if (g_sysex_rx_bank == 1u) {
                        if (g_sysex_slot < 0) {
                            if (g_chord_recall_fn) g_chord_recall_fn(&g_sysex_staged_chord);
                        } else {
                            preset_sysex_import_chord(g_sysex_slot, &g_sysex_staged_chord);
                        }
                    } else {
                        uint8_t mod = (uint8_t)(g_sysex_rx_bank - 2u);
                        if (g_sysex_slot < 0) {
                            if (g_snapshot_recall_fn)
                                g_snapshot_recall_fn((preset_category_t)(PRESET_CAT_EDIT + mod), &g_sysex_staged_snap);
                        } else {
                            preset_sysex_import_snapshot(mod, g_sysex_slot, &g_sysex_staged_snap);
                        }
                    }
                    g_sysex_rx_staged = false;
                    g_sysex_executed = true;
                    preset_sysex_notify_activity("APPLIED", false, false);
                }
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
        /* ENC_SELECT: jump between parameters (0=Mode, 1=Bank, 2=Slot) */
        int32_t es = fm1_enc_take(ENC_SELECT);
        if (es != 0) {
            int32_t sel = (int32_t)g_sysex_param_sel + es;
            sel %= 3;
            if (sel < 0) sel += 3;
            g_sysex_param_sel = (uint8_t)sel;
            g_sysex_executed = false;
            g_sysex_exec_failed = false;
            g_last_drawn_hash = ~0u;
        }

        /* ENC_ALGORITHM: change the value of the currently selected parameter */
        int32_t ea = fm1_enc_take(ENC_ALGORITHM);
        if (ea != 0) {
            if (g_sysex_param_sel == 0u) {        /* Mode */
                g_sysex_mode = (g_sysex_mode == 0u) ? 1u : 0u;
            } else if (g_sysex_param_sel == 1u) { /* Bank (0..7) */
                int32_t nb = (int32_t)g_sysex_bank + ea;
                nb %= 8;
                if (nb < 0) nb += 8;
                g_sysex_bank = (uint8_t)nb;
                int16_t max_slots = sysex_slot_max();
                if (g_sysex_slot >= max_slots) g_sysex_slot = max_slots - 1;
            } else if (g_sysex_param_sel == 2u) { /* Slot */
                int16_t max_slots = sysex_slot_max();
                int32_t new_slot = (int32_t)g_sysex_slot + ea;
                if (new_slot < -1) new_slot = -1;
                if (new_slot >= max_slots) new_slot = max_slots - 1;
                g_sysex_slot = (int16_t)new_slot;
            }
            g_sysex_executed = false;
            g_sysex_exec_failed = false;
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

static const char *get_sysex_target_name(void)
{
    if (g_sysex_mode == 1u && g_sysex_rx_staged) {
        if (g_sysex_rx_bank == 0u) return g_sysex_staged_patch.name;
        if (g_sysex_rx_bank == 1u) return g_sysex_staged_chord.name;
        return g_sysex_staged_snap.name;
    }
    if (g_sysex_slot < 0) return "<LIVE STATE>";
    if (g_sysex_bank == 0u) {
        if (g_sysex_slot < TOTAL_PATCH_PRESETS && (g_patch_bank[g_sysex_slot].flags & PRESET_FLAG_USED))
            return g_patch_bank[g_sysex_slot].name;
    } else if (g_sysex_bank == 1u) {
        if (g_sysex_slot < TOTAL_CHORD_PRESETS && (g_chord_bank[g_sysex_slot].flags & PRESET_FLAG_USED))
            return g_chord_bank[g_sysex_slot].name;
    } else {
        uint8_t mod = (uint8_t)(g_sysex_bank - 2u);
        if (mod < TOTAL_MODULES && g_sysex_slot < TOTAL_SNAPSHOT_PRESETS &&
            (g_snapshot_bank[mod][g_sysex_slot].flags & PRESET_FLAG_USED))
            return g_snapshot_bank[mod][g_sysex_slot].name;
    }
    return "<EMPTY>";
}

/* Screen Rendering */
void preset_manager_render(uint32_t blink_on)
{
    static const char *const SYSEX_BANK_NAMES[8] = {
        "PATCH", "CHORD", "EDIT", "FX", "OSC", "ENV", "LFO", "GLOBAL"
    };
    if (!g_active) return;

    int16_t max_slots = get_category_max_slots(g_category);
    uint8_t usb_ok = sysex_usb_connected();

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
    } else if (g_ui_state == UI_STATE_SYSEX_DUMP) {
        current_hash ^= ((uint32_t)g_sysex_mode << 20) ^
                        ((uint32_t)g_sysex_bank << 12) ^
                        ((uint32_t)(uint16_t)(g_sysex_slot + 1) << 4) ^
                        ((uint32_t)g_sysex_param_sel << 1) ^
                        (g_sysex_rx_staged ? 0x00100000u : 0u) ^
                        (g_sysex_executed ? 0x00200000u : 0u) ^
                        (g_sysex_exec_failed ? 0x00400000u : 0u) ^
                        ((uint32_t)g_sysex_dirty_flash_mask << 2) ^
                        (usb_ok ? 0x00800000u : 0u) ^
                        (g_sysex_activity_seq * 2654435761u) ^
                        (blink_on ? 0x55AA55AAu : 0u);
    }

    if (current_hash == g_last_drawn_hash) {
        return;
    }

    bool full_redraw = (g_last_drawn_hash == ~0u) ||
                       ((g_last_drawn_hash >> 24) != ((current_hash >> 24)));

    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        if (g_ui_state == UI_STATE_SYSEX_DUMP) {
            draw_text_box(10, 8, 155, &FONT_L, "SYSEX/USB", UI_COLOR_CYAN, 0);
        } else {
            const char *title = CATEGORY_TITLES[(int)g_category];
            draw_text_box(10, 12, 220, &FONT_L, title, UI_COLOR_CYAN, 0);
        }
    }

    if (g_ui_state == UI_STATE_SYSEX_DUMP) {
        /* USB Link Badge top-right */
        {
            cv_begin(64, 18, UI_COLOR_BG);
            cv_text(0, 1, &FONT_S, usb_ok ? "USB OK" : "NO USB", usb_ok ? 0x07E0u : UI_COLOR_DIM);
            cv_blit(168, 14);
        }

        const char *mode_str = (g_sysex_mode == 0u) ? "EXPORT" : "IMPORT";
        const char *bank_str = SYSEX_BANK_NAMES[g_sysex_bank & 7u];
        char slot_str[16];
        if (g_sysex_slot < 0)
            memcpy(slot_str, "ACTIVE", 7);
        else
            format_slot_str(slot_str, g_sysex_slot, sysex_slot_max());

        const char *target_name = get_sysex_target_name();
        const char *status_str = g_sysex_rx_status;
        uint16_t status_col = g_sysex_exec_failed ? UI_COLOR_RED : UI_COLOR_CYAN;
        if (!g_sysex_executed && g_sysex_activity_seq == 0u) {
            if (g_sysex_mode == 1u && g_sysex_rx_staged) status_str = "RX: STAGED";
            else if (g_sysex_mode == 1u) status_str = "WAITING...";
            else status_str = "READY TO SEND";
        } else if (g_sysex_executed && g_sysex_mode == 0u) {
            status_str = g_sysex_exec_failed ? "USB TIMEOUT" : "SENT OK";
        }

        /* Row 0: Mode at Y:48 */
        {
            uint16_t col = (g_sysex_param_sel == 0u && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
            cv_begin(220, 20, UI_COLOR_BG);
            cv_text(0, 2, &FONT_S, "Mode:", UI_COLOR_STATIC);
            cv_text(68, 2, &FONT_S, mode_str, col);
            cv_blit(10, 48);
        }
        /* Row 1: Bank at Y:70 */
        {
            uint16_t col = (g_sysex_param_sel == 1u && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
            cv_begin(220, 20, UI_COLOR_BG);
            cv_text(0, 2, &FONT_S, "Bank:", UI_COLOR_STATIC);
            cv_text(68, 2, &FONT_S, bank_str, col);
            cv_blit(10, 70);
        }
        /* Row 2: Slot at Y:92 */
        {
            uint16_t col = (g_sysex_param_sel == 2u && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
            cv_begin(220, 20, UI_COLOR_BG);
            cv_text(0, 2, &FONT_S, "Slot:", UI_COLOR_STATIC);
            cv_text(68, 2, &FONT_S, slot_str, col);
            cv_blit(10, 92);
        }
        /* Target preset name preview at Y:114 */
        {
            cv_begin(220, 20, UI_COLOR_BG);
            cv_text(0, 2, &FONT_S, target_name, (g_sysex_slot < 0) ? UI_COLOR_DIM : UI_COLOR_STATIC);
            cv_blit(10, 114);
        }
        /* Horizontal divider at Y:138 */
        {
            cv_begin(220, 2, UI_COLOR_BG);
            cv_line(0, 0, 219, 0, UI_COLOR_DIM);
            cv_blit(10, 138);
        }
        /* Live Status at Y:146 */
        {
            cv_begin(220, 20, UI_COLOR_BG);
            cv_text(0, 2, &FONT_S, "St:", UI_COLOR_STATIC);
            cv_text(34, 2, &FONT_S, status_str, status_col);
            cv_blit(10, 146);
        }
        /* Dirty staged indicator at Y:168 */
        {
            cv_begin(220, 20, UI_COLOR_BG);
            if (g_sysex_dirty_flash_mask != 0u) {
                cv_text(0, 2, &FONT_S, "RAM STAGED - SYNCING", 0xFFE0u);
            }
            cv_blit(10, 168);
        }
        /* Footer control hints */
        draw_text_box(10, 198, 220, &FONT_S, "SEL:Row   ALG:Val", UI_COLOR_DIM, 0);
        draw_text_box(10, 216, 220, &FONT_S, "OCT-:Exit  OCT+:Go", UI_COLOR_STATIC, 0);

        g_last_drawn_hash = current_hash;
        return;
    }

    /* Slot and Name strings */
    {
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
            case UI_STATE_SYSEX_DUMP:
                break;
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
