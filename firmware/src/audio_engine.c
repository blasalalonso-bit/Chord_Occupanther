/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther — real-time audio ISR, voice DSP chain, and arp/seq transitions. */

/* -------------------------------------------------------------
 *  Envelope‑only sample (after tilt‑EQ, before voice level)
 * ------------------------------------------------------------- */
static inline int32_t audio_voice_env_sample(
                va_osc_t *osc,
                juno_filter_t *filter,
                voice_dc_block_t *dc,
                int32_t amplitude,
                uint32_t voice_index)
{
    (void)voice_index;
    int32_t sample = va_osc_process(osc);
    if (dc)
        sample = voice_dc_process(dc, sample);
    sample = juno_filter_process_sample(filter, (int16_t)audio_q15_saturate(sample));
    sample = (int32_t)(((int64_t)sample * (int64_t)amplitude) >> 15);
    return sample;
}

/* -------------------------------------------------------------
 *  audio_add_voice – updated to split dry and FX paths
 * ------------------------------------------------------------- */
static void audio_add_voice(int32_t *frame, int32_t *fx_input,
                            uint32_t voice_index,
                            va_osc_t *osc,
                            juno_filter_t *filter,
                            voice_dc_block_t *dc,
                            int32_t amplitude)          /* Q15 envelope, passed from the main loop */
{
    /* 1️⃣ Get the envelope‑only sample (FX motor sees this, before voice level) */
    int32_t env_sample = audio_voice_env_sample(osc, filter, dc, amplitude, voice_index);

    /* 2️⃣ Dry path – apply block-cached macro level/pan + LFO 1 VCA modulation */
    int32_t eff_vca_level = smooth_macro_level[voice_index] + voice_lfos.voices[voice_index].smooth_vca_level;
    if (eff_vca_level < 0) eff_vca_level = 0;
    else if (eff_vca_level > 32767) eff_vca_level = 32767;

    int32_t dry_sample = (int32_t)(((int64_t)env_sample * (int64_t)eff_vca_level) >> 15);

    if (dry_sample) {                     /* skip silent voices */
        int32_t eff_pan_l = macro_pan_l_q15[voice_index] - voice_lfos.voices[voice_index].smooth_vca_pan;
        int32_t eff_pan_r = macro_pan_r_q15[voice_index] + voice_lfos.voices[voice_index].smooth_vca_pan;
        if (eff_pan_l < 0) eff_pan_l = 0; else if (eff_pan_l > 32767) eff_pan_l = 32767;
        if (eff_pan_r < 0) eff_pan_r = 0; else if (eff_pan_r > 32767) eff_pan_r = 32767;

        frame[0] += ((int32_t)dry_sample * eff_pan_l) >> 15;
        frame[1] += ((int32_t)dry_sample * eff_pan_r) >> 15;
    }

    /* 3️⃣ FX‑send path – use block-cached macro fx send/pan + LFO 1 FX modulation */
    if (env_sample) {                     /* also skip if completely silent */
        int32_t eff_send = macro_fx_send_q15[voice_index] + voice_lfos.voices[voice_index].smooth_fx_level;
        if (eff_send < 0) eff_send = 0;
        else if (eff_send > 32767) eff_send = 32767;

        if (eff_send > 0) {
            int32_t eff_pan_l = macro_fx_pan_l_q15[voice_index] - voice_lfos.voices[voice_index].smooth_fx_pan;
            int32_t eff_pan_r = macro_fx_pan_r_q15[voice_index] + voice_lfos.voices[voice_index].smooth_fx_pan;
            if (eff_pan_l < 0) eff_pan_l = 0; else if (eff_pan_l > 32767) eff_pan_l = 32767;
            if (eff_pan_r < 0) eff_pan_r = 0; else if (eff_pan_r > 32767) eff_pan_r = 32767;

            int32_t sent = (int32_t)(((int64_t)audio_q15_saturate(env_sample) * (int64_t)eff_send) >> 15);
            fx_input[0] += (int32_t)(((int64_t)sent * (int64_t)eff_pan_l) >> 15);
            fx_input[1] += (int32_t)(((int64_t)sent * (int64_t)eff_pan_r) >> 15);
        }
    }
}


static int16_t audio_update_voice_amplitude(uint32_t voice_index, int32_t gate_flag)
{
    ar_envelope_t *env = &voice[voice_index].env;
    int32_t level;

    if (gate_flag > 0) {
        if (env->state == AR_STATE_IDLE || env->state == AR_STATE_RELEASE)
            ar_envelope_note_on(env);
    } else {
        // UNCONDITIONAL: Always trigger note-off when gate drops to 0
        ar_envelope_note_off(env);
    }
    
    level = ar_envelope_process(env);
#if VOICE_ENV_BYPASS
    voice[voice_index].amp = voice[voice_index].velocity;
#else
    // Scale level by stored velocity rather than a zeroed gate flag
    voice[voice_index].amp = (int32_t)audio_q15_saturate((int32_t)(((int64_t)level * (int64_t)voice[voice_index].velocity) >> 15));
#endif
    return (int16_t)voice[voice_index].amp;
}

