# For tests/snap/run.sh and edges.sh, which source it with their arguments: an
# X server, Lumen on monitors faked as for tests/shelf/monitors.sh, and windows
# to drag. PREFIX is $1.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
export DISPLAY=${DISP:-:93}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config
mkdir -p "$XDG_CONFIG_HOME/lumen"

n=0
fails=0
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

# rc [SED...]: the configuration, with a key to maximise and one for fullscreen
rc() {
    sed "s|</keyboard>|<keybind key=\"W-m\"><action name=\"ToggleMaximize\"/></keybind><keybind key=\"W-f\"><action name=\"ToggleFullscreen\"/></keybind></keyboard>|
         $*" "$ROOT/data/rc.xml" >"$XDG_CONFIG_HOME/lumen/rc.xml"
}
SHELF='s/<enabled>no</<enabled>yes</'
# start WxH+X+Y...: restart Lumen on those monitors, with the rc written
start() {
    stop_windows
    [ -n "${WM:-}" ] && { kill "$WM"; wait "$WM" 2>/dev/null; }
    FAKE_MONITORS="$*" LD_PRELOAD="$WORK/monitors.so" \
        "$PREFIX/bin/lumen-wm" --sm-disable >>"$WORK/wm.log" 2>&1 &
    WM=$!
    until_ sh -c 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id"'
    sleep 1
}
APPS=
stop_windows() {
    [ -n "$APPS" ] && { kill $APPS 2>/dev/null; wait $APPS 2>/dev/null; }
    APPS=
}
# window X Y [XTERM OPTIONS...]: an xterm there; sets W to its id
window() {
    local x=$1 y=$2
    shift 2
    stop_windows
    xterm -class probe -geometry "20x5+$x+$y" "$@" >/dev/null 2>&1 &
    APPS=$!
    until_ sh -c 'xdotool search --onlyvisible --class "^probe$" >/dev/null 2>&1'
    W=$(xdotool search --onlyvisible --class '^probe$' | tail -1)
    xdotool windowactivate --sync "$W"
    sleep 0.3
}
# the frame of W: "x y width height"
frame() {
    local l r t b x y w h
    read -r l r t b <<<"$(xprop -id "$W" _NET_FRAME_EXTENTS | sed 's/.*= //; s/,/ /g')"
    eval "$(xwininfo -id "$W" | sed -n 's/.*Absolute upper-left X: */x=/p; s/.*Absolute upper-left Y: */y=/p; s/.*Width: */w=/p; s/.*Height: */h=/p')"
    echo "$((x - l)) $((y - t)) $((w + l + r)) $((h + t + b))"
}
framed() { [ "$(frame)" = "$*" ]; }
# check TEXT WANTED_FRAME
check() {
    local t=$1
    shift
    until_ framed "$@"
    ok $? "$t (is $(frame), wanted $*)"
}
key() { xdotool key "$1"; sleep 0.3; }

${CC:-cc} -shared -fPIC -o "$WORK/monitors.so" "$ROOT/tests/shelf/monitors.c" ||
    { echo "Bail out! the fake monitors did not build"; exit 2; }
Xvfb "$DISPLAY" -screen 0 2400x1400x24 >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1 ||
    { echo "Bail out! no X server"; exit 2; }

# gtk ARGS...: the window of tests/snap/window.py
gtk() {
    stop_windows
    python3 "$ROOT/tests/snap/window.py" "$@" 2>>"$WORK/gtk.log" &
    APPS=$!
    until_ sh -c 'xdotool search --onlyvisible --class "^probe$" >/dev/null 2>&1'
    W=$(xdotool search --onlyvisible --class '^probe$' | tail -1)
    xdotool windowactivate --sync "$W"
    sleep 0.3
}
move() { xdotool mousemove "$1" "$2"; sleep 0.15; }
# hold the title bar of W, and take it where the arguments say, one point at a time
hold() {
    local x y w h
    read -r x y w h <<<"$(frame)"
    move $((x + 60)) $((y + 10))
    xdotool mousedown 1
    move $((x + 60)) $((y + 40))
    while [ $# -gt 1 ]; do move "$1" "$2"; shift 2; done
}
release() { xdotool mouseup 1; sleep 0.4; }
drag() { hold "$@"; release; }
# within X Y WIDTH HEIGHT: W is at X Y, no larger and at most a cell smaller
within() {
    local x y w h
    read -r x y w h <<<"$(frame)"
    [ "$x" = "$1" ] && [ "$y" = "$2" ] && [ "$w" -le "$3" ] && [ "$w" -gt $(($3 - 24)) ] &&
        [ "$h" -le "$4" ] && [ "$h" -gt $(($4 - 24)) ]
}
pixel() { import -window root -crop "1x1+$1+$2" txt:- | tail -1 | grep -o '#[0-9A-F]*'; }
maximised() { xprop -id "$W" _NET_WM_STATE | grep -q MAXIMIZED_VERT; }
alive() { kill -0 "$WM" && xprop -root _NET_SUPPORTING_WM_CHECK | grep -q 'window id'; }

