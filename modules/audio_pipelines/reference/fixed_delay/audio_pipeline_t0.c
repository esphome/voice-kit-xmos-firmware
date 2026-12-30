// Copyright 2022-2023 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

/* STD headers */
#include <string.h>
#include <stdint.h>
#include <xcore/hwtimer.h>

/* FreeRTOS headers */
#include "FreeRTOS.h"
#include "task.h"
#include "timers.h"
#include "queue.h"
#include "stream_buffer.h"

/* Library headers */
#include "generic_pipeline.h"
#include "aec.h"
#include "agc.h"
#include "ic.h"
#include "ns.h"
#include "vnr_features_api.h"
#include "vnr_inference_api.h"

/* App headers */
#include "app_conf.h"
#include "audio_pipeline.h"
#include "audio_pipeline_dsp.h"

/* configuration servicer */
#include "configuration_servicer.h"

#if appconfAUDIO_PIPELINE_FRAME_ADVANCE != 240
#error This pipeline is only configured for 240 frame advance
#endif

#define VNR_AGC_THRESHOLD (0.5)

#if ON_TILE(0)
static ic_stage_ctx_t DWORD_ALIGNED ic_stage_state = {};
static vnr_pred_stage_ctx_t DWORD_ALIGNED vnr_pred_stage_state = {};
static ns_stage_ctx_t DWORD_ALIGNED ns_stage_state = {};
static agc_stage_ctx_t DWORD_ALIGNED agc_stage_state = {};

static void *audio_pipeline_input_i(void *input_app_data)
{
    frame_data_t *frame_data;

    frame_data = pvPortMalloc(sizeof(frame_data_t));
    memset(frame_data, 0x00, sizeof(frame_data_t));

    size_t bytes_received = 0;
    bytes_received = rtos_intertile_rx_len(
            intertile_ctx,
            appconfAUDIOPIPELINE_PORT,
            portMAX_DELAY);

    xassert(bytes_received == sizeof(frame_data_t));

    rtos_intertile_rx_data(
            intertile_ctx,
            frame_data,
            bytes_received);

    return frame_data;
}

static int audio_pipeline_output_i(frame_data_t *frame_data,
                                   void *output_app_data)
{
    return audio_pipeline_output(output_app_data,
                               (int32_t **)frame_data->samples,
                               6,
                               appconfAUDIO_PIPELINE_FRAME_ADVANCE);
}

static void stage_vnr_and_ic(frame_data_t *frame_data)
{
#if appconfAUDIO_PIPELINE_SKIP_IC_AND_VAD
#else
    int32_t DWORD_ALIGNED ic_output[appconfAUDIO_PIPELINE_FRAME_ADVANCE];
    // tile 0 pipeline, frame_data->samples[0] is mic0(Modified during call) and frame_data->samples[1] is mic1
    // The performance of this filter has been optimised for a 71mm mic separation distance.
    // int32_t samples[2][appconfAUDIO_PIPELINE_FRAME_ADVANCE];
    ic_filter(&ic_stage_state.state,
              frame_data->samples[0],
              frame_data->samples[1],
              ic_output);

    /* The IC keeps the smoothed VNR of its input for its own adaption */
    float_s32_t input_vnr_pred;
    ic_calc_vnr_pred(&ic_stage_state.state, &input_vnr_pred);

    /* The AGC and the VNR command of the host use the smoothed VNR of the IC
     * output. ic_filter() left the spectrum of the output in Error_bfp. */
    bfp_s32_t feature_patch;
    int32_t feature_patch_data[VNR_PATCH_WIDTH * VNR_MEL_FILTERS];
    float_s32_t ie_output;
    vnr_extract_features(&vnr_pred_stage_state.feature_state, &feature_patch, feature_patch_data, &ic_stage_state.state.Error_bfp[0]);
    vnr_inference(&ie_output, &feature_patch);
    vnr_pred_stage_state.output_vnr_pred = float_s32_ema(vnr_pred_stage_state.output_vnr_pred, ie_output, ic_stage_state.state.vnr_pred_state.pred_alpha_q30);
    configuration_push_vnr_value((int)(float_s32_to_f32(vnr_pred_stage_state.output_vnr_pred) * 100));

    float_s32_t agc_vnr_threshold = f32_to_float_s32(VNR_AGC_THRESHOLD);
    frame_data->vnr_pred_flag = float_s32_gt(vnr_pred_stage_state.output_vnr_pred, agc_vnr_threshold);
    frame_data->vnr_pred = vnr_pred_stage_state.output_vnr_pred;

    ic_adapt(&ic_stage_state.state);

    if (frame_data->mic_cleaner_active) {
        /* The two microphone canceller of tile 1 replaces the IC output */
        memcpy(ic_output, frame_data->aec_reference_audio_samples[1], sizeof(ic_output));
    }

    /* Intentionally ignoring comms ch from here on out */
    memcpy(frame_data->samples[0], ic_output, appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));
    memcpy(frame_data->aec_reference_audio_samples[0], ic_output, appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));   // Store the interference cancelled audio in the first reference channel
