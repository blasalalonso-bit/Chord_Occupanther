#pragma once
#include <stdint.h>

typedef enum {
    UI_TYPE_UINT8,
    UI_TYPE_INT16,
    UI_TYPE_BOOL
} ui_type_t;

typedef struct {
    const char *label;
    const char *unit;
    void *ptr;
    ui_type_t type;
    int16_t min_val;
    int16_t max_val;
    uint8_t voice_idx; // 0-3
} ui_parameter_t;

typedef struct {
    const char *header;
    const char *suffix;
    uint32_t colour;
    ui_parameter_t slots[4];
} ui_menu_page_t;
