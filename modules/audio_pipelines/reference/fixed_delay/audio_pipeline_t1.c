// Copyright 2022-2023 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

/* STD headers */
#include <math.h>
#include <string.h>
#include <stdint.h>
#include <xcore/hwtimer.h>

/* FreeRTOS headers */
#include "FreeRTOS.h"
#include "task.h"
#include "timers.h"
#include "queue.h"
#include "semphr.h"
#include "stream_buffer.h"

/* Library headers */
#include "generic_pipeline.h"

/* App headers */
#include "app_conf.h"
#include "audio_pipeline.h"
#include "audio_pipeline_dsp.h"
#include "aec_warm_start.h"

#if appconfAUDIO_PIPELINE_FRAME_ADVANCE != 240
#error This pipeline is only configured for 240 frame advance
#endif

#if ON_TILE(1)
#if appconfINPUT_SAMPLES_MIC_DELAY_MS != 0
static stage_delay_ctx_t DWORD_ALIGNED delay_buf_state = {};
#endif
static aec_ctx_t DWORD_ALIGNED aec_state = {};

/* Gain from the AEC reference to the speaker, Q8.24 (see audio_pipeline_set_aec_ref_gain()).
 * Written by aec_ref_gain_rx(), read by stage_aec(). */
#define AEC_REF_GAIN_UNITY (1 << 24)
static volatile int32_t aec_ref_gain_q24 = AEC_REF_GAIN_UNITY;

static void aec_ref_gain_rx(void *arg)
{
    (void) arg;
    for (;;) {
        int32_t gain_q24;
        size_t len = rtos_intertile_rx_len(intertile_ctx, appconfAEC_REF_GAIN_PORT, portMAX_DELAY);
        if (len == sizeof(gain_q24)) {
            rtos_intertile_rx_data(intertile_ctx, &gain_q24, sizeof(gain_q24));
            aec_ref_gain_q24 = gain_q24;
        } else {
            /* Not ours: drain it */
            uint8_t junk[16];
            while (len > 0) {
                size_t n = len < sizeof(junk) ? len : sizeof(junk);
                rtos_intertile_rx_data(intertile_ctx, junk, n);
                len -= n;
            }
        }
    }
}

/* What the speaker gets, as far as the AEC's model goes: the reference times the DAC's
 * digital gain, saturating where the DAC's digital path would clip. */
static void scale_reference(frame_data_t *frame_data)
{
    const int32_t gain_q24 = aec_ref_gain_q24;
    if (gain_q24 == AEC_REF_GAIN_UNITY) {
        return;
    }
    for (int ch = 0; ch < AEC_MAX_X_CHANNELS; ch++) {
        int32_t *x = frame_data->aec_reference_audio_samples[ch];
        for (int i = 0; i < appconfAUDIO_PIPELINE_FRAME_ADVANCE; i++) {
            int64_t v = ((int64_t)x[i] * gain_q24) >> 24;
            if (v > INT32_MAX) v = INT32_MAX;
            if (v < INT32_MIN) v = INT32_MIN;
            x[i] = (int32_t)v;
        }
    }
}

/* AEC warm start, tile 1 side (see aec_warm_start.h) */
enum { WARM_OP_NONE = 0, WARM_OP_RESTORE, WARM_OP_FETCH };

/* Staging for the block in flight, and the message it travels in */
static aec_warm_msg_t DWORD_ALIGNED warm_msg;
/* A block copy for stage_aec() to do between frames, and its completion */
static volatile int warm_op = WARM_OP_NONE;
static volatile unsigned warm_op_index;
static SemaphoreHandle_t warm_op_done;

/* Save policy state, owned by stage_aec(). aec_warm_t1() only reads warm_save_wanted,
 * sets warm_saving, and reports the end of a save through warm_save_result. */