#endif
}

static void stage_ns(frame_data_t *frame_data)
{
#if appconfAUDIO_PIPELINE_SKIP_NS
#else
    int32_t DWORD_ALIGNED ns_output[appconfAUDIO_PIPELINE_FRAME_ADVANCE];
    configASSERT(NS_FRAME_ADVANCE == appconfAUDIO_PIPELINE_FRAME_ADVANCE);
    ns_process_frame(
                &ns_stage_state.state,
                ns_output,
                frame_data->samples[0]);
    memcpy(frame_data->samples[0], ns_output, appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));
    memcpy(frame_data->aec_reference_audio_samples[1], ns_output, appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));   // Store NS audio in the second reference channel
#endif
}

/* AGC hold (see audio_pipeline_set_agc_mode()).
 *
 * lib_agc's ASR profile adapts on any frame that is voice or would clip, and on no
 * other frame. So a loud sound, or the VPE's own speech coming back through the
 * echo canceller, cuts the gain within a few frames, and in quiet nothing brings it
 * back: the AGC channel can sit ~35 dB down for hours. In hold mode the AGC doesn't
 * adapt while the speaker plays (plus a short tail for the room's echo), nor on a
 * frame that would clip but isn't voice. A limiter takes those frames instead: it
 * cuts at once to keep the frame under full scale and comes back up by
 * AGC_LIMITER_RELEASE per frame, and the AGC doesn't adapt until it is back at 1. */
#ifndef appconfAGC_HOLD_DEFAULT
#define appconfAGC_HOLD_DEFAULT (1)
#endif
/* Reference energy (sum of squares over a frame, Q1.31 samples) above which the
 * speaker counts as playing: RMS -70 dBFS. */
#define AGC_FAR_ENERGY_MIN (240.0f * 1e-7f)
/* Frames the speaker still counts as playing after the reference goes quiet */
#define AGC_FAR_HANGOVER_FRAMES (20)
/* +0.5 dB per 15 ms frame */
#define AGC_LIMITER_RELEASE (1.0592537f)

static volatile uint8_t agc_hold_mode = appconfAGC_HOLD_DEFAULT;
static float agc_limiter = 1.0f;
static int agc_far_frames = 0;
static volatile float agc_gain_now = 0.0f;
static volatile uint32_t agc_held_frames = 0;
static volatile int agc_reset_requested = 0;

/* Host settings (see audio_pipeline_set_agc_min_gain(), audio_pipeline_set_agc_adapt()
 * and audio_pipeline_set_agc_gain()). Written by the device control task, read by
 * stage_agc(). */
static volatile float agc_min_gain = 0.0f;
static volatile uint8_t agc_adapt = 1;
static volatile float agc_gain_request = 0.0f;
static volatile int agc_gain_requested = 0;

/* Loss control (see audio_pipeline_set_agc_loss_control()). Written by the device
 * control task, read by stage_agc(). */
static volatile uint8_t agc_loss_control = 0;

/* Turns the loss control on with the loss control values of AGC_PROFILE_XCV_COMMS,
 * lib_voice's tuned set. The gain adaption keeps the ASR profile.
 *
 * The loss control state starts as agc_init() sets it. The ASR profile has an
 * lc_gain_silence of 0, so its loss control gain is 0, and the ramp of that gain
 * can't leave 0. */
static void agc_loss_control_start(agc_state_t *agc)
{
    const agc_config_t comms = AGC_PROFILE_XCV_COMMS;
    agc_config_t cfg = agc->config;
    cfg.lc_enabled = 1;
    cfg.lc_n_frame_far = comms.lc_n_frame_far;
    cfg.lc_n_frame_near = comms.lc_n_frame_near;
    cfg.lc_corr_threshold = comms.lc_corr_threshold;
    cfg.lc_bg_power_gamma = comms.lc_bg_power_gamma;
    cfg.lc_gamma_inc = comms.lc_gamma_inc;
    cfg.lc_gamma_dec = comms.lc_gamma_dec;
    cfg.lc_far_delta = comms.lc_far_delta;
    cfg.lc_near_delta = comms.lc_near_delta;
    cfg.lc_near_delta_far_active = comms.lc_near_delta_far_active;
    cfg.lc_gain_max = comms.lc_gain_max;
    cfg.lc_gain_double_talk = comms.lc_gain_double_talk;
    cfg.lc_gain_silence = comms.lc_gain_silence;
    cfg.lc_gain_min = comms.lc_gain_min;
    cfg.lc_vnr_low = comms.lc_vnr_low;
    cfg.lc_vnr_low_count_limit = comms.lc_vnr_low_count_limit;

    /* agc_init() also clears the peak estimates of the gain adaption: keep them */
    const float_s32_t x_slow = agc->x_slow;
    const float_s32_t x_fast = agc->x_fast;
    const float_s32_t x_peak = agc->x_peak;
    agc_init(agc, &cfg);
    agc->x_slow = x_slow;
    agc->x_fast = x_fast;
    agc->x_peak = x_peak;
}

