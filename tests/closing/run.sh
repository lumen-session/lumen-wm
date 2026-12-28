#!/bin/bash
# Test what closes while the window manager is busy with it: a window that it
# takes on, and a question that was answered already. Runs Lumen on Xvfb.
#
#   tests/closing/run.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). Needs Xvfb, a C
# compiler, xterm, xdotool and xprop.
set -u
PREFIX=${1:-/usr/local}
HERE=$(cd "$(dirname "$0")" && pwd)
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
export DISPLAY=${DISP:-:92}
WORK=$(mktemp -d) || exit 1
WM=
trap 'kill -CONT $WM 2>/dev/null; kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config
mkdir -p "$HOME"

n=0 fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else echo "not ok $n - $2"; fails=$((fails + 1)); fi
}
until_() {
    local i
    for i in $(seq 50); do "$@" && return 0; sleep 0.1; done
    return 1
}
managed() { xprop -root _NET_CLIENT_LIST | grep -q 0x; }
none() { ! managed; }
# it still takes on a window
works() {
    xterm -name after -e sleep 60 & local x=$!
    until_ managed; local r=$?
    kill $x; wait $x 2>/dev/null
    until_ none
    return $r
}
# a preloaded library: freed memory is filled with junk, so that using it shows
start() {
    LD_PRELOAD="${ASAN:-} $WORK/gone.so" MALLOC_PERTURB_=165 "$PREFIX/bin/lumen-wm" \
        --sm-disable --config-file "$1" >"$WORK/wm.log" 2>&1 & WM=$!
    until_ sh -c 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q 0x'; sleep 0.5
}
# the keys come while the window manager is busy
keys() {
    kill -STOP $WM
    for key in "$@"; do xdotool key "$key"; done
    kill -CONT $WM
    sleep 0.5
}
ends() {
    kill $WM; wait $WM; local s=$?
    [ $s = 0 ] || sed 's/^/# wm: /' "$WORK/wm.log"
    return $s
}

${CC:-cc} -shared -fPIC -o "$WORK/gone.so" "$HERE/gone.c" -ldl || exit 1
sed 's|</keyboard>|<keybind key="W-F7"><action name="Execute"><prompt>Sure?</prompt><command>true</command></action></keybind></keyboard>|' \
    "$HERE/../../data/rc.xml" >"$WORK/rc.xml"
Xvfb "$DISPLAY" -screen 0 800x600x24 -nolisten tcp >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1

start "$WORK/rc.xml"
xterm -name gone -title gone -e sleep 60 2>/dev/null
works; ok $? "a window that closes while it is taken on does no harm"

for key in Escape Return Tab; do
    xdotool key super+F7; until_ managed; sleep 0.2
    keys Escape $key
    until_ none && works; ok $? "nor does $key on a question that Escape closed"
done
ends; ok $? "the window manager ends well"

# what is wrong in the configuration, read by who closes the message
sed 's|</openbox_config>||' "$WORK/rc.xml" >"$WORK/bad.xml"
start "$WORK/bad.xml"
until_ managed; ok $? "an error in the configuration is said"
keys Escape
until_ none; "$PREFIX/bin/lumen-wm" --reconfigure 2>/dev/null; sleep 1
works; ok $? "and once that is closed the configuration can be read again"
ends; ok $? "and the window manager ends well too"

echo "1..$n"
[ $fails = 0 ]