enum { WARM_RESULT_NONE = 0, WARM_RESULT_SAVED, WARM_RESULT_ABANDONED };
static unsigned warm_good_frames;
static uint32_t warm_frames_since_save;
static unsigned warm_saves;
static volatile int warm_save_wanted;
static volatile int warm_saving;      /* a save is fetching blocks */
static volatile int warm_save_abort;  /* the filter was replaced mid-save */
static volatile int warm_save_result;
static float_s32_t warm_erle_factor;
static float_s32_t warm_ref_active;

static bfp_complex_s32_t *warm_block(unsigned index)
{
    const unsigned per_y = AEC_MAX_X_CHANNELS * AEC_MAIN_FILTER_PHASES;
    return &aec_state.aec_main_state.H_hat[index / per_y][index % per_y];
}

/* In stage_aec(), before the frame: the filter isn't in use */
static void warm_do_op(void)
{
    const int op = warm_op;
    if (op == WARM_OP_NONE) {
        return;
    }
    bfp_complex_s32_t *h = warm_block(warm_op_index);
    aec_warm_block_t *b = &warm_msg.block;
    if (op == WARM_OP_RESTORE) {
        memcpy(h->data, b->data, sizeof(b->data));
        h->exp = b->exp;
        h->hr = b->hr;
    } else {
        memcpy(b->data, h->data, sizeof(b->data));
        b->exp = h->exp;
        b->hr = h->hr;
    }
    warm_op = WARM_OP_NONE;
    xSemaphoreGive(warm_op_done);
}

/* In stage_aec(), after the frame */
static void warm_track(void)
{
    aec_state_t *main_state = &aec_state.aec_main_state;
    aec_shared_state_t *shared = main_state->shared_state;

    const int result = warm_save_result;
    if (result != WARM_RESULT_NONE) {
        if (result == WARM_RESULT_SAVED) {
            warm_saves++;
            warm_frames_since_save = 0;
        }
        /* Saved or not, it takes another AEC_WARM_GOOD_FRAMES to try again */
        warm_good_frames = 0;
        warm_save_wanted = 0;
        warm_save_result = WARM_RESULT_NONE;
        warm_saving = 0;
    }
    if (warm_saving) {
        for (int ch = 0; ch < AEC_MAX_Y_CHANNELS; ch++) {
            if (shared->shadow_filter_params.shadow_flag[ch] == COPY) {
                warm_save_abort = 1;
            }
        }
        return;
    }
    if (warm_frames_since_save < UINT32_MAX) {
        warm_frames_since_save++;
    }

    int ref_active = 0;
    for (int ch = 0; ch < AEC_MAX_X_CHANNELS; ch++) {
        if (float_s32_gt(shared->x_ema_energy[ch], warm_ref_active)) {
            ref_active = 1;
        }
    }
    int good = ref_active;
    for (int ch = 0; ch < AEC_MAX_Y_CHANNELS && good; ch++) {
        /* ERLE = mic energy / output energy */
        if (!float_s32_gt(shared->y_ema_energy[ch],
                          float_s32_mul(main_state->error_ema_energy[ch], warm_erle_factor))) {
            good = 0;
        }
    }
    if (good && warm_good_frames < AEC_WARM_GOOD_FRAMES) {
        warm_good_frames++;
    }
    if (warm_good_frames >= AEC_WARM_GOOD_FRAMES &&
        (warm_saves == 0 || warm_frames_since_save >= AEC_WARM_SAVE_INTERVAL_FRAMES)) {
        warm_save_wanted = 1;
    }
}

static void warm_run_op(int op, unsigned index)
{
    warm_op_index = index;
    warm_op = op;
    xSemaphoreTake(warm_op_done, portMAX_DELAY);
}

static void warm_reply(uint8_t type, uint8_t flag, uint16_t index)
{
    aec_warm_msg_hdr_t hdr = { .type = type, .flag = flag, .index = index };
    rtos_intertile_tx(intertile_ctx, appconfAEC_WARM_T0_PORT, &hdr, sizeof(hdr));
}

