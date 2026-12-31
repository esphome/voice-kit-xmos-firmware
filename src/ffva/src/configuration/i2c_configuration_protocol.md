## ReSpeaker I2C Configuration Protocol

This document is intended to help you use a I2C master device to talk to ReSpeaker, which works as a I2C slave device.

### Configuration Command Overview

The configuration resource has the ID 241.

| Command | Name | Access | Payload |
| --- | --- | --- | --- |
| 0x51 | AEC reference channels | read, write | uint8, 1 for the mean of left and right, 2 for separate channels (default). A change resets the echo canceller. |
| 0x53 | AGC gain floor | read, write | float32, 0 to 1000. Default: 0 |
| 0x54 | AGC adapt | read, write | uint8, 0 or 1. Default: 1 |
| 0x55 | AGC gain | write | float32, above 0 to 1000 |
| 0x56 | AGC loss control | read, write | uint8, 0 or 1. Default: 0 |
| 0x5B | Two-microphone filter | read, write | uint8, 0 for off (default), 1 for on |
| 0x5F | Hold the filter coefficients | write | uint8, 1 to start a hold while the filter is on, 0 to release it. A hold has no time limit |
| 0x60 | Flash status | read | 5 bytes: status register 1, status register 2, JEDEC ID (3 bytes) |

The flash status command sends only read commands to the flash (0x05, 0x35, 0x9F). It waits until the flash task has completed its operations, so do not send it during a DFU download. The quad enable bit is bit 1 of status register 2.

A float32 is an IEEE 754 single in little-endian byte order. A gain is a linear factor. The AGC starts with a gain of 500 and has a maximum gain of 1000.

The AGC commands change the AGC from its next audio frame (15 ms). The device ignores a write with an incorrect length or a value out of range.

- AGC gain floor: the gain of the AGC does not go below this value. This is also true while AGC adapt is 0. A gain below the floor goes up to the floor.
- AGC adapt: with 0, the AGC keeps its gain and does not adapt it. With 1, the AGC adapts its gain.
- AGC gain: sets the gain one time. While AGC adapt is 1, the AGC then adapts the gain from this value. Read the gain with the AGC mode command (0x52).

The AGC reset of the AGC mode command sets the gain back to 500. It does not change the AGC gain floor and AGC adapt.

AGC loss control 1 turns on the residual echo suppressor of the AGC, from the next audio frame (15 ms). The AGC then decreases its output while the speaker plays and nobody speaks (factor 0.01), during speech with playback (factor 0.25) and in silence (factor 0.05). It increases its gain only during near-end speech without playback. The values are those of the `AGC_PROFILE_XCV_COMMS` profile of `lib_voice`. The suppressor can cut the start of speech during playback, so turn it on only for a session. The device ignores a write with an incorrect length or a value out of range. The AGC reset of the AGC mode command (0x52) does not change AGC loss control.

A read gives its status in the first byte, before the payload. A read with an incorrect length gives the status `SERVICER_WRONG_COMMAND_LEN` (66).


### DFU Command Overview


### Reading I2C Register


### Writing I2C Register


