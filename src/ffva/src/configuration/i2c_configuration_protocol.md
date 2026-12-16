## ReSpeaker I2C Configuration Protocol

This document is intended to help you use a I2C master device to talk to ReSpeaker, which works as a I2C slave device.

### Configuration Command Overview

The configuration resource has the ID 241.

| Command | Name | Access | Payload |
| --- | --- | --- | --- |
| 0x60 | Flash status | read | 5 bytes: status register 1, status register 2, JEDEC ID (3 bytes) |

The flash status command sends only read commands to the flash (0x05, 0x35, 0x9F). It waits until the flash task has completed its operations, so do not send it during a DFU download. The quad enable bit is bit 1 of status register 2.

A read gives its status in the first byte, before the payload. A read with an incorrect length gives the status `SERVICER_WRONG_COMMAND_LEN` (66).


### DFU Command Overview


### Reading I2C Register


### Writing I2C Register


