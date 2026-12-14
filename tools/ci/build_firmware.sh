#!/usr/bin/env bash
# Build the Voice PE firmware in the pinned builder image.
#
#   tools/ci/build_firmware.sh
#
# Output, in dist/:
#   ffva_v<version>_upgrade.bin   upgrade image for the I2C and USB update
#   ffva_v<version>.xe            both tiles, for xflash and xgdb
#   ffva_v<version>_tile<n>.xe    one tile, with the symbols of that tile
#   md5sums.txt
#   memory_report.txt
#   summary.md
#
# Environment:
#   CONTAINER_RUNTIME   docker or podman. Default: docker if installed, else podman.
#   JOBS                parallel make jobs. Default: all processors.
#
# The image holds the absolute path of each source file and of the tool
# headers, in the assert messages. XTC 15.2.1 has no option to map these paths.
# So the build always runs at the same two paths inside the container, and the
# image does not depend on where the checkout is.
#
# The two paths are the ones of the v1.3.1 release build. A build of the v1.3.1
# sources then gives the release image, except for the order of two constant
# sections on tile 1.
#
# Only the upgrade image is the same in each build. The .xe files also hold
# symbol names that the tools make from random temporary file names.
set -euo pipefail

# Tag v3.0.0, XTC 15.2.1. Later builder images have XTC 15.3.0, which does not
# build the FreeRTOS port of the pinned fwk_rtos.
BUILDER_IMAGE="ghcr.io/xmos/xcore_builder@sha256:2e3c38d2c493e8d21d6f3a85e7c565d197d766d1b3a631655ec015f835df05c1"
BUILDER_TOOLS_PATH="/XMOS/XTC/15.2.1"

SOURCE_PATH="/Users/kburzinski/Development/Embedded/Xmos/projects/esphome/voice-kit-xmos-firmware"
TOOLS_PATH="/Applications/XMOS_XTC_15.2.1"

TARGET="example_ffva_int_fixed_delay"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
JOBS="${JOBS:-$(nproc)}"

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

# The build applies this patch with git when the flag file is absent. Git does
# not find the repository at the path inside the container when the checkout
# is a worktree. So apply the patch here.
TFLITE="$ROOT/modules/inferencing/lib_tflite_micro"
if [ ! -f "$TFLITE/patched.flag" ]; then
    git -C "$TFLITE" submodule update -f lib_tflite_micro/submodules/tflite-micro
    git -C "$TFLITE" apply --directory lib_tflite_micro/submodules/tflite-micro/tensorflow patches/tflite-micro.patch
    touch "$TFLITE/patched.flag"
fi

"$CONTAINER_RUNTIME" run --rm \
    -v "$ROOT:$SOURCE_PATH" -w "$SOURCE_PATH" \
    "$BUILDER_IMAGE" bash -c "
        set -euo pipefail
        mkdir -p $(dirname "$TOOLS_PATH")
        cp -a $BUILDER_TOOLS_PATH $TOOLS_PATH
        cd $TOOLS_PATH
        set +u; source SetEnv; set -u
        cd $SOURCE_PATH
        cmake -B build --toolchain xmos_cmake_toolchain/xs3a.cmake
        make -C build -j$JOBS create_upgrade_img_$TARGET 2>&1 | tee build/build.log
    "

DIST="$ROOT/dist"
NAME="ffva_v$VERSION"
mkdir -p "$DIST"
cp "$ROOT/build/${TARGET}_upgrade.bin" "$DIST/${NAME}_upgrade.bin"
cp "$ROOT/build/$TARGET.xe" "$DIST/$NAME.xe"
cp "$ROOT/build/tile0_$TARGET.xe" "$DIST/${NAME}_tile0.xe"
cp "$ROOT/build/tile1_$TARGET.xe" "$DIST/${NAME}_tile1.xe"

(cd "$DIST" && md5sum "${NAME}_upgrade.bin" "$NAME.xe" "${NAME}_tile0.xe" "${NAME}_tile1.xe" > md5sums.txt)

# Each tile is linked by itself, and each link reports both tiles. The other
# tile is a stub of about 5 kB in that report. Keep the report of the real tile.
for tile in 0 1; do
    grep -A 3 "^Constraint check for tile\[$tile\]" "$ROOT/build/build.log" \
        | grep -B 1 -A 2 -E "used: +[0-9]{6}"
done > "$DIST/memory_report.txt"

{
    echo "## Firmware $VERSION"
    echo
    echo '```'
    cat "$DIST/md5sums.txt"
    echo '```'
    echo
    echo "The upgrade image is the same in each build of a commit. The .xe files are not."
    echo
    echo "### Memory report"
    echo
    echo '```'
    cat "$DIST/memory_report.txt"
    echo '```'
} > "$DIST/summary.md"

cat "$DIST/md5sums.txt"
