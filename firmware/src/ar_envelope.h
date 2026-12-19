#pragma once
#include <stdint.h>

#define AR_DEFAULT_ATTACK_IDX 0u
#define AR_DEFAULT_RELEASE_IDX 10u

typedef enum { AR_STATE_IDLE = 0, AR_STATE_ATTACK, AR_STATE_SUSTAIN, AR_STATE_RELEASE } ar_state_t;

typedef struct {
    ar_state_t state;
    int32_t level_q16;
    int32_t attack_inc;
    int32_t release_inc;
    uint8_t attack_idx;
    uint8_t release_idx;
    uint8_t sustain_enabled;
    uint8_t is_gate_on;
} ar_envelope_t;

void ar_envelope_init(ar_envelope_t *env);
void ar_envelope_set_attack_ms(ar_envelope_t *env, uint32_t ms);
void ar_envelope_set_release_ms(ar_envelope_t *env, uint32_t ms);
void ar_envelope_note_on(ar_envelope_t *env);
void ar_envelope_set_attack_index(ar_envelope_t *env, uint32_t idx);
void ar_envelope_set_release_index(ar_envelope_t *env, uint32_t idx);
void ar_envelope_note_off(ar_envelope_t *env);
int16_t ar_envelope_process(ar_envelope_t *env);