static void warm_drain(size_t len)
{
    uint8_t junk[16];
    while (len > 0) {
        size_t n = len < sizeof(junk) ? len : sizeof(junk);
        rtos_intertile_rx_data(intertile_ctx, junk, n);
        len -= n;
    }
}

/* Answers tile 0. Every request gets exactly one reply. */
static void aec_warm_t1(void *arg)
{
    (void) arg;
    for (;;) {
        aec_warm_msg_hdr_t hdr;
        size_t len = rtos_intertile_rx_len(intertile_ctx, appconfAEC_WARM_T1_PORT, portMAX_DELAY);
        if (len < sizeof(hdr)) {
            warm_drain(len);
            continue;
        }
        rtos_intertile_rx_data(intertile_ctx, &hdr, sizeof(hdr));
        len -= sizeof(hdr);

        if (hdr.type == AEC_WARM_MSG_RESTORE) {
            int ok = (len == sizeof(aec_warm_block_t) && hdr.index < AEC_WARM_BLOCKS);
            if (ok) {
                rtos_intertile_rx_data(intertile_ctx, &warm_msg.block, sizeof(warm_msg.block));
                len = 0;
            }
            warm_drain(len);
            if (ok) {
                warm_run_op(WARM_OP_RESTORE, hdr.index);
            }
            warm_reply(AEC_WARM_MSG_ACK, ok, hdr.index);
            continue;
        }
        warm_drain(len);

        switch (hdr.type) {
        case AEC_WARM_MSG_RESTORE_DONE:
            rtos_printf("AEC warm start: %s\n", hdr.flag ? "filter loaded" : "no saved filter");
            warm_reply(AEC_WARM_MSG_ACK, 1, 0);
            break;
        case AEC_WARM_MSG_POLL:
            warm_reply(AEC_WARM_MSG_STATUS, warm_save_wanted, 0);
            break;
        case AEC_WARM_MSG_FETCH:
            if (hdr.index < AEC_WARM_BLOCKS) {
                if (hdr.index == 0) {
                    warm_save_abort = 0;
                    warm_saving = 1;
                }
                warm_run_op(WARM_OP_FETCH, hdr.index);
                warm_msg.hdr.type = AEC_WARM_MSG_BLOCK;
                warm_msg.hdr.flag = warm_save_abort;
                warm_msg.hdr.index = hdr.index;
                rtos_intertile_tx(intertile_ctx, appconfAEC_WARM_T0_PORT, &warm_msg, sizeof(warm_msg));
            } else {
                warm_reply(AEC_WARM_MSG_BLOCK, 1, hdr.index);  /* hdr only: tile 0 aborts */
            }
            break;
        case AEC_WARM_MSG_SAVE_DONE:
            /* stage_aec() applies it, and clears warm_saving */
            warm_save_result = hdr.flag ? WARM_RESULT_SAVED : WARM_RESULT_ABANDONED;
            rtos_printf("AEC warm start: save %s\n", hdr.flag ? "done" : "abandoned");
            warm_reply(AEC_WARM_MSG_ACK, 1, 0);
            break;
        default:
            warm_reply(AEC_WARM_MSG_ACK, 0, 0);
            break;
        }
    }
}


static void *audio_pipeline_input_i(void *input_app_data)
{
    frame_data_t *frame_data;

    frame_data = pvPortMalloc(sizeof(frame_data_t));
    memset(frame_data, 0x00, sizeof(frame_data_t));

    audio_pipeline_input(input_app_data,
                       (int32_t **)frame_data->aec_reference_audio_samples,
                       4,
                       appconfAUDIO_PIPELINE_FRAME_ADVANCE);

    frame_data->vnr_pred_flag = 0;

    memcpy(frame_data->samples, frame_data->mic_samples_passthrough, sizeof(frame_data->samples));

    return frame_data;
}

