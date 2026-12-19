/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "sequencer.h"

#ifdef __cplusplus
extern "C" {
#endif

void seq_ui_init(sequencer_t *seq_inst);
void seq_ui_close(void);
void seq_ui_reset(void);
void seq_ui_invalidate(void);
void seq_ui_button_seq(void);
void seq_ui_button_play(void);
void seq_ui_button_rec(void);
void seq_ui_step_next(void);
void seq_ui_step_prev(void);
void seq_ui_erase_current_step(void);

void seq_ui_run(void);
bool seq_ui_is_active(void);

#ifdef __cplusplus
}
#endif
