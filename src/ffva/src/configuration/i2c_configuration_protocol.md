## ReSpeaker I2C Configuration Protocol

This document is intended to help you use a I2C master device to talk to ReSpeaker, which works as a I2C slave device.

### Configuration Command Overview

The configuration resource has the ID 241.

| Command | Name | Access | Payload |
| --- | --- | --- | --- |
| 0x56 | AGC loss control | read, write | uint8, 0 or 1. Default: 0 |
| 0x60 | Flash status | read | 5 bytes: status register 1, status register 2, JEDEC ID (3 bytes) |

The flash status command sends only read commands to the flash (0x05, 0x35, 0x9F). It waits until the flash task has completed its operations, so do not send it during a DFU download. The quad enable bit is bit 1 of status register 2.

AGC loss control 1 turns on the residual echo suppressor of the AGC, from the next audio frame (15 ms). The AGC then decreases its output while the speaker plays and nobody speaks (factor 0.022) and in silence (factor 0.1). It increases its gain only during near-end speech without playback. The values are those of the `AGC_PROFILE_COMMS` profile of lib_agc. The suppressor can cut the start of speech during playback, so turn it on only for a session. The device ignores a write with an incorrect length or a value out of range. The AGC reset of the AGC mode command (0x52) does not change AGC loss control.

A read gives its status in the first byte, before the payload. A read with an incorrect length gives the status `SERVICER_WRONG_COMMAND_LEN` (66).


### DFU Command Overview


### Reading I2C Register


### Writing I2C Register


