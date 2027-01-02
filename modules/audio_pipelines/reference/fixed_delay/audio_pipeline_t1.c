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

/* App headers */
#include "app_conf.h"
#include "audio_pipeline.h"
#include "audio_pipeline_dsp.h"
#include "mic_cleaner.h"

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

/* Two microphone canceller (see audio_pipeline_set_mic_cleaner() and
 * audio_pipeline_set_mic_cleaner_hold()). Both commands can arrive between frames.
 * Keep the last hold or release after the most recent start. */
static uint8_t mic_cleaner_enabled;
static uint8_t mic_cleaner_start_pending;
static int mic_cleaner_hold_pending = -1;  /* -1: no command, 0: release, 1: hold */
static mic_cleaner_state_t DWORD_ALIGNED mic_cleaner_state;

/* Reference channels of the AEC (see audio_pipeline_set_aec_ref_channels()).
 * Written by aec_ref_gain_rx(), read by stage_aec(). */
static volatile uint8_t aec_ref_channels = AEC_MAX_X_CHANNELS;
/* The channels that the AEC runs with. Only stage_aec() uses it. */
static uint8_t aec_ref_channels_active = AEC_MAX_X_CHANNELS;

static void aec_ref_gain_rx(void *arg)
{
    (void) arg;
    for (;;) {
        int32_t gain_q24;
        size_t len = rtos_intertile_rx_len(intertile_ctx, appconfAEC_REF_GAIN_PORT, portMAX_DELAY);
        if (len == sizeof(gain_q24)) {
            rtos_intertile_rx_data(intertile_ctx, &gain_q24, sizeof(gain_q24));
            aec_ref_gain_q24 = gain_q24;
        } else if (len == MIC_CLEANER_MESSAGE_LEN) {
            uint8_t message[MIC_CLEANER_MESSAGE_LEN];
            rtos_intertile_rx_data(intertile_ctx, message, sizeof(message));
            taskENTER_CRITICAL();
            if (message[0] == MIC_CLEANER_MESSAGE_ENABLE) {
                if (message[1] && !mic_cleaner_enabled) {
                    mic_cleaner_start_pending = 1;
                    mic_cleaner_hold_pending = -1;
                }
                mic_cleaner_enabled = message[1] != 0;
            } else if (message[0] == MIC_CLEANER_MESSAGE_HOLD && mic_cleaner_enabled) {
                mic_cleaner_hold_pending = message[1] != 0;
            }
            taskEXIT_CRITICAL();
        } else if (len == sizeof(uint8_t)) {
            uint8_t channels;
            rtos_intertile_rx_data(intertile_ctx, &channels, sizeof(channels));
            aec_ref_channels = channels;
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
    /* The vector unit gives x * c * 2^-30, with saturation. So
     * x * gain * 2^-24 = (x << shl) * (gain << k) * 2^-30, with shl + k = 6.
     * The gain is 0 to 127 in Q8.24: gain << k fits in 32 bits. */
    const unsigned hr = HR_S32(gain_q24);
    const unsigned k = hr < 6 ? hr : 6;
    int32_t *x = &frame_data->aec_reference_audio_samples[0][0];
    vect_s32_scale(x, x, AEC_MAX_X_CHANNELS * appconfAUDIO_PIPELINE_FRAME_ADVANCE,
                   gain_q24 << k, -(right_shift_t)(6 - k), 0);
}

/* One reference channel: the mean of both, as a speaker that plays the sum of the
 * channels gives it. Channel 1 is not used then. */
static void mix_reference(frame_data_t *frame_data)
{
    int32_t *left = frame_data->aec_reference_audio_samples[0];
    const int32_t *right = frame_data->aec_reference_audio_samples[1];
    for (int i = 0; i < appconfAUDIO_PIPELINE_FRAME_ADVANCE; i++) {
        left[i] = (int32_t)(((int64_t)left[i] + right[i]) >> 1);
    }
}

/* Settings in place of those of aec_init(). With the values of lib_voice the main filter
 * can stay frozen for about 10 s after the sound on a stereo pair changes. The echo that
 * is left then hides the wake word.
 * - Only a copy of the shadow filter ends such a freeze. shadow_mu applies to each
 *   reference channel, so 1.0 adds up to 2 for two loud channels. That is the stability
 *   limit, and the shadow filter does not converge. 0.5 adds up to 1.
 * - The coherence limits decide when the main filter freezes, and mu_coh_time for how
 *   many frames. These are the values of fwk_voice, which freeze less.
 * One reference channel uses the same settings. */
static void set_aec_adaption(aec_config_params_t *config)
{
    config->shadow_filt_conf.shadow_mu = f64_to_float_s32(0.5);
    config->coh_mu_conf.coh_thresh_abs = f64_to_float_s32(0.65);
    config->coh_mu_conf.coh_thresh_slow = f64_to_float_s32(0.9);
    config->coh_mu_conf.mu_coh_time = 2;
}

static void init_aec(unsigned ref_channels)
{
    /* One thread: the AEC runs in the FreeRTOS task of its pipeline stage */
    aec_init(&aec_state.aec_state,
             AEC_MAX_Y_CHANNELS,
             ref_channels,
             AEC_MAIN_FILTER_PHASES,
             AEC_SHADOW_FILTER_PHASES,
             &aec_tdist_chans2_threads1);
    set_aec_adaption(&aec_state.aec_state.shared_state.config_params);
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

#if appconfI2S_ENABLED && appconfI2S_MODE == appconfI2S_MODE_MASTER && !appconfI2S_TDM_ENABLED
/* Sends the AEC output of both microphones to the host, on the data output of the I2S bus
 * that brings the reference: microphone 0 is the left channel, microphone 1 the right. */
static void send_aec_output(const frame_data_t *frame_data)
{
    int32_t i2s_frames[appconfAUDIO_PIPELINE_FRAME_ADVANCE][AEC_MAX_Y_CHANNELS];
    for (int i = 0; i < appconfAUDIO_PIPELINE_FRAME_ADVANCE; i++) {
        i2s_frames[i][0] = frame_data->samples[0][i];
        i2s_frames[i][1] = frame_data->samples[1][i];
    }
    rtos_i2s_tx(i2s1_ctx, (int32_t *)i2s_frames, appconfAUDIO_PIPELINE_FRAME_ADVANCE, portMAX_DELAY);
}
#endif

static int audio_pipeline_output_i(frame_data_t *frame_data,
                                   void *output_app_data)
{
    rtos_intertile_tx(intertile_ctx,
                      appconfAUDIOPIPELINE_PORT,
                      frame_data,
                      sizeof(frame_data_t));
#if appconfI2S_ENABLED && appconfI2S_MODE == appconfI2S_MODE_MASTER && !appconfI2S_TDM_ENABLED
    send_aec_output(frame_data);
#endif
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

    const uint8_t ref_channels = aec_ref_channels;
    if (ref_channels != aec_ref_channels_active) {
        aec_ref_channels_active = ref_channels;
        init_aec(ref_channels);
    }
    if (ref_channels == 1) {
        mix_reference(frame_data);
    }

    aec_process_frame(
            &aec_state.aec_state,
            stage1_output,
            NULL,
            frame_data->samples,
            frame_data->aec_reference_audio_samples,
            &frame_data->ref_active_flag);

    frame_data->max_ref_energy = aec_calc_max_input_energy(
                                    frame_data->aec_reference_audio_samples,
                                    aec_state.aec_state.shared_state.num_x_channels);
    frame_data->aec_corr_factor = aec_calc_corr_factor(&aec_state.aec_state.main_state, 0);
#if FFVA_MEASURE_AEC
    measure_pack(frame_data, mic0_in, stage1_output[0]);
#endif
    memcpy(frame_data->samples, stage1_output, AEC_MAX_Y_CHANNELS * appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));
#endif
}

/* The output goes to tile 0 in the second reference channel, which tile 0 does not read.
 * The microphone channels stay as the AEC gave them, for the IC and its VNR. */
static void stage_mic_cleaner(frame_data_t *frame_data)
{
    taskENTER_CRITICAL();
    const uint8_t enabled = mic_cleaner_enabled;
    const uint8_t start = mic_cleaner_start_pending;
    const int hold = mic_cleaner_hold_pending;
    mic_cleaner_start_pending = 0;
    mic_cleaner_hold_pending = -1;
    taskEXIT_CRITICAL();

    if (!enabled) {
        return;
    }
    if (start) {
        mic_cleaner_init(&mic_cleaner_state);
    }
    if (hold >= 0) {
        mic_cleaner_hold(&mic_cleaner_state, hold);
    }
    mic_cleaner_process(&mic_cleaner_state,
                        frame_data->samples[0],
                        frame_data->samples[1],
                        frame_data->aec_reference_audio_samples[1]);
    frame_data->mic_cleaner_active = 1;
}

static void initialize_pipeline_stages(void)
{
#if (appconfINPUT_SAMPLES_MIC_DELAY_MS != 0)
    configASSERT(AP_INPUT_SAMPLES_MIC_DELAY_BUF_SIZE_BYTES > 0);
    delay_buf_state.delay_buf = xStreamBufferCreate((size_t)AP_INPUT_SAMPLES_MIC_DELAY_BUF_SIZE_BYTES + AP_INPUT_SAMPLES_MIC_DELAY_CUR_FRAME_BYTES, 0);
    configASSERT(delay_buf_state.delay_buf);
#endif

    init_aec(AEC_MAX_X_CHANNELS);
}

void audio_pipeline_init(
    void *input_app_data,
    void *output_app_data)
{
    const int stage_count = 3;

    const pipeline_stage_t stages[] = {
        (pipeline_stage_t)stage_delay,
        (pipeline_stage_t)stage_aec,
        (pipeline_stage_t)stage_mic_cleaner,
    };

    const configSTACK_DEPTH_TYPE stage_stack_sizes[] = {
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_delay) + RTOS_THREAD_STACK_SIZE(audio_pipeline_input_i),
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_aec),
        configMINIMAL_STACK_SIZE + RTOS_THREAD_STACK_SIZE(stage_mic_cleaner) + RTOS_THREAD_STACK_SIZE(audio_pipeline_output_i),
    };

    initialize_pipeline_stages();

    xTaskCreate((TaskFunction_t) aec_ref_gain_rx,
                "aec_ref_gain_rx",
                RTOS_THREAD_STACK_SIZE(aec_ref_gain_rx),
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
