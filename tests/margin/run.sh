#!/bin/bash
# Test the invisible margin around a window that resizes it
# (<resize><margin>). Runs Lumen on Xvfb.
#
#   tests/margin/run.sh [PREFIX]
#
# Needs Xvfb, xterm, xdotool, wmctrl, xprop, xwininfo and GTK 3 for Python.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DISPLAY=${DISP:-:96}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config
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
start() {
    sed "s|</keyboard>|<keybind key=\"W-s\"><action name=\"ToggleShade\"/></keybind></keyboard>|
         ${1:-}" "$ROOT/data/rc.xml" >"$XDG_CONFIG_HOME/lumen/rc.xml"
    [ -n "${WM:-}" ] && { kill "$WM"; wait "$WM" 2>/dev/null; }
    "$PREFIX/bin/lumen-wm" --sm-disable >>"$WORK/wm.log" 2>&1 &
    WM=$!
    until_ sh -c 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id"'
    sleep 0.7
}
# open X Y ARGS...: tests/snap/window.py there; sets W to its id and APP to its process
open() {
    local x=$1 y=$2
    shift 2
    python3 "$ROOT/tests/snap/window.py" "$@" 2>>"$WORK/gtk.log" &
    APP=$!
    until_ sh -c "xdotool search --all --onlyvisible --pid $APP --class '^probe$' >/dev/null 2>&1"
    W=$(xdotool search --all --onlyvisible --pid $APP --class '^probe$' | tail -1)
    xdotool windowactivate --sync "$W"
    xdotool windowmove "$W" "$x" "$y"
    sleep 0.4
}
close() { kill "$1"; wait "$1" 2>/dev/null; sleep 0.3; }
# the frame of a window: "x y width height"
frame() {
    local l r t b x y w h
    read -r l r t b <<<"$(xprop -id "$1" _NET_FRAME_EXTENTS | sed 's/.*= //; s/,/ /g')"
    eval "$(xwininfo -id "$1" | sed -n 's/.*Absolute upper-left X: */x=/p; s/.*Absolute upper-left Y: */y=/p; s/.*Width: */w=/p; s/.*Height: */h=/p')"
    echo "$((x - l)) $((y - t)) $((w + l + r)) $((h + t + b))"
}
drag() {
    xdotool mousemove "$1" "$2"; sleep 0.1; xdotool mousedown 1; sleep 0.05
    xdotool mousemove $(($1 + $3 / 2)) $(($2 + $4 / 2)); sleep 0.1
    xdotool mousemove $(($1 + $3)) $(($2 + $4)); sleep 0.1; xdotool mouseup 1; sleep 0.25
}
click() { xdotool mousemove "$1" "$2"; sleep 0.1; xdotool click 1; sleep 0.3; }
active() { [ "$(xdotool getactivewindow)" = "$1" ]; }
# stretch WHAT X Y DX DY WANTED: drag, and compare the change of the frame of W
stretch() {
    local a b
    a=($(frame "$W")); drag "$2" "$3" "$4" "$5"; b=($(frame "$W"))
    b="$((b[0] - a[0])) $((b[1] - a[1])) $((b[2] - a[2])) $((b[3] - a[3]))"
    [ "$b" = "$6" ]; ok $? "$1 (changed by $b, wanted $6)"
}
edges() { read -r X Y w h <<<"$(frame "$W")"; X2=$((X + w)) Y2=$((Y + h)) MX=$((X + w / 2)) MY=$((Y + h / 2)); }

Xvfb "$DISPLAY" -screen 0 1000x700x24 >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1 || { echo "Bail out! no X server"; exit 2; }

# ---- resizing from outside
start
open 300 200 min 220
edges; stretch "5 px left of it" $((X - 5)) $MY -40 0 "-40 0 40 0"
edges; stretch "5 px right of it" $((X2 + 4)) $MY 40 0 "0 0 40 0"
edges; stretch "5 px above it" $MX $((Y - 5)) 0 -40 "0 -40 0 40"
edges; stretch "5 px below it" $MX $((Y2 + 4)) 0 40 "0 0 0 40"
edges; stretch "off its top left corner" $((X - 5)) $((Y - 5)) -20 -30 "-20 -30 20 30"
edges; stretch "off its top right corner" $((X2 + 4)) $((Y - 5)) 20 -30 "0 -30 20 30"
edges; stretch "off its bottom left corner" $((X - 5)) $((Y2 + 4)) -20 30 "-20 0 20 30"
edges; stretch "off its bottom right corner" $((X2 + 4)) $((Y2 + 4)) 20 30 "0 0 20 30"
edges; stretch "12 px away is not the window" $((X - 12)) $MY -40 0 "0 0 0 0"
[ "$(xprop -root _NET_CLIENT_LIST_STACKING | grep -o 0x | wc -l)" = 1 ]; ok $? "taskbars see one window"

