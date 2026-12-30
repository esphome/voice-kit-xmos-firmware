#define DEBUG_UNIT CONFIGURATION_SERVICER
#ifndef DEBUG_PRINT_ENABLE_CONFIGURATION_SERVICER
#define DEBUG_PRINT_ENABLE_CONFIGURATION_SERVICER 1
#endif
#include "debug_print.h"

#include <stdio.h>
#include <string.h>
#include <platform.h>
#include <xassert.h>
#include <xcore/interrupt.h>

#include "quadflashlib.h"
#include "platform/platform_conf.h"
#include "servicer.h"
#include "configuration_servicer.h"
#include "configuration_common.h"
#include "platform/driver_instances.h"
#include "audio_pipeline.h"

static uint8_t vnr_value = 0;

static enum e_pipeline_processing_stages channel_0_stage = PIPELINE_STAGE_AGC;
static enum e_pipeline_processing_stages channel_1_stage = PIPELINE_STAGE_AEC;
static float aec_ref_gain = 1.0f;
static uint8_t aec_ref_channels = 2;
static uint8_t agc_loss_control = 0;

/* The maximum gain of lib_agc's ASR profile */
#define AGC_GAIN_MAX (1000.0f)

static float agc_min_gain = 0.0f;
static uint8_t agc_adapt = 1;
static uint8_t mic_cleaner = 0;

#if ON_TILE(FLASH_TILE_NO)

#define FLASH_COMMAND_READ_STATUS_1 (0x05)
#define FLASH_COMMAND_READ_STATUS_2 (0x35)
#define FLASH_COMMAND_READ_ID       (0x9F)
#define FLASH_ID_LEN                (3)
#define FLASH_STATUS_PAYLOAD_LEN    (1 + 2 + FLASH_ID_LEN)

// Sends one read command to the flash. The flash driver masks the interrupts
// for each transfer in the same way.
static int flash_read_command(unsigned int command, uint8_t *data, size_t len)
{
    int ret;

    interrupt_mask_all();
    ret = fl_command(command, NULL, 0, data, len);
    interrupt_unmask_all();
    return ret;
}

// Reads status registers 1 and 2 and the JEDEC ID of the flash. It sends only
// read commands. A write command on this path can stop the boot of the device:
// the quad enable bit is in status register 2.
static control_ret_t flash_status_read(uint8_t *payload, size_t payload_len)
{
    uint32_t dummy = 0;
    int failed = 0;

    if (payload_len != FLASH_STATUS_PAYLOAD_LEN)
    {
        return SERVICER_WRONG_COMMAND_LEN;
    }

    // The flash library is not safe for calls from two tasks. The lock keeps
    // new operations out of the queue of the flash task. The read returns
    // when the flash task has completed all earlier operations. The flash
    // task then waits, and the library is connected.
    rtos_qspi_flash_lock(qspi_flash_ctx);
    rtos_qspi_flash_read(qspi_flash_ctx, (uint8_t *) &dummy, 0, sizeof(dummy));
    failed |= flash_read_command(FLASH_COMMAND_READ_STATUS_1, &payload[1], 1);
    failed |= flash_read_command(FLASH_COMMAND_READ_STATUS_2, &payload[2], 1);
    failed |= flash_read_command(FLASH_COMMAND_READ_ID, &payload[3], FLASH_ID_LEN);
    rtos_qspi_flash_unlock(qspi_flash_ctx);

    return failed ? CONTROL_ERROR : CONTROL_SUCCESS;
}

#endif /* ON_TILE(FLASH_TILE_NO) */

void configuration_servicer_init(servicer_t *servicer)
{
    // Servicer resource info
    static control_resource_info_t cfg_res_info[NUM_RESOURCES_CONFIGURATION_SERVICER];

    memset(servicer, 0, sizeof(servicer_t));
    servicer->id = CONFIGURATION_SERVICER_RESID;
    servicer->start_io = 0;
    servicer->num_resources = NUM_RESOURCES_CONFIGURATION_SERVICER;

    servicer->res_info = &cfg_res_info[0];
    // Servicer resource
    servicer->res_info[0].resource = CONFIGURATION_SERVICER_RESID;
    servicer->res_info[0].command_map.num_commands = NUM_CONFIGURATION_SERVICER_RESID_CMDS;
    servicer->res_info[0].command_map.commands = configuration_servicer_resid_cmd_map;
}

