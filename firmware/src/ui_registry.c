#include "ui_framework.h"
#include "ar_envelope.h"
#include "glide.h"

#include "audio_pipeline.h"
#include <stddef.h>

#define COLOUR_V1 0xFF4B4B
#define COLOUR_V2 0xFFC84B
#define COLOUR_V3 0x4B4BFF
#define COLOUR_V4 0xC84BFF

static ui_menu_page_t env_pages_reg[4];

struct voice_s { 
    volatile uint32_t inc;
    volatile int32_t gate;
    int32_t amp;
    ar_envelope_t env;
    va_osc_t osc;
    volatile int8_t note;
    volatile uint32_t pending_inc;
    volatile int32_t pending_gate;
    volatile int8_t pending_note;
    uint8_t glide_enabled;
    glide_t glide;
};

void ui_registry_init(void *voice_ptr) {
    uint32_t colours[] = {COLOUR_V1, COLOUR_V2, COLOUR_V3, COLOUR_V4};
    struct voice_s *v = (struct voice_s *)voice_ptr;

    for (int i = 0; i < 4; i++) {
        env_pages_reg[i].header = "ENV";
        env_pages_reg[i].suffix = "";
        env_pages_reg[i].colour = colours[i];

        env_pages_reg[i].slots[0] = (ui_parameter_t){"Attack", "ms", &v[i].env.attack_idx, UI_TYPE_UINT8, 0, 48, (uint8_t)i};
        env_pages_reg[i].slots[1] = (ui_parameter_t){"Release", "ms", &v[i].env.release_idx, UI_TYPE_UINT8, 0, 48, (uint8_t)i};
        env_pages_reg[i].slots[2] = (ui_parameter_t){"Sustain", "on/off", NULL, UI_TYPE_BOOL, 0, 1, (uint8_t)i};
        env_pages_reg[i].slots[3] = (ui_parameter_t){"MOD", "%", NULL, UI_TYPE_UINT8, 0, 100, (uint8_t)i};
    }
}

ui_menu_page_t *get_env_page(int i) { return &env_pages_reg[i]; }
