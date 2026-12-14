// AEC warm start: the main AEC filter is saved to flash once it has converged, and
// loaded back at boot, so the first playback after a reboot is cancelled from the
// first frame instead of after 1-7 s.
//
// Tile 1 (audio_pipeline_t1.c) owns the filter; tile 0 (audio_pipeline_t0.c) owns
// the flash. Tile 0 starts every exchange and tile 1 only replies, on separate
// intertile ports. The intertile link is shared with the audio frames, and a
// message nobody is waiting for would block it, so neither side ever sends
// anything the other isn't already waiting for.
//
//   tile 0 -> tile 1 (appconfAEC_WARM_T1_PORT)   tile 1 -> tile 0 (appconfAEC_WARM_T0_PORT)
//   RESTORE index + block                        ACK      (block copied into the filter)
//   RESTORE_DONE ok                              ACK
//   POLL                                         STATUS   flag = filter worth saving
//   FETCH index                                  BLOCK    index + block, flag = abort
//   SAVE_DONE ok                                 ACK
//
// Tile 1 copies blocks in and out of the filter between frames, in its AEC stage,
// one block per frame (15 ms).
#pragma once

#include <stdint.h>
#include "aec_defines.h"
#include "xmath/xmath.h"
#include "audio_pipeline_dsp.h"

#define AEC_WARM_BLOCKS (AEC_MAX_Y_CHANNELS * AEC_MAX_X_CHANNELS * AEC_MAIN_FILTER_PHASES)

enum {
    AEC_WARM_MSG_RESTORE = 1,
    AEC_WARM_MSG_RESTORE_DONE,
    AEC_WARM_MSG_POLL,
    AEC_WARM_MSG_FETCH,
    AEC_WARM_MSG_SAVE_DONE,
    AEC_WARM_MSG_ACK,
    AEC_WARM_MSG_STATUS,
    AEC_WARM_MSG_BLOCK,
};

typedef struct {
    uint8_t type;
    uint8_t flag;
    uint16_t index;
} aec_warm_msg_hdr_t;

/* One phase of the main filter for one mic and one reference: H_hat[y][x * phases + p] */
typedef struct {
    int32_t exp;
    uint32_t hr;
    complex_s32_t data[AEC_FD_FRAME_LENGTH];
} aec_warm_block_t;

typedef struct {
    aec_warm_msg_hdr_t hdr;
    aec_warm_block_t block;
} aec_warm_msg_t;

/* Save policy, evaluated by tile 1 every frame. A frame counts towards a save when the
 * reference is playing and the main filter's ERLE on every mic is at least
 * AEC_WARM_ERLE_DB. */
#define AEC_WARM_ERLE_DB              (12.0f)
/* About -50 dBFS RMS: the EMA energies are sums of squares over a 240-sample frame */
#define AEC_WARM_REF_ACTIVE_ENERGY    (240.0f * 1e-5f)
/* 3 s of such frames */
#define AEC_WARM_GOOD_FRAMES          (200)
/* After the first save of each boot, at most one save an hour */
#ifndef AEC_WARM_SAVE_INTERVAL_FRAMES
#define AEC_WARM_SAVE_INTERVAL_FRAMES (3600u * 16000u / AEC_FRAME_ADVANCE)
#endif

/* Flash layout: two slots at the very end of the flash, in the data partition, which
 * firmware upgrades (DFU alt 1) never write. Each slot is a header sector followed
 * by the blocks. The newest slot that checks out is loaded; a save goes to the
 * other slot, header last, so a failed or interrupted save leaves the previous
 * filter in place. */
#define AEC_WARM_SLOT_BYTES     (128u * 1024u)
#define AEC_WARM_SLOTS          (2)
#define AEC_WARM_HEADER_BYTES   (4096u)
#define AEC_WARM_DATA_BYTES     (AEC_WARM_BLOCKS * sizeof(aec_warm_block_t))
#define AEC_WARM_MAGIC          (0x46434541u) /* "AECF" */
#define AEC_WARM_VERSION        (1u)

_Static_assert(AEC_WARM_HEADER_BYTES + AEC_WARM_DATA_BYTES <= AEC_WARM_SLOT_BYTES, "AEC filter doesn't fit its flash slot");

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t seq;           /* higher is newer */
    uint16_t num_y;
    uint16_t num_x;
    uint16_t num_phases;
    uint16_t fd_len;
    uint32_t block_bytes;
    int32_t mic_delay_ms;   /* the filter only fits the delay it was learned with */
    uint32_t data_crc;      /* CRC-32 of the blocks */
    uint32_t header_crc;    /* CRC-32 of everything above */
} aec_warm_flash_header_t;