void configuration_servicer(void *args) {
    device_control_servicer_t servicer_ctx;

    servicer_t *servicer = (servicer_t*)args;
    xassert(servicer != NULL);

    control_resid_t *resources = (control_resid_t*)pvPortMalloc(servicer->num_resources * sizeof(control_resid_t));
    for(int i=0; i<servicer->num_resources; i++)
    {
        resources[i] = servicer->res_info[i].resource;
    }

    control_ret_t dc_ret;
    // rtos_printf("Calling device_control_servicer_register(), servicer ID %d, on tile %d, core %d.\n", servicer->id, THIS_XCORE_TILE, rtos_core_id_get());

    dc_ret = device_control_servicer_register(&servicer_ctx,
                                            device_control_ctxs,
                                            1,
                                            resources, servicer->num_resources);
    // rtos_printf("Out of device_control_servicer_register(), servicer ID %d, on tile %d. servicer_ctx address = 0x%x\n", servicer->id, THIS_XCORE_TILE, &servicer_ctx);

    vPortFree(resources);

    for(;;){
        device_control_servicer_cmd_recv(&servicer_ctx, configuration_servicer_read_cmd, configuration_servicer_write_cmd, servicer, RTOS_OSAL_WAIT_FOREVER);
    }
}

control_ret_t configuration_servicer_read_cmd(control_resource_info_t *res_info, control_cmd_t cmd, uint8_t *payload, size_t payload_len)
{
    control_ret_t ret = CONTROL_SUCCESS;
    uint8_t cmd_id = CONTROL_CMD_CLEAR_READ(cmd);
    int32_t value_i32 = 0;
    float value_f = 0.0;
    uint8_t gpio_val;

    memset(payload, 0, payload_len);

    // rtos_printf("configuration_servicer_read_cmd, cmd_id: %d.\n", cmd_id);

    // For read commands, payload[0] is reserved from status.
    switch (cmd_id)
    {
        case CONFIGURATION_SERVICER_RESID_VNR_VALUE:
        {
            // rtos_printf("CONFIGURATION_SERVICER_RESID_VNR\n");
            if (payload_len >= 1 + sizeof(vnr_value))
            {
                payload[0] = 0;
                payload[1] = vnr_value;
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_CHANNEL_0_STAGE:
        {
            if (payload_len >= 2)
            {
                payload[0] = 0;
                payload[1] = channel_0_stage;
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_CHANNEL_1_STAGE:
        {
            if (payload_len >= 2)
            {
                payload[0] = 0;
                payload[1] = channel_1_stage;
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AEC_REF_GAIN:
        {
            if (payload_len >= 1 + sizeof(aec_ref_gain))
            {
                payload[0] = 0;
                memcpy(&payload[1], &aec_ref_gain, sizeof(aec_ref_gain));
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AEC_REF_CHANNELS:
        {
            if (payload_len == 1 + sizeof(aec_ref_channels))
            {
                payload[0] = 0;
                payload[1] = aec_ref_channels;
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
#if ON_TILE(FLASH_TILE_NO)
        case CONFIGURATION_SERVICER_RESID_FLASH_STATUS:
        {
            ret = flash_status_read(payload, payload_len);
            payload[0] = ret;
        }
        break;
#endif
        case CONFIGURATION_SERVICER_RESID_AGC_MODE:
        {
            if (payload_len >= 1 + 16)
            {
                payload[0] = 0;
                audio_pipeline_agc_status(&payload[1]);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_MIN_GAIN:
        {
            if (payload_len == 1 + sizeof(agc_min_gain))
            {
                payload[0] = 0;
                memcpy(&payload[1], &agc_min_gain, sizeof(agc_min_gain));
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_ADAPT:
        {
            if (payload_len == 1 + sizeof(agc_adapt))
            {
                payload[0] = 0;
                payload[1] = agc_adapt;
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_LOSS_CONTROL:
        {
            if (payload_len == 1 + sizeof(agc_loss_control))
            {
                payload[0] = 0;
                payload[1] = agc_loss_control;
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_MIC_CLEANER:
        {
            if (payload_len == 1 + sizeof(mic_cleaner))
            {
                payload[0] = 0;
                payload[1] = mic_cleaner;
            }
            else
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
                payload[0] = ret;
            }
        }
        break;
        default:
        {
            // rtos_printf("CONFIGURATION_SERVICER UNHANDLED COMMAND!!!\n");
            ret = CONTROL_BAD_COMMAND;
            payload[0] = ret;
        }
        break;
    }

    return ret;
}

control_ret_t configuration_servicer_write_cmd(control_resource_info_t *res_info, control_cmd_t cmd, const uint8_t *payload, size_t payload_len)
{
    control_ret_t ret = CONTROL_SUCCESS;
    uint32_t val;

    uint8_t cmd_id = CONTROL_CMD_CLEAR_READ(cmd);
    // rtos_printf("configuration_servicer_write_cmd cmd_id %d.\n", cmd_id);

    switch (cmd_id)
    {
        case CONFIGURATION_SERVICER_RESID_CHANNEL_0_STAGE:
        {
            if (payload_len != 1)
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
            }
            else if (payload[0] > PIPELINE_STAGE_AGC)
            {
                ret = SERVICER_WRONG_PAYLOAD;
            }
            else
            {
                channel_0_stage = payload[0];
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_CHANNEL_1_STAGE:
        {
            if (payload_len != 1)
            {
                ret = SERVICER_WRONG_COMMAND_LEN;
            }
            else if (payload[0] > PIPELINE_STAGE_AGC)
            {
                ret = SERVICER_WRONG_PAYLOAD;
            }
            else
            {
                channel_1_stage = payload[0];
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AEC_REF_GAIN:
        {
            if (payload_len == sizeof(float))
            {
                float gain;
                memcpy(&gain, payload, sizeof(gain));
                if (gain >= 0.0f && gain <= 127.0f)  /* false for NaN */
                {
                    aec_ref_gain = gain;
                    audio_pipeline_set_aec_ref_gain(gain);
                }
                else
                {
                    ret = CONTROL_DATA_LENGTH_ERROR;
                }
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AEC_REF_CHANNELS:
        {
            if (payload_len == 1 && (payload[0] == 1 || payload[0] == 2))
            {
                aec_ref_channels = payload[0];
                audio_pipeline_set_aec_ref_channels(payload[0]);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_MODE:
        {
            if (payload_len == 16 && payload[0] <= 1)
            {
                audio_pipeline_set_agc_mode(payload[0]);
                if (payload[1] == 1)
                {
                    audio_pipeline_agc_reset();
                }
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_MIN_GAIN:
        {
            float gain = -1.0f;  /* out of range, for a wrong length */
            if (payload_len == sizeof(gain))
            {
                memcpy(&gain, payload, sizeof(gain));
            }
            if (gain >= 0.0f && gain <= AGC_GAIN_MAX)  /* false for NaN */
            {
                agc_min_gain = gain;
                audio_pipeline_set_agc_min_gain(gain);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_ADAPT:
        {
            if (payload_len == 1 && payload[0] <= 1)
            {
                agc_adapt = payload[0];
                audio_pipeline_set_agc_adapt(payload[0]);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_GAIN:
        {
            float gain = 0.0f;  /* out of range, for a wrong length */
            if (payload_len == sizeof(gain))
            {
                memcpy(&gain, payload, sizeof(gain));
            }
            /* Not 0: the AGC changes its gain by a factor, so it cannot leave 0 */
            if (gain > 0.0f && gain <= AGC_GAIN_MAX)  /* false for NaN */
            {
                audio_pipeline_set_agc_gain(gain);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_AGC_LOSS_CONTROL:
        {
            if (payload_len == 1 && payload[0] <= 1)
            {
                agc_loss_control = payload[0];
                audio_pipeline_set_agc_loss_control(payload[0]);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_MIC_CLEANER:
        {
            if (payload_len == 1 && payload[0] <= 1)
            {
                mic_cleaner = payload[0];
                audio_pipeline_set_mic_cleaner(payload[0]);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        case CONFIGURATION_SERVICER_RESID_MIC_CLEANER_HOLD:
        {
            if (payload_len == 1 && payload[0] <= 1)
            {
                audio_pipeline_set_mic_cleaner_hold(payload[0]);
            }
            else
            {
                ret = CONTROL_DATA_LENGTH_ERROR;
            }
        }
        break;
        default:
        {
            // rtos_printf("CONFIGURATION_SERVICER UNHANDLED COMMAND!!!\n");
            ret = CONTROL_BAD_COMMAND;
        }
        break;
    }

    return ret;
}

void configuration_push_vnr_value(int value)
{
    if (value > 100) value = 100;
    if (value < 0) value = 0;
    vnr_value = value;
}

enum e_pipeline_processing_stages configuration_get_channel_0_stage()
{
    return channel_0_stage;
}

enum e_pipeline_processing_stages configuration_get_channel_1_stage()
{
    return channel_1_stage;
}

void configuration_read(uint8_t zone)
{
    // configuration_t c;

    // configuration_read_from_flash(zone, )
}