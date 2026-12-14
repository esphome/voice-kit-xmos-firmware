// Copyright 2022-2023 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

#ifndef AUDIO_PIPELINE_H_
#define AUDIO_PIPELINE_H_

#include <stdint.h>
#include "app_conf.h"

#define AUDIO_PIPELINE_DONT_FREE_FRAME 0
#define AUDIO_PIPELINE_FREE_FRAME      1

void audio_pipeline_init(
        void *input_app_data,
        void *output_app_data);

void audio_pipeline_input(
        void *input_app_data,
        int32_t **input_audio_frames,
        size_t ch_count,
        size_t frame_count);

int audio_pipeline_output(
        void *output_app_data,
        int32_t **output_audio_frames,
        size_t ch_count,
        size_t frame_count);

/**
 * Sets the gain between the AEC reference and what the speaker plays, such as the
 * DAC's digital volume, which is applied after the reference is tapped. The AEC
 * reference is scaled by it (with saturation, like the DAC's own clipping), so the
 * echo canceller doesn't have to re-converge when the volume changes. 0 while the
 * DAC is muted; 1 (the default) leaves the reference as received.
 *
 * Call it on the device control tile; it takes effect on the AEC's tile.
 */
void audio_pipeline_set_aec_ref_gain(float gain);

/**
 * AEC warm start status, 8 bytes:
 *   [0] 1 if a saved filter was loaded at boot
 *   [1] saves since boot
 *   [2] last save: 0 none, 1 saved, 2 abandoned (filter changed mid-save), 3 flash error
 *   [3] flash slot of the newest saved filter, or -1 (0xFF) for none
 *   [4..7] its sequence number, uint32 little-endian (0 for none)
 *
 * Call it on the flash tile (tile 0, as is the device control tile).
 */
void audio_pipeline_aec_warm_start_status(uint8_t status[8]);

/**
 * Erases the saved AEC filters, so the next boot starts from a zero filter. The
 * filter in use is kept until then, and is saved again once it qualifies.
 */
void audio_pipeline_aec_warm_start_forget(void);

#endif /* AUDIO_PIPELINE_H_ */