static int audio_pipeline_output_i(frame_data_t *frame_data,
                                   void *output_app_data)
{
    rtos_intertile_tx(intertile_ctx,
                      appconfAUDIOPIPELINE_PORT,
                      frame_data,
                      sizeof(frame_data_t));
    return AUDIO_PIPELINE_FREE_FRAME;
}

static void stage_delay(frame_data_t *frame_data)
{
#if appconfAUDIO_PIPELINE_SKIP_STATIC_DELAY
#else
#if (appconfINPUT_SAMPLES_MIC_DELAY_MS > 0) /* Delay mics */
    size_t bytes_sent = xStreamBufferSend(
                                delay_buf_state.delay_buf,
                                &frame_data->samples,
                                AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES,
                                0);

    configASSERT(bytes_sent == AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES);

    if (xStreamBufferBytesAvailable(delay_buf_state.delay_buf) > AP_INPUT_SAMPLES_MIC_DELAY_BUF_SIZE_BYTES) {
        size_t bytes_rx = xStreamBufferReceive(
                                    delay_buf_state.delay_buf,
                                    &frame_data->samples,
                                    AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES,
                                    0);

        configASSERT(bytes_rx == AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES);
    }
#elif (appconfINPUT_SAMPLES_MIC_DELAY_MS < 0) /* Delay Ref*/
    size_t bytes_sent = xStreamBufferSend(
                                delay_buf_state.delay_buf,
                                &frame_data->aec_reference_audio_samples,
                                AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES,
                                0);

    configASSERT(bytes_sent == AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES);

    if (xStreamBufferBytesAvailable(delay_buf_state.delay_buf) > AP_INPUT_SAMPLES_MIC_DELAY_BUF_SIZE_BYTES) {
        size_t bytes_rx = xStreamBufferReceive(
                                    delay_buf_state.delay_buf,
                                    &frame_data->aec_reference_audio_samples,
                                    AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES,
                                    0);

        configASSERT(bytes_rx == AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES);
    }
#else /* Delay None */
#endif
#endif /* appconfAUDIO_PIPELINE_SKIP_DELAY */
}

#if FFVA_MEASURE_AEC
/* Top 16 bits of a sample, rounded and saturated. */
static inline uint32_t measure_hi16(int32_t v)
{
    int64_t r = ((int64_t)v + 0x8000) >> 16;
    if (r > INT16_MAX) r = INT16_MAX;
    if (r < INT16_MIN) r = INT16_MIN;
    return (uint16_t)(int16_t)r;
}

/* Measurement build: the raw mic passthrough (PIPELINE_STAGE_NONE) carries what the
 * AEC saw and produced, two 16-bit signals per 32-bit sample (high half, low half):
 *   channel 0: mic 0 into the AEC (after the static delay) | reference L
 *   channel 1: mic 0 out of the AEC                         | reference R
 * All four are sample-aligned exactly as the AEC processes them. */
static void measure_pack(frame_data_t *frame_data,
                         const int32_t *mic0_in,
                         const int32_t *mic0_out)
{
    for (int i = 0; i < appconfAUDIO_PIPELINE_FRAME_ADVANCE; i++) {
        frame_data->mic_samples_passthrough[0][i] = (int32_t)(
            (measure_hi16(mic0_in[i]) << 16) |
            measure_hi16(frame_data->aec_reference_audio_samples[0][i]));
        frame_data->mic_samples_passthrough[1][i] = (int32_t)(
            (measure_hi16(mic0_out[i]) << 16) |
            measure_hi16(frame_data->aec_reference_audio_samples[1][i]));
    }
}
#endif

