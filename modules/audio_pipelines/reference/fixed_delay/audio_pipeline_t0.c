// Copyright 2022-2023 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

/* STD headers */
#include <stddef.h>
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
#include "aec_api.h"
#include "agc_api.h"
#include "ic_api.h"
#include "ns_api.h"
#include "vnr_features_api.h"
#include "vnr_inference_api.h"

/* App headers */
#include "app_conf.h"
#include "audio_pipeline.h"
#include "audio_pipeline_dsp.h"

/* configuration servicer */
#include "configuration_servicer.h"
#include "aec_warm_start.h"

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

    vnr_pred_state_t *vnr_pred_state = &vnr_pred_stage_state.vnr_pred_state;
    ic_calc_vnr_pred(&ic_stage_state.state, &vnr_pred_state->input_vnr_pred, &vnr_pred_state->output_vnr_pred);
    configuration_push_vnr_value((int)(float_s32_to_float(vnr_pred_state->output_vnr_pred) * 100));

    float_s32_t agc_vnr_threshold = f32_to_float_s32(VNR_AGC_THRESHOLD);
    frame_data->vnr_pred_flag = float_s32_gt(vnr_pred_stage_state.vnr_pred_state.output_vnr_pred, agc_vnr_threshold);

    ic_adapt(&ic_stage_state.state, vnr_pred_stage_state.vnr_pred_state.input_vnr_pred);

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

static void stage_agc(frame_data_t *frame_data)
{
#if appconfAUDIO_PIPELINE_SKIP_AGC
#else
    int32_t DWORD_ALIGNED agc_output[appconfAUDIO_PIPELINE_FRAME_ADVANCE];
    configASSERT(AGC_FRAME_ADVANCE == appconfAUDIO_PIPELINE_FRAME_ADVANCE);

    agc_stage_state.md.vnr_flag = frame_data->vnr_pred_flag;
    agc_stage_state.md.aec_ref_power = frame_data->max_ref_energy;
    agc_stage_state.md.aec_corr_factor = frame_data->aec_corr_factor;

    agc_process_frame(
            &agc_stage_state.state,
            agc_output,
            frame_data->samples[0],
            &agc_stage_state.md);
    memcpy(frame_data->samples, agc_output, appconfAUDIO_PIPELINE_FRAME_ADVANCE * sizeof(int32_t));
#endif
}

static void initialize_pipeline_stages(void)
{
    ic_init(&ic_stage_state.state);

    ns_init(&ns_stage_state.state);

    agc_init(&agc_stage_state.state, &AGC_PROFILE_ASR);
    agc_stage_state.md.aec_ref_power = AGC_META_DATA_NO_AEC;
    agc_stage_state.md.aec_corr_factor = AGC_META_DATA_NO_AEC;
}

void audio_pipeline_set_aec_ref_gain(float gain)
{
    /* Q8.24 for the AEC's tile, which applies it (audio_pipeline_t1.c) */
    if (!(gain >= 0.0f)) gain = 0.0f;  /* also catches NaN */
    if (gain > 127.0f) gain = 127.0f;
    int32_t gain_q24 = (int32_t)(gain * 16777216.0f + 0.5f);
    rtos_intertile_tx(intertile_ctx, appconfAEC_REF_GAIN_PORT, &gain_q24, sizeof(gain_q24));
}

/* AEC warm start, tile 0 side (see aec_warm_start.h): owns the flash, and starts
 * every exchange with tile 1. */
#define WARM_POLL_MS (1000)

static aec_warm_msg_t DWORD_ALIGNED warm_msg_t0;
static int warm_slot = -1;          /* slot holding the newest valid filter, or -1 */
static uint32_t warm_seq;           /* its sequence number */
/* For audio_pipeline_aec_warm_start_status() */
static volatile uint8_t warm_loaded;
static volatile uint8_t warm_saves_this_boot;
static volatile uint8_t warm_last_result;   /* 0 none, 1 saved, 2 abandoned, 3 flash error */
static volatile int warm_forget_requested;

