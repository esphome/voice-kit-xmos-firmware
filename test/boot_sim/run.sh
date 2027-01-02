#!/usr/bin/env bash
# Boot test of the built firmware in the XMOS simulator (xsim).
#
#   test/boot_sim/run.sh
#
# Run tools/ci/build_firmware.sh first. The test uses these files from dist/:
#   ffva_v<version>.xe            for the factory image with its loader
#   ffva_v<version>_upgrade.bin   the upgrade image
#
# Output, in build/boot_sim/:
#   xsim.log      log of the board models
#   result.txt    result of each check
#   summary.md    the same, for the job summary
#
# The exit status is 0 when all checks pass.
#
# Environment:
#   CONTAINER_RUNTIME   docker or podman. Default: docker if installed, else podman.
set -euo pipefail

# The same image as in tools/ci/build_firmware.sh. The loader in the factory
# image comes from these tools.
BUILDER_IMAGE="ghcr.io/xmos/xcore_builder@sha256:2e3c38d2c493e8d21d6f3a85e7c565d197d766d1b3a631655ec015f835df05c1"
TOOLS_PATH="/XMOS/XTC/15.2.1"

SOURCE_PATH="/build/voice-kit-xmos-firmware"

# Simulated time. The loader starts the firmware after about 43 ms. The first
# audio frame comes out of the pipeline about 44 ms later.
SIM_MS=105

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

if [ -z "${CONTAINER_RUNTIME:-}" ]; then
    if command -v docker > /dev/null; then
        CONTAINER_RUNTIME=docker
    else
        CONTAINER_RUNTIME=podman
    fi
fi

version_field() {
    sed -n "s/^#define APP_VERSION_$1 *\([0-9][0-9]*\).*/\1/p" "$ROOT/src/ffva/src/app_conf.h"
}
VERSION="$(version_field MAJOR).$(version_field MINOR).$(version_field PATCH)"

TEST="$SOURCE_PATH/test/boot_sim"
OUT="$SOURCE_PATH/build/boot_sim"
XE="$SOURCE_PATH/dist/ffva_v$VERSION.xe"
UPGRADE="$SOURCE_PATH/dist/ffva_v${VERSION}_upgrade.bin"

"$CONTAINER_RUNTIME" run --rm \
    -v "$ROOT:$SOURCE_PATH" -w "$SOURCE_PATH" \
    "$BUILDER_IMAGE" bash -c "
        set -euo pipefail
        cd $TOOLS_PATH
        set +u; source SetEnv; set -u
        rm -rf $OUT
        mkdir -p $OUT
        cd $OUT

        for plugin in FlashModel ClockModel I2cHost AudioMonitor; do
            g++ -shared -fPIC -O2 -Wall -I$TOOLS_PATH/include -o \$plugin.so $TEST/\$plugin.cpp
        done

        # The flash content of a device after an update: the loader and the
        # factory image, then the upgrade image at the next sector.
        xflash --quad-spi-clock 50MHz --factory $XE --boot-partition-size 0x100000 -o factory.bin
        cat factory.bin $UPGRADE > flash.bin

        # xsim does not load the .xe file into the memory. The tiles start in
        # the boot ROM, as after a reset, and the boot ROM reads the flash.
        # xsim takes the address of the exception handler from the .xe file,
        # and it stops when a tile gets there. The loader has other code at
        # this address. With the memory check, xsim stops only when the first
        # instruction of the handler (entsp) is there.
        # xsim ends with an error status at the cycle limit.
        xsim --no-load-elves --boot-mode 0 \
            --reset-address 'tile[0]' 0xfff00000 --reset-address 'tile[1]' 0xfff00000 \
            --exception-mem-check 'tile[0]' 0x7740f000 --exception-mem-check 'tile[1]' 0x7740f000 \
            --weak-external-drive --disable-port-warnings \
            --plugin ./FlashModel.so 'tile[0] XS1_PORT_1B XS1_PORT_1C XS1_PORT_4B flash.bin' \
            --plugin ./ClockModel.so 'tile[1] XS1_PORT_1D tile[0] XS1_PORT_1M' \
            --plugin ./I2cHost.so 'tile[0] XS1_PORT_1N XS1_PORT_1O 50000 5000' \
            --plugin ./AudioMonitor.so 'tile[1] XS1_PORT_1G tile[1] XS1_PORT_1C XS1_PORT_1B XS1_PORT_1K tile[0] XS1_PORT_1L XS1_PORT_1P XS1_PORT_1D' \
            --max-cycles $((SIM_MS * 600000)) $XE > xsim.log 2>&1 || true

        status=0
        python3 $TEST/check.py xsim.log \$(stat -c %s factory.bin) \$(stat -c %s $UPGRADE) $VERSION > result.txt || status=\$?
        { echo '## Boot test in the simulator'; echo; echo '~~~'; cat result.txt; echo '~~~'; } > summary.md

        cat result.txt
        if [ \$status -ne 0 ]; then
            echo
            echo 'Log of the board models:'
            cat xsim.log
        fi
        exit \$status
    "
