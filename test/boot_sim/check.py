"""Check the log of a boot in the simulator. Print one line for each check.

    check.py <xsim log> <offset of the upgrade image in the flash> <size of the upgrade image> <firmware version>

The exit status is 0 when all checks pass.
"""

import re
import sys

# The commands that the flash model answers. All of them only read.
READ_COMMANDS = {"0B", "EB", "5A", "9F", "05", "35"}
JEDEC_ID_COMMAND = "9F"

# A sector. The firmware reads less than this from the head of each image.
HEAD_BYTES = 4096

# The clock has 6144 changes in each millisecond.
MIN_PDM_CLOCK_CHANGES = 1000
# The I2S outputs repeat one value until the first audio frame comes out of
# the pipeline. 16 different frames are 1 ms of audio.
MIN_DIFFERENT_I2S_FRAMES = 16


def main():
    log_path, upgrade_offset, upgrade_size, version = sys.argv[1:]
    upgrade_offset = int(upgrade_offset)
    upgrade_size = int(upgrade_size)
    with open(log_path, errors="replace") as log_file:
        log = log_file.read()

    flash = re.findall(r"^FLASH (\S+) cmd=(\w\w) in=(\w*) out=(\d+)$", log, re.M)
    upgrade_bytes = factory_bytes = 0
    for _, command, data, count in flash:
        if command in ("0B", "EB"):
            address = int(data[:6], 16)
            if 0 < address < upgrade_offset:
                factory_bytes += int(count)
            elif upgrade_offset <= address < upgrade_offset + upgrade_size:
                upgrade_bytes += int(count)
    id_times = [float(time) for time, command, _, _ in flash if command == JEDEC_ID_COMMAND]
    others = [f"{command} {data}".strip() for _, command, data, _ in flash if command not in READ_COMMANDS]
    i2c = re.findall(r"^I2C (\S+) status=0 version=(\S+)$", log, re.M)
    pdm = re.search(r"^PDM clock_changes=(\d+)$", log, re.M)
    i2s1 = re.search(r"^I2S1 frames=(\d+) different=(\d+)$", log, re.M)
    i2s2 = re.search(r"^I2S2 frames=(\d+) different=(\d+)$", log, re.M)
    messages = [line for line in log.splitlines() if not re.match(r"FLASH |I2C |PDM |I2S[12] |WARNING: ", line)]

    checks = [
        (
            "The simulation runs to the end",
            any("maximum cycles reached" in line for line in messages),
            "; ".join(messages[-3:]),
        ),
        (
            "The loader starts the upgrade image",
            upgrade_bytes >= upgrade_size - HEAD_BYTES and factory_bytes < HEAD_BYTES,
            f"{upgrade_bytes} bytes read from the upgrade image, {factory_bytes} from the factory image",
        ),
        (
            "Tile 0 reads the ID of the flash",
            bool(id_times),
            f"at {id_times[0] / 1000:.1f} ms" if id_times else "no command 9F",
        ),
        (
            "The flash gets only read commands",
            bool(flash) and not others,
            f"{len(flash)} commands, " + (f"{len(others)} are not read commands: " + ", ".join(others[:6]) if others else "all are read commands"),
        ),
        (
            f"Tile 0 answers the version {version} on I2C",
            bool(i2c) and i2c[-1][1] == version,
            f"version {i2c[-1][1]} at {float(i2c[-1][0]) / 1000:.1f} ms" if i2c else "no answer",
        ),
        (
            "Tile 1 drives the microphone clock",
            bool(pdm) and int(pdm.group(1)) >= MIN_PDM_CLOCK_CHANGES,
            f"{pdm.group(1)} changes" if pdm else "no result",
        ),
        *(
            (
                f"Audio frames come out of {name}",
                bool(i2s) and int(i2s.group(2)) >= MIN_DIFFERENT_I2S_FRAMES,
                f"{i2s.group(2)} of {i2s.group(1)} frames differ from the frame before" if i2s else "no result",
            )
            for name, i2s in (("I2S1, the AEC output", i2s1), ("I2S2", i2s2))
        ),
    ]

    for name, passed, detail in checks:
        print(f"{'PASS' if passed else 'FAIL'}  {name}: {detail}")
    failed = sum(not passed for _, passed, _ in checks)
    print()
    print(f"Boot test: {'FAIL' if failed else 'PASS'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