# ---- what is below it gets its own clicks. BIG is under everything
close $APP
open 20 40 min 900; BIG=$W BIGAPP=$APP; xdotool windowsize "$BIG" 900 600; sleep 0.3
open 300 200 min 220; A=$W AAPP=$APP; edges
click $((X - 5)) $MY; active "$A"; ok $? "a click on the margin is the window's"
xdotool windowactivate --sync "$BIG"; sleep 0.3
click $((X - 5)) $MY; active "$BIG"; ok $? "but not from under another window"
xdotool windowactivate --sync "$A"; sleep 0.3; click $((X - 5)) $MY; active "$A"
ok $? "and raised, it is again"
xdotool key super+s; sleep 0.4; click $((X - 5)) $MY; active "$BIG"; ok $? "a shaded window has none"
xdotool windowactivate --sync "$A"; sleep 0.3
xprop -id "$A" _NET_WM_STATE | grep -q SHADED && { xdotool key super+s; sleep 0.4; }
xdotool windowminimize "$A"; sleep 0.6; click $((X - 5)) $MY; active "$BIG"; ok $? "nor a minimised one"
xdotool windowactivate --sync "$A"; sleep 0.8; click $((X - 5)) $MY; active "$A"; ok $? "which has it back when restored"
close $AAPP; click $((X - 5)) $MY; active "$BIG"; ok $? "a closed one leaves nothing"
open 300 200 fixed; edges
click $((X - 5)) $MY; active "$BIG"; ok $? "one of a fixed size has none"
close $APP

# ---- side by side, with the gap of the snap layouts between them
open 200 200 min 220; A=$W AAPP=$APP; edges
open 600 200 min 220; xdotool windowmove "$W" $((X2 + 8)) "$Y"; sleep 0.3
read -r x y w h <<<"$(frame "$W")"; xdotool windowmove "$W" $((X2 + 8 + X2 + 8 - x)) 200; sleep 0.3
read -r x y w h <<<"$(frame "$W")"
click $((x + 20)) $((y + 10)); active "$W" && click $((X2 - 2)) $MY && active "$A"
ok $? "the edge of the one below is its own ($((x - X2)) apart)"
click $((x + 1)) $MY; active "$W"; ok $? "both ways"
close $APP; close $AAPP

# ---- no margin where it cannot be resized
W=$BIG
wmctrl -i -r "$BIG" -b add,maximized_vert,maximized_horz; sleep 0.4
edges; stretch "a maximised window has none" $((X - 4)) $MY 40 0 "0 0 0 0"
wmctrl -i -r "$BIG" -b remove,maximized_vert,maximized_horz; sleep 0.4
edges; stretch "but it has when restored" $((X2 + 4)) $MY 20 0 "0 0 20 0"
wmctrl -i -r "$BIG" -b add,fullscreen; sleep 0.4
stretch "nor has a fullscreen one" 1 300 40 0 "0 0 0 0"
wmctrl -i -r "$BIG" -b remove,fullscreen; sleep 0.4

# ---- its size
sed -i 's|<margin>8<|<margin>20<|' "$XDG_CONFIG_HOME/lumen/rc.xml"
"$PREFIX/bin/lumen-wm" --reconfigure; sleep 0.8
edges; stretch "a margin of 20, on reconfigure" $((X2 + 16)) $MY 20 0 "0 0 20 0"
sed -i 's|<margin>20<|<margin>0<|' "$XDG_CONFIG_HOME/lumen/rc.xml"
"$PREFIX/bin/lumen-wm" --reconfigure; sleep 0.8
edges; stretch "and of 0, none" $((X2 + 4)) $MY 20 0 "0 0 0 0"


# ---- what is not GTK: xterm comes with a border of its own. It grows by
# whole characters
sed -i 's|<margin>0<|<margin>8<|' "$XDG_CONFIG_HOME/lumen/rc.xml"
"$PREFIX/bin/lumen-wm" --reconfigure; sleep 0.8
xterm -T plain -class plain -geometry 40x12+300+250 >/dev/null 2>&1 & APP=$!
until_ sh -c 'xdotool search --onlyvisible --class "^plain$" >/dev/null 2>&1'
W=$(xdotool search --onlyvisible --class '^plain$' | tail -1); xdotool windowactivate --sync "$W"; sleep 0.4
edges; drag $((X - 5)) $MY -60 0; read -r x y w2 h2 <<<"$(frame "$W")"
[ $((w2 - w)) -gt 40 ]; ok $? "a window that brings a border has it too (wider by $((w2 - w)))"
edges; xdotool mousemove $MX $((Y - 5)); sleep 0.1; xdotool click 4; sleep 0.4
! xprop -id "$W" _NET_WM_STATE | grep -q SHADED; ok $? "the wheel over the margin does not roll it up"
close $APP

echo "1..$n"
[ "$fails" = 0 ]