static void audio_reset_voice_dsp(uint32_t voice_index)
{
    voice[voice_index].osc.phase = 0;
    voice[voice_index].osc.sub_phase = 0;
    juno_filter_reset(&voice_juno_filter[voice_index]);
    voice_lp_reset(&voice_lp[voice_index]);
    voice_dc_reset(&voice_dc[voice_index]);
}

static uint32_t note_phase_inc(uint32_t note)
{
    return INC_C9[note % 12u] >> (10u - note / 12u);
}

static void audio_install_pending(void)
{
    uint32_t v;
    for (v = 0; v < NV; v++) {
        int8_t new_note = voice[v].pending_note;
        uint32_t new_inc = voice[v].pending_inc;
        int32_t new_gate = voice[v].pending_gate;
        uint8_t new_vel = voice[v].pending_vel;

        /* Check if new note is sounding */
        if (new_note != NOTE_NONE && new_gate > 0) {
            uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
            uint32_t start_pitch = (cur_pitch != 0u) ? cur_pitch : voice[v].last_chord_inc;
            uint8_t do_glide = glide_should_trigger(voice[v].glide_mode, set.glide_vel_thresh, new_vel);

            /* Detached + legato glide: trigger whenever a previous pitch exists
             * (cur_pitch on overlapping notes, last_chord_inc after release/idle)
             * and the voice's glide mode/velocity gate passes. */
            if (do_glide && start_pitch != 0u && start_pitch != new_inc) {
                glide_init(&voice[v].glide, start_pitch, new_inc, voice[v].env.attack_idx);
                voice[v].inc = start_pitch;
                /* Safe DSP reset only when completely silent; preserve phase/filter
                 * continuity when mid-attack, sustain, or release. */
                if (voice[v].env.level_q16 == 0)
                    audio_reset_voice_dsp(v);
            } else {
                voice[v].glide.active = 0;
                voice[v].inc = new_inc;
                /* Only reset DSP when starting from silence; preserve phase/filter
                 * continuity on non-silent transitions to prevent clicks. */
                if (voice[v].note == NOTE_NONE || voice[v].env.level_q16 == 0)
                    audio_reset_voice_dsp(v);
            }
            voice[v].last_chord_inc = new_inc;
            voice[v].note = new_note;
            voice[v].gate = new_gate;
            voice[v].velocity = new_gate;
            /* Smooth retrigger: resume the attack from the current envelope level
             * instead of slamming it to zero (which clicks on a mid-release or
             * sustaining voice). Blank voices are forced idle/silent. */
            ar_envelope_note_on(&voice[v].env);
            voice_lfo_note_on(&voice_lfos, (uint8_t)v);
        } else if (new_note != NOTE_NONE && new_gate == 0) {
            /* Fast tap released before the ISR consumed the pending note:
             * drop gate so any active release tail decays smoothly instead of
             * hard-muting amp/level to zero. */
            voice[v].gate = 0;
        } else {
            voice[v].glide.active = 0;
            voice[v].note = NOTE_NONE;
            voice[v].gate = 0;
            voice[v].velocity = 0;
            voice[v].inc = 0;
            voice[v].env.level_q16 = 0;
            voice[v].env.state = AR_STATE_IDLE;
            voice[v].amp = 0;
            audio_reset_voice_dsp(v);
        }
        voice[v].osc.phase_inc =
            (uint32_t)(((uint64_t)voice[v].inc * get_eff_global_bend()) >> 16);
    }
}

static void audio_capture_fading_voices(void)
{
    uint32_t v;
    for (v = 0; v < NV; v++) {
        voice[v].legato_takeover = 0;
#if EXPERIMENTAL_SINGLE_VOICE_HANDOFF
        /* Non-legato handoff: if outgoing voice is in AR_STATE_RELEASE or AR_STATE_IDLE
         * (not sustaining), do not allocate duplicate outgoing voice state in fading_osc.
         * Transition the voice in-place so incoming note begins attack ramp from current level_q16. */
        if (voice[v].env.state == AR_STATE_RELEASE || voice[v].env.state == AR_STATE_IDLE) {
            fading_note[v] = NOTE_NONE;
            fading_amp[v] = 0;
            fading_inc[v] = 0;
            voice[v].legato_takeover = 1; /* Skip fade_in_q15 attenuation if another voice triggered fading */
            continue;
        }
#endif
        uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
        int legato = voice[v].note != NOTE_NONE &&
                     voice[v].pending_note != NOTE_NONE && voice[v].pending_gate > 0 &&
                     cur_pitch != 0;
        if (legato) {
            voice[v].legato_takeover = 1;
            /* Legato takeover: keep the phase running and do not crossfade
             * the old voice out, so glide-off matches glide-on behaviour. */
            fading_note[v] = NOTE_NONE;
            fading_amp[v] = 0;
            fading_inc[v] = 0;
        } else {
            fading_note[v] = voice[v].note;
            fading_amp[v] = voice[v].amp;
            fading_inc[v] = voice[v].inc;
            fading_osc[v].phase = voice[v].osc.phase;
            fading_osc[v].sub_phase = voice[v].osc.sub_phase;
            fading_osc[v].phase_inc = voice[v].osc.phase_inc;
            
            fading_osc[v].type = voice[v].osc.type;
            fading_osc[v].drift = voice[v].osc.drift;
            fading_osc[v].pwm_sub = voice[v].osc.pwm_sub;
            fading_osc[v].pulse_edge = voice[v].osc.pulse_edge;
            fading_osc[v].pwm_scale_hi = voice[v].osc.pwm_scale_hi;
            fading_osc[v].pwm_scale_lo = voice[v].osc.pwm_scale_lo;
            fading_osc[v].drift_offset_q15 = voice[v].osc.drift_offset_q15;
            fading_juno_filter[v] = voice_juno_filter[v];
            fading_lp[v] = voice_lp[v];
            fading_dc[v] = voice_dc[v];
            fading_step[v] = (uint32_t)(((uint64_t)fading_inc[v] * get_eff_global_bend()) >> 16);
        }
    }
}