static void stage_agc(frame_data_t *frame_data)
{
#if appconfAUDIO_PIPELINE_SKIP_AGC
#else
    int32_t DWORD_ALIGNED agc_output[appconfAUDIO_PIPELINE_FRAME_ADVANCE];
    configASSERT(AGC_FRAME_ADVANCE == appconfAUDIO_PIPELINE_FRAME_ADVANCE);

    if (agc_reset_requested) {
        agc_reset_requested = 0;
        agc_init(&agc_stage_state.state, &AGC_PROFILE_ASR);
        agc_limiter = 1.0f;
        agc_far_frames = 0;
    }

    agc_stage_state.md.vnr_flag = frame_data->vnr_pred;
    agc_stage_state.md.aec_ref_power = frame_data->max_ref_energy;
    agc_stage_state.md.aec_corr_factor = frame_data->aec_corr_factor;
    agc_stage_state.md.ref_active_flag = frame_data->ref_active_flag;

    agc_config_t *cfg = &agc_stage_state.state.config;
    /* Each frame, so a reset keeps the settings */
    cfg->adapt = agc_adapt;
    cfg->min_gain = f32_to_float_s32(agc_min_gain);
    if (agc_gain_requested) {
        /* Clear the flag before the read: a later write then counts for the next frame */
        agc_gain_requested = 0;
        cfg->gain = f32_to_float_s32(agc_gain_request);
    }
    /* lib_agc applies min_gain only on a frame where it adapts */
    if (float_s32_gt(cfg->min_gain, cfg->gain)) {
        cfg->gain = cfg->min_gain;
    }
    /* Each frame: a reset turns the loss control off in lib_agc */
    if (!agc_loss_control) {
        cfg->lc_enabled = 0;
    } else if (!cfg->lc_enabled) {
        agc_loss_control_start(&agc_stage_state.state);
    }
    const float_s32_t gain = cfg->gain;
    int hold = 0;

    if (agc_hold_mode) {
        if (float_s32_to_f32(frame_data->max_ref_energy) > AGC_FAR_ENERGY_MIN) {
            agc_far_frames = AGC_FAR_HANGOVER_FRAMES;
        } else if (agc_far_frames > 0) {
            --agc_far_frames;
        }

        bfp_s32_t in;
        bfp_s32_init(&in, frame_data->samples[0], -31, appconfAUDIO_PIPELINE_FRAME_ADVANCE, 1);
        const float hi = float_s32_to_f32(float_s32_abs(bfp_s32_max(&in)));
        const float lo = float_s32_to_f32(float_s32_abs(bfp_s32_min(&in)));
        const float peak = (hi > lo ? hi : lo) * float_s32_to_f32(gain);
        const float upper = float_s32_to_f32(cfg->upper_threshold);

        agc_limiter *= AGC_LIMITER_RELEASE;
        if (agc_limiter > 1.0f) {
            agc_limiter = 1.0f;
        }
        const int would_clip = peak >= upper;
        if (agc_far_frames > 0 || (would_clip && !frame_data->vnr_pred_flag)) {
            hold = 1;
            if (peak * agc_limiter >= upper) {
                agc_limiter = upper / peak;
            }
        }
        if (agc_limiter < 1.0f) {
            hold = 1;
        }
    }

    if (hold) {
        /* Scale only: no adaptation, at the AGC's gain times the limiter's */
        const int adapt = cfg->adapt;
        cfg->adapt = 0;
        cfg->gain = f32_to_float_s32(float_s32_to_f32(gain) * agc_limiter);
        agc_process_frame(&agc_stage_state.state, agc_output, frame_data->samples[0], &agc_stage_state.md);
        cfg->gain = gain;
        cfg->adapt = adapt;
        agc_held_frames++;
    } else {
        agc_process_frame(&agc_stage_state.state, agc_output, frame_data->samples[0], &agc_stage_state.md);
    }
    agc_gain_now = float_s32_to_f32(cfg->gain);
    memcpy(frame_data->samples, agc_output, appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));
#endif
}

void audio_pipeline_set_agc_mode(uint8_t mode)
{
    agc_hold_mode = mode ? 1 : 0;
}