static uint32_t warm_crc32(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static unsigned warm_slot_addr(int slot)
{
    return rtos_qspi_flash_size_get(qspi_flash_ctx) - AEC_WARM_SLOTS * AEC_WARM_SLOT_BYTES
           + (unsigned)slot * AEC_WARM_SLOT_BYTES;
}

static unsigned warm_block_addr(int slot, unsigned index)
{
    return warm_slot_addr(slot) + AEC_WARM_HEADER_BYTES + index * sizeof(aec_warm_block_t);
}

static void warm_header_fill(aec_warm_flash_header_t *h, uint32_t seq, uint32_t data_crc)
{
    memset(h, 0, sizeof(*h));
    h->magic = AEC_WARM_MAGIC;
    h->version = AEC_WARM_VERSION;
    h->seq = seq;
    h->num_y = AEC_MAX_Y_CHANNELS;
    h->num_x = AEC_MAX_X_CHANNELS;
    h->num_phases = AEC_MAIN_FILTER_PHASES;
    h->fd_len = AEC_FD_FRAME_LENGTH;
    h->block_bytes = sizeof(aec_warm_block_t);
    h->mic_delay_ms = appconfINPUT_SAMPLES_MIC_DELAY_MS;
    h->data_crc = data_crc;
    h->header_crc = warm_crc32(0, h, offsetof(aec_warm_flash_header_t, header_crc));
}

/* The slot's header matches this build, and its blocks match their CRC */
static int warm_slot_valid(int slot, uint32_t *seq)
{
    aec_warm_flash_header_t h, expect;
    rtos_qspi_flash_read(qspi_flash_ctx, (uint8_t *)&h, warm_slot_addr(slot), sizeof(h));
    warm_header_fill(&expect, h.seq, h.data_crc);
    if (memcmp(&h, &expect, sizeof(h)) != 0) {
        return 0;
    }
    uint32_t crc = 0;
    for (unsigned i = 0; i < AEC_WARM_BLOCKS; i++) {
        rtos_qspi_flash_read(qspi_flash_ctx, (uint8_t *)&warm_msg_t0.block, warm_block_addr(slot, i), sizeof(warm_msg_t0.block));
        crc = warm_crc32(crc, &warm_msg_t0.block, sizeof(warm_msg_t0.block));
    }
    if (crc != h.data_crc) {
        return 0;
    }
    *seq = h.seq;
    return 1;
}

static void warm_tx(uint8_t type, uint8_t flag, uint16_t index)
{
    aec_warm_msg_hdr_t hdr = { .type = type, .flag = flag, .index = index };
    rtos_intertile_tx(intertile_ctx, appconfAEC_WARM_T1_PORT, &hdr, sizeof(hdr));
}

/* Tile 1's reply, into warm_msg_t0 (header, and the block if one came). Returns its length. */
static size_t warm_rx(void)
{
    size_t len = rtos_intertile_rx_len(intertile_ctx, appconfAEC_WARM_T0_PORT, portMAX_DELAY);
    size_t n = len < sizeof(warm_msg_t0) ? len : sizeof(warm_msg_t0);
    rtos_intertile_rx_data(intertile_ctx, &warm_msg_t0, n);
    len -= n;
    while (len > 0) {
        uint8_t junk[16];
        size_t m = len < sizeof(junk) ? len : sizeof(junk);
        rtos_intertile_rx_data(intertile_ctx, junk, m);
        len -= m;
    }
    return n;
}

static void warm_restore(void)
{
    uint32_t seq[AEC_WARM_SLOTS];
    int valid[AEC_WARM_SLOTS];
    for (int s = 0; s < AEC_WARM_SLOTS; s++) {
        valid[s] = warm_slot_valid(s, &seq[s]);
    }
    warm_slot = -1;
    for (int s = 0; s < AEC_WARM_SLOTS; s++) {
        if (valid[s] && (warm_slot < 0 || seq[s] > seq[warm_slot])) {
            warm_slot = s;
        }
    }

    if (warm_slot >= 0) {
        warm_seq = seq[warm_slot];
        for (unsigned i = 0; i < AEC_WARM_BLOCKS; i++) {
            warm_msg_t0.hdr.type = AEC_WARM_MSG_RESTORE;
            warm_msg_t0.hdr.flag = 0;
            warm_msg_t0.hdr.index = i;
            rtos_qspi_flash_read(qspi_flash_ctx, (uint8_t *)&warm_msg_t0.block, warm_block_addr(warm_slot, i), sizeof(warm_msg_t0.block));
            rtos_intertile_tx(intertile_ctx, appconfAEC_WARM_T1_PORT, &warm_msg_t0, sizeof(warm_msg_t0));
            warm_rx();
        }
    }
    warm_loaded = (warm_slot >= 0);
    warm_tx(AEC_WARM_MSG_RESTORE_DONE, warm_loaded, 0);
    warm_rx();
    rtos_printf("AEC warm start: %s (slot %d, seq %u)\n",
                warm_loaded ? "loaded the saved filter" : "no saved filter", warm_slot, (unsigned)warm_seq);
}

static void warm_save(void)
{
    const int slot = (warm_slot < 0) ? 0 : 1 - warm_slot;
    const uint32_t seq = warm_seq + 1;
    int ok = 1;

    /* The whole slot, header first: until the new header is written the slot is invalid */
    rtos_qspi_flash_erase(qspi_flash_ctx, warm_slot_addr(slot), AEC_WARM_HEADER_BYTES + AEC_WARM_DATA_BYTES);

    uint32_t crc = 0;
    for (unsigned i = 0; i < AEC_WARM_BLOCKS && ok; i++) {
        warm_tx(AEC_WARM_MSG_FETCH, 0, i);
        size_t n = warm_rx();
        if (n != sizeof(warm_msg_t0) || warm_msg_t0.hdr.type != AEC_WARM_MSG_BLOCK ||
            warm_msg_t0.hdr.index != i || warm_msg_t0.hdr.flag) {
            ok = 0;  /* tile 1 abandoned it: the filter changed under us */
            warm_last_result = 2;
            break;
        }
        rtos_qspi_flash_write(qspi_flash_ctx, (const uint8_t *)&warm_msg_t0.block, warm_block_addr(slot, i), sizeof(warm_msg_t0.block));
        crc = warm_crc32(crc, &warm_msg_t0.block, sizeof(warm_msg_t0.block));
    }

    if (ok) {
        aec_warm_flash_header_t h;
        warm_header_fill(&h, seq, crc);
        rtos_qspi_flash_write(qspi_flash_ctx, (const uint8_t *)&h, warm_slot_addr(slot), sizeof(h));
        /* Read back before trusting it (a read also waits for the queued writes) */
        uint32_t check_seq;
        if (warm_slot_valid(slot, &check_seq) && check_seq == seq) {
            warm_slot = slot;
            warm_seq = seq;
            warm_saves_this_boot++;
            warm_last_result = 1;
        } else {
            ok = 0;
            warm_last_result = 3;
        }
    }

    warm_tx(AEC_WARM_MSG_SAVE_DONE, ok, 0);
    warm_rx();
    rtos_printf("AEC warm start: save to slot %d %s\n", slot, ok ? "done" : "failed");
}

static void warm_forget(void)
{
    /* Erasing the header sectors is enough to invalidate both slots */
    for (int s = 0; s < AEC_WARM_SLOTS; s++) {
        rtos_qspi_flash_erase(qspi_flash_ctx, warm_slot_addr(s), AEC_WARM_HEADER_BYTES);
    }
    warm_slot = -1;
    rtos_printf("AEC warm start: saved filters erased\n");
}

static void aec_warm_t0(void *arg)
{
    (void) arg;
    /* Let tile 1's pipeline start: it copies the blocks in between frames */
    vTaskDelay(pdMS_TO_TICKS(1000));
    warm_restore();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(WARM_POLL_MS));
        if (warm_forget_requested) {
            warm_forget_requested = 0;
            warm_forget();
        }
        warm_tx(AEC_WARM_MSG_POLL, 0, 0);
        warm_rx();
        if (warm_msg_t0.hdr.type == AEC_WARM_MSG_STATUS && warm_msg_t0.hdr.flag) {
            warm_save();
        }
    }
}

void audio_pipeline_aec_warm_start_status(uint8_t status[8])
{
    const uint32_t seq = warm_slot >= 0 ? warm_seq : 0;
    status[0] = warm_loaded;
    status[1] = warm_saves_this_boot;
    status[2] = warm_last_result;
    status[3] = (uint8_t)(int8_t)warm_slot;
    memcpy(&status[4], &seq, sizeof(seq));
}

void audio_pipeline_aec_warm_start_forget(void)
{
    warm_forget_requested = 1;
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

    xTaskCreate((TaskFunction_t) aec_warm_t0,
                "aec_warm_t0",
                RTOS_THREAD_STACK_SIZE(aec_warm_t0),
                NULL,
                appconfAEC_WARM_TASK_PRIORITY,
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

#endif /* ON_TILE(0)*/
