#pragma once

#include "servicer.h"

#define CONFIGURATION_SERVICER_RESID                    (241)
#define NUM_RESOURCES_CONFIGURATION_SERVICER            (1) // Configuration servicer

#define CONFIGURATION_SERVICER_RESID_VNR_VALUE          0x00

#define CONFIGURATION_SERVICER_RESID_CHANNEL_0_STAGE    0x30
#define CONFIGURATION_SERVICER_RESID_CHANNEL_1_STAGE    0x40
/* AEC reference gain: float32, little-endian, linear (see audio_pipeline_set_aec_ref_gain()) */
#define CONFIGURATION_SERVICER_RESID_AEC_REF_GAIN       0x50
/* AEC reference channels: 2 (the default) = left and right, 1 = one channel with the mean
 * of both (see audio_pipeline_set_aec_ref_channels()) */
#define CONFIGURATION_SERVICER_RESID_AEC_REF_CHANNELS   0x51

/* AGC mode, 16 bytes. Write: byte 0 is the mode, 0 = lib_agc as it is, 1 = hold
 * (see audio_pipeline_set_agc_mode()); byte 1 = 1 also resets the AGC (see
 * audio_pipeline_agc_reset()); the rest is ignored. Read: the status (see
 * audio_pipeline_agc_status()). */
#define CONFIGURATION_SERVICER_RESID_AGC_MODE           0x52
/* AGC gain floor: float32, little-endian, linear, 0 to 1000 (see audio_pipeline_set_agc_min_gain()) */
#define CONFIGURATION_SERVICER_RESID_AGC_MIN_GAIN       0x53
/* AGC adapt: 1 = the AGC adapts its gain, 0 = the gain stays (see audio_pipeline_set_agc_adapt()) */
#define CONFIGURATION_SERVICER_RESID_AGC_ADAPT          0x54
/* AGC gain: float32, little-endian, linear, above 0 to 1000 (see audio_pipeline_set_agc_gain()).
 * Write only: the AGC mode status has the gain. */
#define CONFIGURATION_SERVICER_RESID_AGC_GAIN           0x55
/* AGC loss control: 1 = on, 0 = off (see audio_pipeline_set_agc_loss_control()) */
#define CONFIGURATION_SERVICER_RESID_AGC_LOSS_CONTROL   0x56
/* Two microphone canceller: 1 = on, 0 = off (see audio_pipeline_set_mic_cleaner()) */
#define CONFIGURATION_SERVICER_RESID_MIC_CLEANER        0x5B
/* Hold of the two microphone canceller: 1 = start a hold or start its time limit again,
 * 0 = release (see audio_pipeline_set_mic_cleaner_hold()). Write only. */
#define CONFIGURATION_SERVICER_RESID_MIC_CLEANER_HOLD   0x5F

// Read only.
#define CONFIGURATION_SERVICER_RESID_FLASH_STATUS       0x60

// The servicer does not use the command map. The map does not have the flash status command.
#define NUM_CONFIGURATION_SERVICER_RESID_CMDS           12

static control_cmd_info_t configuration_servicer_resid_cmd_map[] =
{
    { CONFIGURATION_SERVICER_RESID_VNR_VALUE, 1, sizeof(uint8_t), CMD_READ_ONLY },
    { CONFIGURATION_SERVICER_RESID_CHANNEL_0_STAGE, 1, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_CHANNEL_1_STAGE, 1, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_AEC_REF_GAIN, 4, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_AEC_REF_CHANNELS, 1, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_AGC_MODE, 16, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_AGC_MIN_GAIN, 4, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_AGC_ADAPT, 1, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_AGC_GAIN, 4, sizeof(uint8_t), CMD_WRITE_ONLY },
    { CONFIGURATION_SERVICER_RESID_AGC_LOSS_CONTROL, 1, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_MIC_CLEANER, 1, sizeof(uint8_t), CMD_READ_WRITE },
    { CONFIGURATION_SERVICER_RESID_MIC_CLEANER_HOLD, 1, sizeof(uint8_t), CMD_WRITE_ONLY },
};

enum e_pipeline_processing_stages
{
    PIPELINE_STAGE_NONE = 0,
    PIPELINE_STAGE_AEC = 1,
    PIPELINE_STAGE_IC = 2,
    PIPELINE_STAGE_NS = 3,
    PIPELINE_STAGE_AGC = 4,
};
// typedef struct {
//     uint8_t hdr;
//     uint8_t resid;
//     uint8_t reg;
//     uint8_t crc8;
//     uint8_t data[4];
// } configuration_data_t;

// static configuration_data_t configuration_data_map[] = 
// {
//     { 0xA5, CONFIGURATION_SERVICER_RESID, CONFIGURATION_SERVICER_RESID_LINEOUT_VOLUME, 0, 0, 0, 0, 0},
//     { 0xA5, CONFIGURATION_SERVICER_RESID, CONFIGURATION_SERVICER_RESID_HEADPHONE_VOLUME, 0, 0, 0, 0, 0},
// };

void configuration_servicer(void *args);

void configuration_servicer_init(servicer_t *servicer);

control_ret_t configuration_servicer_read_cmd(control_resource_info_t *res_info, control_cmd_t cmd, uint8_t *payload, size_t payload_len);

control_ret_t configuration_servicer_write_cmd(control_resource_info_t *res_info, control_cmd_t cmd, const uint8_t *payload, size_t payload_len);

void configuration_push_vnr_value(int value);

enum e_pipeline_processing_stages configuration_get_channel_0_stage();
enum e_pipeline_processing_stages configuration_get_channel_1_stage();