void audio_pipeline_agc_reset(void)
{
    /* A gain that the host set before the reset must not replace the gain of the reset */
    agc_gain_requested = 0;
    agc_reset_requested = 1;
}

void audio_pipeline_set_agc_loss_control(uint8_t enabled)
{
    agc_loss_control = enabled ? 1 : 0;
}

void audio_pipeline_set_agc_min_gain(float gain)
{
    agc_min_gain = gain;
}

void audio_pipeline_set_agc_adapt(uint8_t adapt)
{
    agc_adapt = adapt ? 1 : 0;
}

void audio_pipeline_set_agc_gain(float gain)
{
    agc_gain_request = gain;
    agc_gain_requested = 1;
}

void audio_pipeline_agc_status(uint8_t status[16])
{
    const float gain = agc_gain_now;
    const float limiter = agc_limiter;
    const uint32_t held = agc_held_frames;
    memset(status, 0, 16);
    status[0] = agc_hold_mode;
    memcpy(&status[4], &gain, sizeof(gain));
    memcpy(&status[8], &limiter, sizeof(limiter));
    memcpy(&status[12], &held, sizeof(held));
}

static void initialize_pipeline_stages(void)
{
    ic_init(&ic_stage_state.state);
    /* The IC clears its filter when its output energy is above this ratio of its
     * input energy. At the library default of 1.5, noise from another speaker
     * clears it often, and the wake word and the commands get lost. */
    ic_stage_state.state.ic_adaption_controller_state.adaption_controller_config.fast_ratio_threshold = f32_to_float_s32(4.0f);

    ns_init(&ns_stage_state.state);

    vnr_feature_state_init(&vnr_pred_stage_state.feature_state);
    vnr_pred_stage_state.output_vnr_pred = f32_to_float_s32(IC_INIT_INPUT_VNR_PRED);

    agc_init(&agc_stage_state.state, &AGC_PROFILE_ASR);
    agc_stage_state.md = agc_meta_data_init();
}

void audio_pipeline_set_aec_ref_gain(float gain)
{
    /* Q8.24 for the AEC's tile, which applies it (audio_pipeline_t1.c) */
    if (!(gain >= 0.0f)) gain = 0.0f;  /* also catches NaN */
    if (gain > 127.0f) gain = 127.0f;
    int32_t gain_q24 = (int32_t)(gain * 16777216.0f + 0.5f);
    rtos_intertile_tx(intertile_ctx, appconfAEC_REF_GAIN_PORT, &gain_q24, sizeof(gain_q24));
}

void audio_pipeline_set_mic_cleaner(uint8_t enabled)
{
    /* The AEC's tile runs it, and tells this message from the gain by its length
     * (audio_pipeline_t1.c) */
    uint8_t message[MIC_CLEANER_MESSAGE_LEN] = {MIC_CLEANER_MESSAGE_ENABLE, enabled};
    rtos_intertile_tx(intertile_ctx, appconfAEC_REF_GAIN_PORT, message, sizeof(message));
}

void audio_pipeline_set_mic_cleaner_hold(uint8_t hold)
{
    uint8_t message[MIC_CLEANER_MESSAGE_LEN] = {MIC_CLEANER_MESSAGE_HOLD, hold};
    rtos_intertile_tx(intertile_ctx, appconfAEC_REF_GAIN_PORT, message, sizeof(message));
}

void audio_pipeline_set_aec_ref_channels(uint8_t channels)
{
    /* The AEC's tile tells this message from the gain by its length (audio_pipeline_t1.c) */
    channels = (channels == 1) ? 1 : 2;
    rtos_intertile_tx(intertile_ctx, appconfAEC_REF_GAIN_PORT, &channels, sizeof(channels));
}

void audio_pipeline_init(
    void *input_app_data,
    void *output_app_data)
{
    const int stage_count = 3;

    const pipeline_stage_t stages[] = {
        (pipeline_stage_t)stage_vnr_and_ic,
        (pipeline_stage_t)stage_ns,
        (pipeline_stage_t)stage_agc,
    };

    const configSTACK_DEPTH_TYPE stage_stack_sizes[] = {
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_vnr_and_ic) + RTOS_THREAD_STACK_SIZE(audio_pipeline_input_i),
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_ns),
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_agc) + RTOS_THREAD_STACK_SIZE(audio_pipeline_output_i),
    };

    initialize_pipeline_stages();

    generic_pipeline_init((pipeline_input_t)audio_pipeline_input_i,
                        (pipeline_output_t)audio_pipeline_output_i,
                        input_app_data,
                        output_app_data,
                        stages,
                        (const size_t*) stage_stack_sizes,
                        appconfAUDIO_PIPELINE_TASK_PRIORITY,
                        stage_count);
}

#endif /* ON_TILE(0)*/
