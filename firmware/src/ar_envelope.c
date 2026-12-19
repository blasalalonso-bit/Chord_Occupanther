#include "attack_table.h"
#include "ar_envelope.h"

#define SAMPLES_PER_MS 44
#define Q16_MAX 0x7FFF0000 

void ar_envelope_init(ar_envelope_t *env) {
    env->state = AR_STATE_IDLE;
    env->level_q16 = 0;
    env->attack_idx = AR_DEFAULT_ATTACK_IDX;
    env->release_idx = AR_DEFAULT_RELEASE_IDX;
    env->sustain_enabled = 1; // Sustain is always enabled
    env->is_gate_on = 0;
    // Safe initial values: 18ms attack (minimum allowed, hard-clamped),
    // 50ms release (valid value above 5ms minimum clamp)
    ar_envelope_set_attack_ms(env, 18);
    ar_envelope_set_release_ms(env, 50);
}

void ar_envelope_set_attack_ms(ar_envelope_t *env, uint32_t ms) {
    if (ms < 5) ms = 5;
    if (ms > 5000) ms = 5000;
    uint32_t samples = ms * SAMPLES_PER_MS;
    int32_t new_inc = (int32_t)((Q16_MAX) / samples);
    env->attack_inc = new_inc;
}

void ar_envelope_set_release_ms(ar_envelope_t *env, uint32_t ms) {
    if (ms < 5) ms = 5;
    /* Aligned with ATTACK_STEP_TABLE range up to 2000 ms (removing 800 ms cap) */
    if (ms > 2000) ms = 2000;
    uint32_t samples = ms * SAMPLES_PER_MS;
    int32_t new_inc = (int32_t)((Q16_MAX) / samples);
    env->release_inc = new_inc;
}

void ar_envelope_note_on(ar_envelope_t *env) {
    env->is_gate_on = 1;
    // Only restart attack if idle or finishing a release
    if (env->state == AR_STATE_IDLE || env->state == AR_STATE_RELEASE) {
        // Resume attack from current level rather than resetting to 0 to avoid clicks
        env->state = AR_STATE_ATTACK;
    }
}

void ar_envelope_note_off(ar_envelope_t *env) {
    env->is_gate_on = 0;
    if (env->state == AR_STATE_ATTACK || env->state == AR_STATE_SUSTAIN) {
        env->state = AR_STATE_RELEASE;
    }
}

int16_t ar_envelope_process(ar_envelope_t *env) {
    if (env->state == AR_STATE_IDLE) return 0;

    if (env->state == AR_STATE_ATTACK) {
        // Headroom-safe 64-bit addition to prevent signed 32-bit overflow on fast attacks
        int64_t next_level = (int64_t)env->level_q16 + env->attack_inc;
        if (next_level >= Q16_MAX) {
            env->level_q16 = Q16_MAX;
            env->state = AR_STATE_SUSTAIN;
        } else {
            env->level_q16 = (int32_t)next_level;
        }
    } else if (env->state == AR_STATE_SUSTAIN) {
        env->level_q16 = Q16_MAX;
    } else if (env->state == AR_STATE_RELEASE) {
        if (env->level_q16 <= env->release_inc) {
            env->level_q16 = 0;
            env->state = AR_STATE_IDLE;
        } else {
            env->level_q16 -= env->release_inc;
        }
    }
    return (int16_t)(env->level_q16 >> 16);
}

void ar_envelope_set_attack_index(ar_envelope_t *env, uint32_t idx) {
    if (idx > 48) idx = 48;
    env->attack_idx = (uint8_t)idx;
    ar_envelope_set_attack_ms(env, ATTACK_STEP_TABLE[idx]);
}

void ar_envelope_set_release_index(ar_envelope_t *env, uint32_t idx) {
    if (idx > 48) idx = 48;
    env->release_idx = (uint8_t)idx;
    ar_envelope_set_release_ms(env, ATTACK_STEP_TABLE[idx]);
}
