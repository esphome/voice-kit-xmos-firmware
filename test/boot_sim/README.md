# Boot test in the simulator

The ESP32 writes a new firmware to the flash of the XMOS chip. An image that has a correct checksum but does not start makes the chip unusable, and the ESP32 cannot repair it. This test starts the built image in the XMOS simulator `xsim`, on the path that a device uses: boot ROM, loader, upgrade image.

## Run

```bash
tools/ci/build_firmware.sh
test/boot_sim/run.sh
```

The test needs docker or podman, and no XMOS account. It simulates 105 ms and takes about 5 minutes.

## What it does

1. It makes the flash content of a device after an update. `xflash` makes the loader and a factory image from the `.xe` file. The upgrade image from the build comes after them, at the next sector.
2. `xsim` starts the two tiles in the boot ROM. It does not load the `.xe` file into the memory. The boot ROM reads the loader from the flash model. The loader checks the upgrade image and starts it.
3. Four `xsim` plugins are the board:
   - `FlashModel.cpp`: the QSPI flash. It logs each command.
   - `ClockModel.cpp`: the master clock. `xsim` does not model the output of the application PLL.
   - `I2cHost.cpp`: the ESP32. It reads the firmware version, as the ESP32 does after an update.
   - `AudioMonitor.cpp`: it watches the microphone clock and the two I2S outputs to the ESP32.
4. `check.py` reads the log of the plugins.

## Checks

| Check | Passes when |
|---|---|
| The simulation runs to the end | `xsim` stops at the cycle limit. It stops earlier when a tile has an exception. |
| The loader starts the upgrade image | The loader reads the full upgrade image, and no more than the head of the factory image. |
| Tile 0 reads the ID of the flash | The flash gets the command `9F`. Only the start code of the firmware sends it. |
| The flash gets only read commands | Each command is one that the flash model answers. A write enable (`06`) or a status register write (`01`) fails the test. |
| Tile 0 answers the version on I2C | The version from `DFU_GETVERSION` is the version in `app_conf.h`. |
| Tile 1 drives the microphone clock | The PDM clock pin changes. |
| Audio frames come out of I2S1, the AEC output | The samples on the data output of the speaker bus change. |
| Audio frames come out of I2S2 | The samples on the microphone bus change. |

The last check shows that audio goes through the pipeline on both tiles. The microphone data pin is not driven, so the microphones give a constant level. The microphone filter makes a slow change from it. Until the first frame comes out of the pipeline, the I2S output repeats one value.

## Limits

- The flash model always has the quad enable bit on and is never busy. It does not model erase and program.
- The factory image and its loader come from the same build as the upgrade image. A device has an older factory image.
- The test does not model the analog parts, the USB PHY or the timing of a real flash.
