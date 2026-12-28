#!/bin/bash
# Test the size of the title bar buttons (<theme><buttonSize>) and the space
# around them, which counts as the button. Runs Lumen on Xvfb.
#
#   tests/buttons/run.sh [PREFIX]
#
# Needs Xvfb, xterm, xdotool, xprop, xwininfo, ImageMagick and Lumen-Mocha.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DISPLAY=${DISP:-:95}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config XDG_DATA_DIRS=$PREFIX/share:/usr/share
RC=$XDG_CONFIG_HOME/lumen/rc.xml
mkdir -p "$XDG_CONFIG_HOME/lumen"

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
# rc SIZE: the configuration with that size; "absent" for none
rc() {
    sed -e '/<buttonSize>/d' -e 's|<name>Clearlooks</name>|<name>Lumen-Mocha</name>|' "$ROOT/data/rc.xml" >"$RC"
    [ "$1" = absent ] || sed -i "s|<titleLayout>|<buttonSize>$1</buttonSize><titleLayout>|" "$RC"
}
start() {
    stop_window
    [ -n "${WM:-}" ] && { kill "$WM"; wait "$WM" 2>/dev/null; }
    "$PREFIX/bin/lumen-wm" --sm-disable >>"$WORK/wm.log" 2>&1 &
    WM=$!
    until_ sh -c 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id"'
    sleep 0.7
}
APP=
stop_window() {
    [ -n "$APP" ] && { kill $APP 2>/dev/null; wait $APP 2>/dev/null; }
    APP=
}
window() {
    stop_window
    xdotool mousemove 5 5
    xterm -T probe -class probe -geometry 60x12+200+200 >/dev/null 2>&1 &
    APP=$!
    until_ sh -c 'xdotool search --onlyvisible --class "^probe$" >/dev/null 2>&1'
    W=$(xdotool search --onlyvisible --class '^probe$' | tail -1)
    xdotool windowactivate --sync "$W"
    sleep 0.3
}
# extents: L R T B
extents() { read -r L R T B <<<"$(xprop -id "$W" _NET_FRAME_EXTENTS | sed 's/.*= //; s/,/ /g')"; }
# where the frame is: FX FY FW, and the extents
frame() {
    extents
    eval "$(xwininfo -id "$W" | sed -n 's/.*Absolute upper-left X: */FX=/p; s/.*Absolute upper-left Y: */FY=/p; s/.*Width: */FW=/p')"
    FX=$((FX - L)) FY=$((FY - T)) FW=$((FW + L + R))
}
# bar NAME: a picture of the title bar
bar() { frame; import -window root -crop "${FW}x$T+$FX+$FY" +repage "$WORK/$1.png"; }
same() { [ "$(compare -metric AE "$WORK/$1.png" "$WORK/$2.png" null: 2>&1)" = 0 ]; }
move() { xdotool mousemove "$1" "$2"; sleep 0.2; }
click() { move "$1" "$2"; xdotool click 1; sleep 0.4; }
maximised() { xprop -id "$W" _NET_WM_STATE | grep -q MAXIMIZED_VERT; }
gone() { ! kill -0 "$APP" 2>/dev/null; }
alive() { kill -0 "$WM" && xprop -root _NET_SUPPORTING_WM_CHECK | grep -q 'window id'; }

Xvfb "$DISPLAY" -screen 0 1000x600x24 >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1 || { echo "Bail out! no X server"; exit 2; }

# ---- the size
rc absent; start; window; bar absent; top0=$T
rc 0; start; window; bar zero
same absent zero; ok $? "0 is the size there was before the option"
rc 24; start; window; bar large; top24=$T
[ "$top24" -gt "$top0" ]; ok $? "24 makes the title bar taller ($top0, now $top24)"
rc 34; start; window; extents
[ $((T - top24)) = 10 ]; ok $? "and 34 taller by the difference ($top24, now $T)"
rc 4; start; window; extents
[ "$T" = "$top0" ]; ok $? "a size below the title's text changes nothing ($T)"
rc 0; start; window; rc 24; "$PREFIX/bin/lumen-wm" --reconfigure; sleep 0.8; extents
[ "$T" = "$top24" ]; ok $? "an open window gets it on reconfigure ($T)"

# ---- the space around: buttons of 24 every 31, the last one 7 from the side.
# close is 31 to 7 from the right of the bar, maximise 62 to 38
rc 24; start
window; frame; right=$((FX + FW - R)); mid=$((FY + T / 2)) low=$((FY + T - B - 4))
click $((right - 32)) $mid; gone; ok $? "a click just left of close closes"
window; click $((right - 20)) $low; gone; ok $? "a click under close closes"
window; click $((right - 36)) $mid; ! gone && maximised; ok $? "a click just right of maximise maximises"
window; move $((right - 32)) $mid; xdotool mousedown 1; move $((FX + 150)) $mid; xdotool mouseup 1; sleep 0.4
! gone; ok $? "let go away from it, a press beside close does nothing"
window; frame; before=$FX
move $((FX + 150)) $mid; xdotool mousedown 1; move $((FX + 170)) $mid; move $((FX + 210)) $mid; xdotool mouseup 1; sleep 0.4
frame; [ "$FX" != "$before" ]; ok $? "the title still drags the window"

# ---- lit under the pointer
window; frame; right=$((FX + FW - R)) mid=$((FY + T / 2))
bar plain; move $((right - 50)) $mid; bar on
! same plain on; ok $? "maximise lights up"
move $((right - 32)) $mid; move $((right - 36)) $mid; bar beside
same on beside; ok $? "it alone, coming from the space beside close"
move $((FX + 150)) $mid; bar off
same plain off; ok $? "and goes out over the title"
move $((right - 32)) $mid; bar on
! same plain on; ok $? "the space beside close lights it"
move $((right - 45)) $((mid + 120)); bar off
same plain off; ok $? "and it goes out on the way into the window"
move $((FX + 150)) $mid; move $((right - 80)) $mid; bar one; move $((FX + 150)) $mid
move $((right - 32)) $mid; move $((right - 80)) $mid; bar two
same one two; ok $? "one jump to another button lights that one alone"

# ---- no room
window; xdotool windowsize "$W" 40 60; sleep 0.4; alive; ok $? "a window too narrow for them is fine"
xdotool windowsize "$W" 1 1; sleep 0.4; alive; ok $? "and the narrowest"

echo "1..$n"
[ "$fails" = 0 ]
