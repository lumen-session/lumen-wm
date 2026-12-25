#!/bin/sh
# Tests of the compositor alone: starts Lumen on a headless wlroots output
# and runs the clients of tests/wayland. Skips where Lumen was built without
# the Wayland backend.
#
#   tests/wayland/run.sh [PREFIX]
#
# BUILD is the build directory (default: build).
set -u
PREFIX=${1:-/usr/local}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SECURITY=${BUILD:-$ROOT/build}/security-context
POPUPS=${BUILD:-$ROOT/build}/popups
POINTER=${BUILD:-$ROOT/build}/pointer
POINTER_X11=${BUILD:-$ROOT/build}/pointer-x11
if [ ! -x "$SECURITY" ]; then
    echo "1..0 # SKIP built without the Wayland backend"
    exit 0
fi

WORK=$(mktemp -d)
wm=
trap 'kill $wm 2>/dev/null; wait $wm 2>/dev/null; rm -rf "$WORK"' EXIT

# a runtime directory of its own, so the socket is the only one there
export XDG_RUNTIME_DIR=$WORK/run
mkdir -m 700 "$XDG_RUNTIME_DIR" "$WORK/home"
unset DISPLAY WAYLAND_DISPLAY

HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config \
    XDG_DATA_DIRS=$PREFIX/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share} \
    LUMEN_BACKEND=wayland LUMEN_TEST_PROTOCOL=1 \
    WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} \
    WLR_HEADLESS_OUTPUTS=1 XWAYLAND_NO_GLAMOR=1 \
    "$PREFIX/bin/lumen-wm" --sm-disable --config-file "$ROOT/data/rc.xml" \
    >"$WORK/wm.log" 2>&1 &
wm=$!
i=0
until ls "$XDG_RUNTIME_DIR" 2>/dev/null | grep -q '^wayland-[0-9]*$' ||
      [ $i -ge 50 ]; do
    sleep 0.1; i=$((i + 1))
done
WAYLAND_DISPLAY=$(ls "$XDG_RUNTIME_DIR" | grep -m1 '^wayland-[0-9]*$')
export WAYLAND_DISPLAY
# Lumen's own Xwayland, never the display the tests were started from
X11=$(sed -n 's/.*X11 clients on DISPLAY=\(:[0-9]*\).*/\1/p' "$WORK/wm.log")

status=0
for t in "$SECURITY" "$POPUPS" "$POINTER"; do
    echo "# $(basename "$t")"
    timeout 30 "$t"
    s=$?
    [ $s -gt $status ] && status=$s
done
if [ -x "$POINTER_X11" ] && [ -n "$X11" ]; then
    echo "# $(basename "$POINTER_X11")"
    DISPLAY=$X11 timeout 30 "$POINTER_X11"
    s=$?
    [ $s -gt $status ] && status=$s
fi
kill $wm
wait $wm
s=$?
wm=
if [ $s -eq 0 ]; then
    echo "# Lumen exits cleanly"
else
    echo "# FAILED: Lumen exited with status $s"
    status=1
fi
if [ $status -ne 0 ]; then
    echo "# window manager log:"
    sed 's/^/#   /' "$WORK/wm.log"
fi
exit $status