#define AUDIO_BLOCK_SIZE 32u
static void app_audio(int32_t *out, uint32_t n)
{
    uint32_t chunk, i, v;
    int32_t block_dry[AUDIO_BLOCK_SIZE * 2];
    int32_t block_fx[AUDIO_BLOCK_SIZE * 2];

    for (chunk = 0; chunk < n; chunk += AUDIO_BLOCK_SIZE) {
        uint32_t block_frames = (n - chunk < AUDIO_BLOCK_SIZE) ? (n - chunk) : AUDIO_BLOCK_SIZE;
        for (i = 0; i < block_frames * 2; i++) {
            block_dry[i] = 0;
            block_fx[i] = 0;
        }


        /* Sync unified clock to per-voice LFOs and tempo-synced delay */
        voice_lfo_set_clock(&voice_lfos, clock_engine.quarter_inc_per_sample, clock_engine.start_epoch);
        if (stereo_fx.delay_sync_mode) {
            uint8_t clamped = 0u;
            uint32_t min_frames = (STEREO_FX_MIN_DELAY_MS * AUDIO_SAMPLE_RATE) / 1000u;
            uint32_t target = clock_div_to_delay_frames(clock_engine.quarter_us,
                                                        stereo_fx.delay_sync_div,
                                                        min_frames,
                                                        STEREO_FX_MAX_DELAY_FRAMES,
                                                        &clamped);
            stereo_fx_set_sync_target_frames(&stereo_fx, target, clamped);
        }

        /* Advance and evaluate per-voice LFOs once per audio block */
        voice_lfo_process_block(&voice_lfos, block_frames);

        /* Process stereo FX tape flutter modulation once per audio block */
        stereo_fx_process_block(&stereo_fx, block_frames);
        /* Macro modulation evaluation for block-rate parameters */
        {
            if (!stereo_fx.delay_sync_mode && macro_is_dest_active(&macro_sys, MACRO_DEST_DELAY_TIME)) {
                int32_t eff_dly = macro_eval_effective(&macro_sys, MACRO_DEST_DELAY_TIME, g_midi_cc.cc_values, (int16_t)stereo_fx.delay_ms);
                stereo_fx_set_delay_ms(&stereo_fx, eff_dly);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_DELAY_FEEDBACK)) {
                int32_t eff_fbk = macro_eval_effective(&macro_sys, MACRO_DEST_DELAY_FEEDBACK, g_midi_cc.cc_values, (int16_t)fx_feedback_pct);
                stereo_fx_set_feedback(&stereo_fx, (uint32_t)eff_fbk * 127u / 99u);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_DELAY_FLUTTER)) {
                int32_t eff_flut = macro_eval_effective(&macro_sys, MACRO_DEST_DELAY_FLUTTER, g_midi_cc.cc_values, (int16_t)fx_flutter_amt);
                stereo_fx_set_flutter(&stereo_fx, eff_flut);
            }
                        /* LFO 1 Rate (Macro + Aftertouch) */
            {
                int32_t eff_l1r = (int32_t)lfo1_rate_hz10;
                bool l1_mod = false;
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_LFO1_RATE)) {
                    eff_l1r = macro_eval_effective(&macro_sys, MACRO_DEST_LFO1_RATE, g_midi_cc.cc_values, (int16_t)lfo1_rate_hz10);
                    l1_mod = true;
                }
                if (set.aft_depths[16] != 0) {
                    int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[16]) / 100;
                    eff_l1r += (aft_mod * 250) / 32767;
                    l1_mod = true;
                }
                if (l1_mod) {
                    if (eff_l1r < 1) eff_l1r = 1;
                    if (eff_l1r > 250) eff_l1r = 250;
                    uint32_t rate_q15 = (uint32_t)eff_l1r * 32767u / 250u;
                    uint32_t vk;
                    for (vk = 0; vk < NV; vk++) {
                        if (!(voice_lfos.voices[vk].lfo[0].trig_mode & 2u))
                            voice_lfo_set_rate(&voice_lfos, (uint8_t)vk, 0, rate_q15);
                    }
                }
            }
            /* LFO 2 Rate (Macro + Aftertouch) */
            {
                int32_t eff_l2r = (int32_t)lfo2_rate_hz10;
                bool l2_mod = false;
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_LFO2_RATE)) {
                    eff_l2r = macro_eval_effective(&macro_sys, MACRO_DEST_LFO2_RATE, g_midi_cc.cc_values, (int16_t)lfo2_rate_hz10);
                    l2_mod = true;
                }
                if (set.aft_depths[17] != 0) {
                    int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[17]) / 100;
                    eff_l2r += (aft_mod * 250) / 32767;
                    l2_mod = true;
                }
                if (l2_mod) {
                    if (eff_l2r < 1) eff_l2r = 1;
                    if (eff_l2r > 250) eff_l2r = 250;
                    uint32_t rate_q15 = (uint32_t)eff_l2r * 32767u / 250u;
                    uint32_t vk;
                    for (vk = 0; vk < NV; vk++) {
                        if (!(voice_lfos.voices[vk].lfo[1].trig_mode & 2u))
                            voice_lfo_set_rate(&voice_lfos, (uint8_t)vk, 1, rate_q15);
                    }
                }
            }
        }


        /* discrete aftertouch bus removed */
        int32_t total_bend = (int32_t)wheel_bend_bd + (int32_t)g_pitch_bend.bend_value;
        if (total_bend < -8192) total_bend = -8192;
        if (total_bend > 8191) total_bend = 8191;

        for (v = 0; v < NV; v++) {
            if (voice[v].glide.active) {
                glide_tick(&voice[v].glide);
                voice[v].inc = (uint32_t)voice[v].glide.cur_inc;
            }
            uint32_t voice_bend = 65536;
            if (set.bend_mode == 0u) {
                int8_t st_range = set.bend_depths[v];
                if (st_range != 0 && total_bend != 0) {
                    int32_t semitones_q8 = (total_bend * (int32_t)st_range) >> 5;
                    if (semitones_q8 < -3072) semitones_q8 = -3072;
                    if (semitones_q8 > 3072) semitones_q8 = 3072;
                    int32_t idx_q8 = semitones_q8 + (12 << 8);
                    int32_t integer_st = idx_q8 >> 8;
                    int32_t frac = idx_q8 & 0xFF;
                    if (integer_st >= 24) {
                        voice_bend = SEMITONE_Q16[24];
                    } else if (integer_st < 0) {
                        voice_bend = SEMITONE_Q16[0];
                    } else {
                        uint32_t s0 = SEMITONE_Q16[integer_st];
                        uint32_t s1 = SEMITONE_Q16[integer_st + 1];
                        voice_bend = s0 + (((int32_t)(s1 - s0) * frac) >> 8);
                    }
                }
            } else {
                int8_t c_range = set.bend_cents[v];
                if (c_range != 0 && total_bend != 0) {
                    int32_t semitones_q8 = (total_bend * (int32_t)c_range) / 3200;
                    if (semitones_q8 < -256) semitones_q8 = -256;
                    if (semitones_q8 > 256) semitones_q8 = 256;
                    int32_t idx_q8 = semitones_q8 + (12 << 8);
                    int32_t integer_st = idx_q8 >> 8;
                    int32_t frac = idx_q8 & 0xFF;
                    if (integer_st >= 24) {
                        voice_bend = SEMITONE_Q16[24];
                    } else if (integer_st < 0) {
                        voice_bend = SEMITONE_Q16[0];
                    } else {
                        uint32_t s0 = SEMITONE_Q16[integer_st];
                        uint32_t s1 = SEMITONE_Q16[integer_st + 1];
                        voice_bend = s0 + (((int32_t)(s1 - s0) * frac) >> 8);
                    }
                }
            }
            uint32_t step = (uint32_t)(((uint64_t)voice[v].inc * voice_bend) >> 16);
            if (voice_lfos.voices[v].mod_pitch_ratio_q15) {
                int32_t delta = (int32_t)(((int64_t)step * voice_lfos.voices[v].mod_pitch_ratio_q15) >> 15);
                int32_t eff_step = (int32_t)step + delta;
                if (eff_step < 0) eff_step = 0;
                step = (uint32_t)eff_step;
            }
            va_osc_set_phase_inc(&voice[v].osc, step);

            int32_t base_spw = (int32_t)osc_spw[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_SPW + v)) {
                base_spw = macro_eval_effective(&macro_sys, MACRO_DEST_V1_SPW + v, g_midi_cc.cc_values, (int16_t)osc_spw[v]);
            }
            if (set.aft_depths[4 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[4 + v]) / 100;
                base_spw += (aft_mod * 48) / 32767;
            }
            if (base_spw < 0) base_spw = 0;
            else if (base_spw > 48) base_spw = 48;

            int32_t eff_pwm = (base_spw * 32767) / 48 + voice_lfos.voices[v].mod_pwm_sub_q15;
            if (eff_pwm < 0) eff_pwm = 0;
            else if (eff_pwm > VA_OSC_Q15_MAX) eff_pwm = VA_OSC_Q15_MAX;
            if ((uint16_t)eff_pwm != voice[v].osc.pwm_sub) {
                va_osc_set_pwm_sub(&voice[v].osc, eff_pwm);
            }

            /* Combine UI cutoff, Macro modulation, LFO modulation, and AR envelope level modulation */
            int32_t env_cutoff_mod = (int32_t)(voice[v].env.level_q16 >> 16);  /* Q15 level 0-32767 */
            /* Get the per-voice modulation depth (from UI edit or default) */
            uint8_t mod_depth = edit_env_mod[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_FMOD + v)) {
                mod_depth = (uint8_t)macro_eval_effective(&macro_sys, MACRO_DEST_V1_FMOD + v, g_midi_cc.cc_values, (int16_t)edit_env_mod[v]);
            }
            int32_t base_cut = (int32_t)edit_cutoff[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_CUTOFF + v)) {
                base_cut = macro_eval_effective(&macro_sys, MACRO_DEST_V1_CUTOFF + v, g_midi_cc.cc_values, (int16_t)edit_cutoff[v]);
            }
            if (set.aft_depths[12 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[12 + v]) / 100;
                base_cut += (aft_mod * (JUNO_CUTOFF_STEPS - 1)) / 32767;
            }
            if (base_cut < 0) base_cut = 0;
            else if (base_cut >= JUNO_CUTOFF_STEPS) base_cut = JUNO_CUTOFF_STEPS - 1;
            /* Map envelope level to cutoff steps using configurable depth:
             * - Full level (bright) -> add up to 'mod_depth' steps
             * - No level (dark) -> add 0 steps
             * Ratio: env_level_q15 * mod_depth / 32768 */
            int32_t env_mod = (env_cutoff_mod * mod_depth) >> 15;  /* 0 to mod_depth */
            int32_t eff_cut = base_cut + env_mod + voice_lfos.voices[v].mod_cutoff_q15;
            if (eff_cut < 0) eff_cut = 0;
            else if (eff_cut >= (int32_t)JUNO_CUTOFF_STEPS) eff_cut = (int32_t)JUNO_CUTOFF_STEPS - 1;
            /* 1. Shift target 0..63 integer cutoff into Q16.16 fixed point format */
            int32_t target_q16 = eff_cut << 16;
            /* 2. Apply 1-pole IIR smoothing */
            smoothed_cutoff_idx[v] += (target_q16 - smoothed_cutoff_idx[v]) >> CUTOFF_SMOOTH_SHIFT;
            /* 3. Extract integer cutoff index for juno_filter_set_cutoff() */
            uint16_t cut_smoothed = (uint16_t)(smoothed_cutoff_idx[v] >> 16);
            juno_filter_set_cutoff(&voice_juno_filter[v], cut_smoothed);

            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_HPF + v)) {
                int32_t eff_hpf = macro_eval_effective(&macro_sys, MACRO_DEST_V1_HPF + v, g_midi_cc.cc_values, (int16_t)edit_hpf[v]);
                juno_filter_set_hpf_mode(&voice_juno_filter[v], eff_hpf);
            }
            int32_t eff_drf = (int32_t)osc_drf[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_DRIFT + v)) {
                eff_drf = macro_eval_effective(&macro_sys, MACRO_DEST_V1_DRIFT + v, g_midi_cc.cc_values, (int16_t)osc_drf[v]);
            }
            if (set.aft_depths[8 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[8 + v]) / 100;
                eff_drf += (aft_mod * 48) / 32767;
            }
            if (eff_drf < 0) eff_drf = 0;
            else if (eff_drf > 48) eff_drf = 48;
            int32_t target_drift = (int32_t)(((uint32_t)eff_drf * 32767u) / 48u);
            if ((uint16_t)target_drift != voice[v].osc.drift) {
                va_osc_set_drift(&voice[v].osc, target_drift);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_ATTACK + v)) {
                int32_t eff_att = macro_eval_effective(&macro_sys, MACRO_DEST_V1_ATTACK + v, g_midi_cc.cc_values, (int16_t)voice[v].env.attack_idx);
                ar_envelope_set_attack_ms(&voice[v].env, ATTACK_STEP_TABLE[eff_att]);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_RELEASE + v)) {
                int32_t eff_rel = macro_eval_effective(&macro_sys, MACRO_DEST_V1_RELEASE + v, g_midi_cc.cc_values, (int16_t)voice[v].env.release_idx);
                ar_envelope_set_release_ms(&voice[v].env, ATTACK_STEP_TABLE[eff_rel]);
            }
            int32_t eff_wav = (int32_t)osc_wav[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_WAVE + v)) {
                eff_wav = macro_eval_effective(&macro_sys, MACRO_DEST_V1_WAVE + v, g_midi_cc.cc_values, (int16_t)osc_wav[v]);
            }
            if (set.aft_depths[0 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[0 + v]) / 100;
                eff_wav += (aft_mod * 48) / 32767;
            }
            if (eff_wav < 0) eff_wav = 0;
            else if (eff_wav > 48) eff_wav = 48;
            int32_t target_type = (int32_t)(((uint32_t)eff_wav * 32767u) / 48u);
            if ((uint16_t)target_type != voice[v].osc.type) {
                va_osc_set_type(&voice[v].osc, target_type);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO1_DST + v)) {
                int32_t eff_dst = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO1_DST + v, g_midi_cc.cc_values, (int16_t)lfo1_dst[v]);
                voice_lfo1_set_dest(&voice_lfos, (uint8_t)v, (uint8_t)eff_dst);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO1_LVL + v)) {
                int32_t eff_lvl = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO1_LVL + v, g_midi_cc.cc_values, (int16_t)lfo1_lvl[v]);
                voice_lfo1_set_level_depth(&voice_lfos, (uint8_t)v, (eff_lvl * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO1_PAN + v)) {
                int32_t eff_pan = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO1_PAN + v, g_midi_cc.cc_values, (int16_t)lfo1_pan[v]);
                voice_lfo1_set_pan_depth(&voice_lfos, (uint8_t)v, (eff_pan * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO2_TUN + v)) {
                int32_t eff_tun = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO2_TUN + v, g_midi_cc.cc_values, (int16_t)lfo2_tun[v]);
                voice_lfo2_set_tune_depth(&voice_lfos, (uint8_t)v, (eff_tun * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO2_PWM + v)) {
                int32_t eff_pwm = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO2_PWM + v, g_midi_cc.cc_values, (int16_t)lfo2_pwm[v]);
                voice_lfo2_set_sub_pwm_depth(&voice_lfos, (uint8_t)v, (eff_pwm * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO2_CUT + v)) {
                int32_t eff_cut = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO2_CUT + v, g_midi_cc.cc_values, (int16_t)lfo2_cut[v]);
                voice_lfo2_set_cutoff_depth(&voice_lfos, (uint8_t)v, (eff_cut * 32767) / 48);
            }
            va_osc_update_drift(&voice[v].osc);

            /* ---- Cache macro-modulated parameters once per block per voice ----
             * Replaces per-sample macro_eval_effective() calls in audio_add_voice().
             * Level is smoothed to suppress zipper noise on CC sweeps.
             * Pan changes at block rate (~1.38 kHz) are already imperceptible. */
            {
                /* Level: voice_mixer level or macro-evaluated level */
                int32_t base_lvl = (int32_t)voice_mixer.level_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LEVEL + v)) {
                    int32_t eff_lvl_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LEVEL + v, g_midi_cc.cc_values, (int16_t)edit_lvl[v]);
                    base_lvl = (eff_lvl_step * 32767) / 48;
                }
                macro_level_q15[v] = base_lvl;
                smooth_macro_level[v] += (base_lvl - smooth_macro_level[v]) >> MACRO_SMOOTH_SHIFT;

                /* Pan: voice_mixer pan or macro-evaluated pan */
                int32_t base_pan_l = (int32_t)voice_mixer.left_q15[v];
                int32_t base_pan_r = (int32_t)voice_mixer.right_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_PAN + v)) {
                    int32_t eff_pan_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_PAN + v, g_midi_cc.cc_values, (int16_t)edit_pan[v]);
                    base_pan_l = ((48 - eff_pan_step) * 32767) / 48;
                    base_pan_r = (eff_pan_step * 32767) / 48;
                }
                macro_pan_l_q15[v] = base_pan_l;
                macro_pan_r_q15[v] = base_pan_r;

                /* FX Send: stereo_fx send or macro-evaluated send */
                int32_t base_send = (int32_t)stereo_fx.send_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_FX_SEND + v)) {
                    int32_t eff_snd_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_FX_SEND + v, g_midi_cc.cc_values, (int16_t)fx_send_lvl[v]);
                    base_send = fx_send_step_to_q15(eff_snd_step);
                }
                macro_fx_send_q15[v] = base_send;

                /* FX Pan: stereo_fx pan or macro-evaluated pan */
                int32_t base_fpan_l = (int32_t)stereo_fx.pan_left_q15[v];
                int32_t base_fpan_r = (int32_t)stereo_fx.pan_right_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_FX_PAN + v)) {
                    int32_t eff_fpan_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_FX_PAN + v, g_midi_cc.cc_values, (int16_t)fx_send_pan[v]);
                    base_fpan_l = ((48 - eff_fpan_step) * 32767) / 48;
                    base_fpan_r = (eff_fpan_step * 32767) / 48;
                }
                macro_fx_pan_l_q15[v] = base_fpan_l;
                macro_fx_pan_r_q15[v] = base_fpan_r;
            }
        }

        if (!fading_chord && audio_generation != chord_generation) {
            uint32_t active = 0;
            audio_generation = chord_generation;
            for (v = 0; v < NV; v++)
                if (voice[v].note != NOTE_NONE && voice[v].amp > 0)
                    active = 1;
            if (active) {
                audio_capture_fading_voices();
                audio_install_pending();
#if EXPERIMENTAL_SINGLE_VOICE_HANDOFF
                /* If all voices were handled via non-legato handoff or legato takeover,
                 * no voice needs crossfading: keep fading_chord = 0 to avoid 8-voice render. */
                uint32_t need_fade = 0;
                for (v = 0; v < NV; v++) {
                    if (fading_note[v] != NOTE_NONE && fading_amp[v] > 0)
                        need_fade = 1;
                }
                if (need_fade) {
                    fade_out_q15 = AUDIO_Q15_MAX;
                    fade_in_q15 = 0;
                    fading_chord = 1;
                } else {
                    fading_chord = 0;
                }
#else
                fade_out_q15 = AUDIO_Q15_MAX;
                fade_in_q15 = 0;
                fading_chord = 1;
#endif
            } else {
                audio_install_pending();
            }
        }

        if (fading_chord) {
            for (v = 0; v < NV; v++) {
                if (fading_note[v] != NOTE_NONE && fading_amp[v] > 0 && voice_mixer.level_q15[v]) {
                    int32_t amp = audio_q15_mul((int16_t)fading_amp[v], (int16_t)fade_out_q15);
                    fading_step[v] = (uint32_t)(((uint64_t)fading_inc[v] * get_eff_global_bend()) >> 16);
                    va_osc_set_phase_inc(&fading_osc[v], fading_step[v]);
                    va_osc_update_drift(&fading_osc[v]);
                    for (i = 0; i < block_frames; i++) {
                        audio_add_voice(&block_dry[2u * i], &block_fx[2u * i], v, &fading_osc[v], &fading_juno_filter[v], &fading_dc[v], amp);
                    }
                }
                if (voice[v].note != NOTE_NONE) {
                    int32_t gate = voice[v].gate;
                    if (!gate) voice[v].glide.active = 0;
                    for (i = 0; i < block_frames; i++) {
                        int16_t current_amp = audio_update_voice_amplitude(v, gate);
                        if (voice[v].env.state == AR_STATE_IDLE && !gate) {
                            voice[v].note = NOTE_NONE;
                            voice[v].glide.active = 0;
                            break;
                        }
                        if (!current_amp || !voice_mixer.level_q15[v]) continue;
                        int32_t amp = (voice[v].glide.active || voice[v].legato_takeover) ? (int32_t)current_amp : audio_q15_mul(current_amp, (int16_t)fade_in_q15);
                        audio_add_voice(&block_dry[2u * i], &block_fx[2u * i], v, &voice[v].osc, &voice_juno_filter[v], &voice_dc[v], amp);
                    }
                }
            }
            if (fade_out_q15 <= 25u * block_frames) {
                fade_out_q15 = 0;
                fade_in_q15 = AUDIO_Q15_MAX;
                fading_chord = 0;
            } else {
                fade_out_q15 -= 25u * block_frames;
                if (fade_in_q15 < AUDIO_Q15_MAX - 25u * block_frames)
                    fade_in_q15 += 25u * block_frames;
                else
                    fade_in_q15 = AUDIO_Q15_MAX;
            }
        } else {
            for (v = 0; v < NV; v++) {
                if (voice[v].note == NOTE_NONE) continue;
                int32_t gate = voice[v].gate;
                if (!gate) voice[v].glide.active = 0;
                for (i = 0; i < block_frames; i++) {
                    int16_t current_amp = audio_update_voice_amplitude(v, gate);
                    if (voice[v].env.state == AR_STATE_IDLE && !gate) {
                        voice[v].note = NOTE_NONE;
                        voice[v].glide.active = 0;
                        break;
                    }
                    if (!current_amp || !voice_mixer.level_q15[v]) continue;
                    audio_add_voice(&block_dry[2u * i], &block_fx[2u * i], v, &voice[v].osc, &voice_juno_filter[v], &voice_dc[v], current_amp);
                }
            }
        }

        for (i = 0; i < block_frames; i++) {
            int32_t fx_in[2] = {block_fx[2u * i], block_fx[2u * i + 1]};
            int32_t wet_left, wet_right;
            stereo_fx_process(&stereo_fx, fx_in, &wet_left, &wet_right);
            int32_t dry_l = audio_q15_saturate(block_dry[2u * i] >> 3);
            int32_t dry_r = audio_q15_saturate(block_dry[2u * i + 1] >> 3);
            if (!fx_bypassed && stereo_fx.chorus.mode != JUNO_CHORUS_OFF) {
                juno_chorus_process_sample(&stereo_fx.chorus, dry_l, dry_r, &dry_l, &dry_r);
            }
            int32_t wet_gain = fx_bypassed ? 0 : stereo_fx.wet_q15;
            int32_t out_l = dry_l + (((wet_left * wet_gain) >> 15) >> 3);
            int32_t out_r = dry_r + (((wet_right * wet_gain) >> 15) >> 3);
            out[(chunk + i) * 2] = audio_q15_soft_clip(out_l);
            out[(chunk + i) * 2 + 1] = audio_q15_soft_clip(out_r);
        }
    }
}
/* ---- note assignment and arpeggiator events (main loop) */
static uint32_t last_note = 255, arp_velocity = 100;

