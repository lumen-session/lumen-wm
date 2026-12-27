#!/bin/bash
# Test the shelf against what a client says about itself. Runs Lumen on Xvfb.
#
#   tests/shelf/hostile.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). Needs Xvfb, xterm,
# xprop, xdotool, python3 and ImageMagick.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=$(cd "${1:-/usr/local}" && pwd)
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DISPLAY=${DISP:-:92}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home"
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else echo "not ok $n - $2"; fails=$((fails + 1)); fi
}
until_() {
    local i
    for i in $(seq 30); do "$@" && return 0; sleep 0.1; done
    return 1
}
win() { xdotool search --classname "^$1\$" 2>/dev/null | tail -1; }
# where the first tile is: after the launcher and a rule, from the left end of
# the first island
tile() {
    local left
    import -window root -crop 1000x1+0+656 +repage "$WORK/bar.png"
    left=$(convert "$WORK/bar.png" -fuzz 8% -trim -format '%X' info: | tr -d +)
    echo $((left + 85))
}
# picks the entry of the tile's menu that is so many down
menu() {
    local i
    xdotool mousemove "$(tile)" 656 click 3; sleep 0.5
    for i in $(seq "$1"); do xdotool key Down; sleep 0.1; done
    xdotool key Return; sleep 1
    xdotool key Escape; xdotool mousemove 5 5; sleep 0.3
}

sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><attention>no</attention><previews>no</previews><pinsFile>$WORK/pins</pinsFile></shelf>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"

Xvfb "$DISPLAY" -screen 0 1000x700x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
# a class that is a shell command, and no process to ask for a command line
xterm -name hostile -class 'x;>pwned;' -geometry 20x4+50+50 -e sleep 999 &
hostile=$!
sleep 1
xprop -id "$(win hostile)" -remove _NET_WM_PID
# freed memory is filled with junk, so that using it shows
(cd "$WORK" && MALLOC_PERTURB_=165 exec "$PREFIX/bin/lumen-wm" --sm-disable \
    --config-file "$WORK/rc.xml" 2>"$WORK/wm.log") &
wm=$!
sleep 2

menu 1
# the window manager runs things from the home directory
[ ! -e "$HOME/pwned" ]; ok $? "\"New window\" runs nothing made of the window's class"
menu 2
! grep -q pwned "$WORK/pins" 2>/dev/null; ok $? "nor does \"Pin to dock\" keep it as a command"

mkdir -p "$HOME/.local/share/applications"
printf '[Desktop Entry]\nType=Application\nName=Hostile\nExec=sh -c "echo >>%s" %%U\n' \
    "$WORK/desk" >"$HOME/.local/share/applications/hostile.desktop"
menu 1
until_ test -s "$WORK/desk"; ok $? "a desktop file still says how to start it"
menu 2
until_ grep -q "desk" "$WORK/pins"; ok $? "and what to pin"
kill $hostile
kill -0 $wm 2>/dev/null; ok $? "and it is still running"
rm "$WORK/pins"; "$PREFIX/bin/lumen-wm" --reconfigure; sleep 1.5

# icons cairo can't hold: a very wide one beside a good one, and one whose
# size is 1 pixel once it overflows 32 bits
xterm -name wide -class Wide -geometry 20x4+50+50 -e sleep 999 &
wide=$!
sleep 1.5
magenta() {
    import -window root -crop 1000x60+0+626 +repage "$WORK/shot.png"
    [ "$(convert "$WORK/shot.png" -fill black +opaque '#ff00ff' \
         -format '%[fx:int(mean*w*h)]' info:)" -gt 50 ]
}
# sets _NET_WM_ICON to "width height pixel*count"...: more than xprop can
icon() {
    python3 - "$(win wide)" "$@" <<'X'
import ctypes, ctypes.util, sys
x = ctypes.CDLL(ctypes.util.find_library('X11'))
x.XOpenDisplay.restype = ctypes.c_void_p
x.XInternAtom.restype = ctypes.c_ulong
x.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
x.XChangeProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong,
                              ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                              ctypes.c_void_p, ctypes.c_int]
x.XCloseDisplay.argtypes = [ctypes.c_void_p]
d = x.XOpenDisplay(None)
data = []
for icon in sys.argv[2:]:
    w, h, pixels = icon.split()
    pixel, count = pixels.split('*')
    data += [int(w), int(h)] + [int(pixel, 0)] * int(count)
x.XChangeProperty(d, int(sys.argv[1]),
                  x.XInternAtom(d, b'_NET_WM_ICON', 0), 6,  # CARDINAL
                  32, 0, (ctypes.c_ulong * len(data))(*data), len(data))
x.XCloseDisplay(d)
X
    sleep 1
}
icon "32 32 0xffff00ff*1024" "32768 1 0*32768"
kill -0 $wm 2>/dev/null; ok $? "an icon 32768 wide doesn't bring it down"
until_ magenta; ok $? "and the good one beside it is shown"
icon "641 6700417 0*1"
xdotool mousemove "$(tile)" 656 click 3; sleep 0.5
xdotool key Escape; xdotool mousemove 5 5; sleep 0.5
kill -0 $wm 2>/dev/null; ok $? "nor one too large to count in 32 bits"
kill $wide

# the window goes while its tile's menu is open (a use of its freed memory is
# sure to show only in a build with -Db_sanitize=address)
rm -f "$WORK/pins"; "$PREFIX/bin/lumen-wm" --reconfigure; sleep 1.5
xterm -name gone -class Gone -geometry 20x4+50+50 -e sleep 999 &
gone=$!
sleep 1.5
xdotool mousemove "$(tile)" 656 click 3; sleep 0.5
kill $gone; sleep 1
xdotool key Down; sleep 0.1; xdotool key Down; sleep 0.1; xdotool key Return; sleep 1
kill -0 $wm 2>/dev/null; ok $? "\"Pin to dock\" for a window that has closed doesn't bring it down"
! grep -qi gone "$WORK/pins" 2>/dev/null; ok $? "nor pins anything"

echo "1..$n"
if [ $fails != 0 ]; then
    sed 's/^/# wm: /' "$WORK/wm.log"
    exit 1
fi