static void stage_aec(frame_data_t *frame_data)
{
#if appconfAUDIO_PIPELINE_SKIP_AEC
#else
    int32_t DWORD_ALIGNED stage1_output[AEC_MAX_Y_CHANNELS][appconfAUDIO_PIPELINE_FRAME_ADVANCE];
#if FFVA_MEASURE_AEC
    int32_t mic0_in[appconfAUDIO_PIPELINE_FRAME_ADVANCE];
    memcpy(mic0_in, frame_data->samples[0], sizeof(mic0_in));
#endif
    scale_reference(frame_data);
    warm_do_op();

    aec_process_frame_1thread(
            &aec_state.aec_main_state,
            &aec_state.aec_shadow_state,
            stage1_output,
            NULL,
            frame_data->samples,
            frame_data->aec_reference_audio_samples);
    warm_track();

    frame_data->max_ref_energy = aec_calc_max_input_energy(
                                    frame_data->aec_reference_audio_samples,
                                    aec_state.aec_main_state.shared_state->num_x_channels);
    frame_data->aec_corr_factor = aec_calc_corr_factor(&aec_state.aec_main_state, 0);
#if FFVA_MEASURE_AEC
    measure_pack(frame_data, mic0_in, stage1_output[0]);
#endif
    memcpy(frame_data->samples, stage1_output, AEC_MAX_Y_CHANNELS * appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));
#endif
}

static void initialize_pipeline_stages(void)
{
#if (appconfINPUT_SAMPLES_MIC_DELAY_MS != 0)
    configASSERT(AP_INPUT_SAMPLES_MIC_DELAY_BUF_SIZE_BYTES > 0);
    delay_buf_state.delay_buf = xStreamBufferCreate((size_t)AP_INPUT_SAMPLES_MIC_DELAY_BUF_SIZE_BYTES + AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES, 0);
    configASSERT(delay_buf_state.delay_buf);
#endif

    aec_init(&aec_state.aec_main_state,
             &aec_state.aec_shadow_state,
             &aec_state.aec_shared_state,
             &aec_state.aec_main_memory_pool[0],
             &aec_state.aec_shadow_memory_pool[0],
             AEC_MAX_Y_CHANNELS,
             AEC_MAX_X_CHANNELS,
             AEC_MAIN_FILTER_PHASES,
             AEC_SHADOW_FILTER_PHASES);
}

void audio_pipeline_init(
    void *input_app_data,
    void *output_app_data)
{
    const int stage_count = 2;

    const pipeline_stage_t stages[] = {
        (pipeline_stage_t)stage_delay,
        (pipeline_stage_t)stage_aec,
    };

    const configSTACK_DEPTH_TYPE stage_stack_sizes[] = {
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_delay) + RTOS_THREAD_STACK_SIZE(audio_pipeline_input_i),
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_aec) + RTOS_THREAD_STACK_SIZE(audio_pipeline_output_i),
    };

    initialize_pipeline_stages();

    xTaskCreate((TaskFunction_t) aec_ref_gain_rx,
                "aec_ref_gain_rx",
                RTOS_THREAD_STACK_SIZE(aec_ref_gain_rx),
                NULL,
                appconfAUDIO_PIPELINE_TASK_PRIORITY,
                NULL);

    /* ERLE >= AEC_WARM_ERLE_DB as a power ratio */
    warm_erle_factor = f32_to_float_s32(powf(10.0f, AEC_WARM_ERLE_DB / 10.0f));
    warm_ref_active = f32_to_float_s32(AEC_WARM_REF_ACTIVE_ENERGY);
    warm_op_done = xSemaphoreCreateBinary();
    configASSERT(warm_op_done);
    xTaskCreate((TaskFunction_t) aec_warm_t1,
                "aec_warm_t1",
                RTOS_THREAD_STACK_SIZE(aec_warm_t1),
                NULL,
                appconfAUDIO_PIPELINE_TASK_PRIORITY,
                NULL);

    generic_pipeline_init((pipeline_input_t)audio_pipeline_input_i,
                        (pipeline_output_t)audio_pipeline_output_i,
                        input_app_data,
                        output_app_data,
                        stages,
                        (const size_t*) stage_stack_sizes,
                        appconfAUDIO_PIPELINE_TASK_PRIORITY,
                        stage_count);
}
#endif /* ON_TILE(1) */
