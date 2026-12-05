#!/usr/bin/env bash
# Build the examples for every megaRF chip on the generic board, the way a user's project
# would (a scratch PlatformIO project per build, the library via library.json). CI runs this.
#
#   tools/build_all.sh                 everything
#   tools/build_all.sh atmega256rfr2   one chip
#   PIO=~/.platformio/penv/bin/pio tools/build_all.sh
#
# Warnings are errors here. Prints a flash / RAM table at the end.
set -euo pipefail

REPO=$(cd "$(dirname "$0")/.." && pwd)
PIO=${PIO:-pio}
WORK=${WORK:-$(mktemp -d "${TMPDIR:-/tmp}/avr-zigbee-build.XXXXXX")}

# mcu:flash bytes:RAM bytes[:F_CPU]
CHIPS="atmega128rfa1:131072:16384
atmega256rfr2:262144:32768
atmega128rfr2:131072:16384
atmega64rfr2:65536:8192
atmega2564rfr2:262144:32768
atmega1284rfr2:131072:16384
atmega644rfr2:65536:8192
atmega256rfr2:262144:32768:8000000"
EXAMPLES="temperature_sensor sniffer crypto_test"

only=${1:-}
results=()
fail=0

for chip in $CHIPS; do
    IFS=: read -r mcu flash ram fcpu <<<"$chip"
    fcpu=${fcpu:-16000000}
    [ -n "$only" ] && [ "$only" != "$mcu" ] && continue
    for ex in $EXAMPLES; do
        name="$ex-$mcu-$((fcpu / 1000000))MHz"
        dir="$WORK/$name"
        mkdir -p "$dir"
        extra=""
        [ "$ex" = crypto_test ] && extra="-I$REPO/test/host -Wl,-u,vfprintf -lprintf_min"
        cat >"$dir/platformio.ini" <<EOF
[platformio]
src_dir = $REPO/examples/$ex

[env:build]
platform = atmelavr
board = sparkfun_satmega128rfa1
board_build.mcu = $mcu
board_build.f_cpu = ${fcpu}L
board_upload.maximum_size = $flash
board_upload.maximum_ram_size = $ram
lib_deps = avr-zigbee=symlink://$REPO
build_unflags = -std=gnu11
build_flags =
    -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Werror
    -ffunction-sections -fdata-sections -Wl,--gc-sections -mcall-prologues
    -DBOARD_GENERIC -DBOARD_LED_PORT=B -DBOARD_LED_BIT=6
    $extra
EOF
        if out=$("$PIO" run -d "$dir" 2>&1); then
            f=$(grep -oE "Flash:.*used [0-9]+ bytes" <<<"$out" | grep -oE "[0-9]+ bytes" | head -1)
            r=$(grep -oE "RAM:.*used [0-9]+ bytes" <<<"$out" | grep -oE "[0-9]+ bytes" | head -1)
            results+=("$(printf '%-44s ok    flash %-12s RAM %s' "$name" "$f" "$r")")
        else
            results+=("$(printf '%-44s FAILED (log: %s/build.log)' "$name" "$dir")")
            printf '%s\n' "$out" >"$dir/build.log"
            fail=1
        fi
    done
done

printf '%s\n' "${results[@]}"
exit $fail
