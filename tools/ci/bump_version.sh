#!/usr/bin/env bash
# Set the version in the source to the patch version after a release.
#
#   tools/ci/bump_version.sh <released version: 1.4.1 or v1.4.1>
#
# Prints the new version. Prints nothing and changes nothing when the source
# already has a later version than the release.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CONF="$ROOT/src/ffva/src/app_conf.h"

if [[ ! "${1:-}" =~ ^v?([0-9]+)\.([0-9]+)\.([0-9]+)$ ]]; then
    echo "usage: $0 <released version: 1.4.1 or v1.4.1>" >&2
    exit 2
fi
released=("${BASH_REMATCH[@]:1}")

version_field() {
    sed -n "s/^#define APP_VERSION_$1 *\([0-9][0-9]*\).*/\1/p" "$CONF"
}
source=("$(version_field MAJOR)" "$(version_field MINOR)" "$(version_field PATCH)")

for i in 0 1 2; do
    if (( source[i] > released[i] )); then
        exit 0
    fi
    if (( source[i] < released[i] )); then
        break
    fi
done

next=("${released[0]}" "${released[1]}" "$(( released[2] + 1 ))")
names=(MAJOR MINOR PATCH)
for i in 0 1 2; do
    sed -i.bak "s/^\(#define APP_VERSION_${names[i]} *\)[0-9][0-9]*/\1${next[i]}/" "$CONF"
    # A define that sed did not find would leave the old version without an error
    if [ "$(version_field "${names[i]}")" != "${next[i]}" ]; then
        echo "APP_VERSION_${names[i]} not set in $CONF" >&2
        exit 1
    fi
done
rm -f "$CONF.bak"

echo "${next[0]}.${next[1]}.${next[2]}"