static void queue_voice_transition(const int8_t notes[CHORD_VOICE_COUNT], uint32_t vel)
{
    uint32_t v;
    uint8_t v_midi = (vel > 127u) ? 127u : (uint8_t)vel;
    for (v = 0; v < NV; v++) {
        voice[v].pending_note = notes[v];
        voice[v].pending_inc = notes[v] == NOTE_NONE ? 0u : note_phase_inc((uint8_t)notes[v]);
        voice[v].pending_vel = v_midi;
        voice[v].pending_gate = notes[v] == NOTE_NONE ? 0 : (int32_t)(vel * 90u);
    }
    chord_generation++;
}

static void arp_apply_event(const arp_event_t *event)
{
    if (event->release_voice >= 0 && event->release_voice < (int8_t)NV) {
        uint32_t rv = (uint8_t)event->release_voice;
        voice[rv].gate = 0;
        voice[rv].glide.active = 0;
    }
    if (event->gate && event->voice >= 0 && event->voice < (int8_t)NV) {
        uint32_t v = (uint8_t)event->voice;
        uint32_t new_inc = note_phase_inc((uint8_t)event->note);
        uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
        uint32_t start_pitch = (cur_pitch != 0u) ? cur_pitch : voice[v].last_chord_inc;
        uint8_t v_midi = (arp_velocity > 127u) ? 127u : (uint8_t)arp_velocity;
        uint8_t do_glide = glide_should_trigger(voice[v].glide_mode, set.glide_vel_thresh, v_midi);

        if (do_glide && start_pitch != 0u && start_pitch != new_inc) {
            glide_init(&voice[v].glide, start_pitch, new_inc, voice[v].env.attack_idx);
            voice[v].inc = start_pitch;
            if (voice[v].env.level_q16 == 0)
                audio_reset_voice_dsp(v);
        } else {
            voice[v].glide.active = 0;
            voice[v].inc = new_inc;
            if (voice[v].note == NOTE_NONE)
                audio_reset_voice_dsp(v);
        }
        voice[v].note = event->note;
        voice[v].last_chord_inc = new_inc;
        voice[v].gate = (int32_t)(arp_velocity * 90u);
        voice[v].velocity = voice[v].gate;
        voice_lfo_note_on(&voice_lfos, (uint8_t)v);
        voice[v].osc.phase_inc =
            (uint32_t)(((uint64_t)voice[v].inc * get_eff_global_bend()) >> 16);
    }
}

