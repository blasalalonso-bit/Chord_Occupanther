#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "arpeggiator.h"

#ifdef __cplusplus
extern "C" {
#endif

void arp_ui_init(arpeggiator_t *arp_inst);
void arp_ui_close(void);
void arp_ui_reset(void);
void arp_ui_invalidate(void);
void arp_ui_button_arp(void);
void arp_ui_button_play(void);
void arp_ui_run(void);
bool arp_ui_is_active(void);

#ifdef __cplusplus
}
#endif