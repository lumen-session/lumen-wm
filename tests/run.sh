#!/bin/bash
# All of this repository's tests: tests/run.sh PREFIX (where it and what it
# needs are installed; see lumen-session/test.sh).
set -u
PREFIX=$(cd "${1:?usage: tests/run.sh PREFIX}" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
export LUMEN_PREFIX=$PREFIX
cd "$HERE/.."
fail=0
t() { echo "== $*"; timeout 900 "$@" || { echo "FAILED: $*"; fail=1; }; }
export BUILD=${BUILD:-$PWD/build}
export ITEM=$BUILD/tray-item CONTRACT=$BUILD/contract-x11
[ -d "$BUILD" ] && t meson test -C "$BUILD" --print-errorlogs
t tests/contract/run.sh "$PREFIX"
t tests/login/run.sh "$PREFIX"
t tests/tray/run.sh "$PREFIX"
t tests/shelf/run.sh "$PREFIX"
t tests/shelf/attention.sh "$PREFIX"
t tests/shelf/starting.sh "$PREFIX"
t tests/shelf/preview.sh "$PREFIX"
t tests/shelf/hostile.sh "$PREFIX"
t tests/shelf/weather.sh "$PREFIX"
t tests/shelf/monitors.sh "$PREFIX"
t tests/shelf/kitty.sh "$PREFIX"
t tests/shelf/status.sh "$PREFIX"
t tests/shelf/volume.sh "$PREFIX"
t tests/shelf/equalizer-client.sh
t tests/shelf/outputs-client.sh
t tests/shelf/effects-client.sh
t tests/shelf/equalizer.sh "$PREFIX"
t tests/shelf/bluetooth-client.sh "$PREFIX"
t tests/shelf/bluetooth.sh "$PREFIX"
t tests/shelf/network-client.sh "$PREFIX"
t tests/shelf/network.sh "$PREFIX"
t tests/shelf/alarms-client.sh "$PREFIX"
t tests/shelf/agenda-client.sh "$PREFIX"
t tests/shelf/calendar.sh "$PREFIX"
t tests/shelf/calendar-events.sh "$PREFIX"
t tests/shelf/mpris-client.sh
t tests/shelf/popups.sh "$PREFIX"
t tests/keys/run.sh "$PREFIX"
t tests/closing/run.sh "$PREFIX"
t tests/snap/run.sh "$PREFIX"
t tests/snap/maximised.sh "$PREFIX"
t tests/snap/edges.sh "$PREFIX"
t tests/buttons/run.sh "$PREFIX"
t tests/margin/run.sh "$PREFIX"
t tests/mark/run.sh "$PREFIX"
t tests/mark/island.sh "$PREFIX"
t tests/media/run.sh "$PREFIX"
t tests/wayland/run.sh "$PREFIX"
t tests/media/art.sh "$PREFIX"
exit $fail