static void arp_apply_events(void)
{
    arp_event_t event;
    if (held_arp_event_valid && !fading_chord && audio_generation == chord_generation) {
        arp_apply_event(&held_arp_event);
        held_arp_event_valid = 0;
    }
    while (arp_take_event(&arpeggiator, &event)) {
        if (fading_chord || audio_generation != chord_generation) {
            held_arp_event = event;
            held_arp_event_valid = 1;
        } else {
            arp_apply_event(&event);
        }
    }
}

static void play(uint32_t note, uint32_t vel)
{
    int8_t notes[CHORD_VOICE_COUNT];
    int8_t silent[CHORD_VOICE_COUNT] = {NOTE_NONE, NOTE_NONE, NOTE_NONE, NOTE_NONE};

    if (note > 127u || !vel)
        return;
    held_arp_event_valid = 0;
    current_trigger = note;
    if (note >= CHORD_TRIGGER_FIRST && note <= CHORD_TRIGGER_LAST)
        mapper_input_note = note;
    last_note = note;
    arp_velocity = vel;
    chord_mapper_get(&chord_mapper, note, notes);
    if (arpeggiator.mode != ARP_OFF) {
        queue_voice_transition(silent, vel);
        arp_trigger(&arpeggiator, note, notes);
    } else {
        queue_voice_transition(notes, vel);
    }
}

static void stop(uint32_t note)
{
    uint32_t v;
    if (note != current_trigger)
        return;
    if (arpeggiator.mode != ARP_OFF)
        arp_release(&arpeggiator, note);
    if (fading_chord || audio_generation != chord_generation) {
        for (v = 0; v < NV; v++)
            voice[v].pending_gate = 0;
    }
    for (v = 0; v < NV; v++)
        voice[v].gate = 0;
    arp_apply_events();
    current_trigger = 255u;
}

static void seq_apply_events(void)
{
    seq_event_t event;
    while (seq_take_event(&sequencer, &event)) {
        if (event.gate && event.note != NOTE_NONE) {
            play((uint32_t)event.note, event.vel ? event.vel : 100u);
        } else {
            stop(current_trigger);
        }
    }
}

static int quiet(void)                          /* nothing sounds, not even a release */
{
    uint32_t v;
    if (audio_generation != chord_generation || fading_chord)
        return 0;
    for (v = 0; v < NV; v++)
        if (voice[v].gate || voice[v].amp) return 0;
    return 1;
}

