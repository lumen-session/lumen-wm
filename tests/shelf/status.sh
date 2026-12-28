#!/bin/bash
# Test that the commands behind the islands never stall the window manager: a
# slow network list or volume level while their menus open, and a script that
# hangs, which is stopped so that its island is asked again.
#
#   tests/shelf/status.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). LUMEN names another
# binary. Needs Xvfb, xterm, xdotool and ImageMagick.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DISPLAY=${DISP:-:93}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; pkill -f "$WORK/" 2>/dev/null; rm -rf "$WORK"' EXIT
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

# the network list and the volume level answer once at once, then take 8 s
for c in net vol; do
    cat >"$WORK/$c" <<END
#!/bin/sh
[ -e $WORK/$c.slow ] && sleep 8
[ $c = net ] && printf ' :70:--:Slowfi\n' || echo 40
END
done
cat >"$WORK/weather" <<END
#!/bin/sh
echo run >>$WORK/weather.runs
sleep 600
END
chmod +x "$WORK/net" "$WORK/vol" "$WORK/weather"
sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><weather><command>$WORK/weather</command><interval>1</interval></weather><network><list>$WORK/net</list><connect>echo %s >$WORK/connected</connect></network><volume><level>$WORK/vol</level><up>touch $WORK/louder</up></volume></shelf>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"

Xvfb "$DISPLAY" -screen 0 1000x420x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" >/dev/null 2>&1 &
sleep 2
touch "$WORK/net.slow" "$WORK/vol.slow"

# a window opened right after clicking a glyph is still managed
managed() {
    xwininfo -root -tree 2>/dev/null | grep -q "\"$1\"" &&
        xprop -name "$1" _NET_FRAME_EXTENTS 2>/dev/null | grep -q =
}
try() { # glyph x, window name, file the menu's first entry writes
    xdotool mousemove "$1" "$GY" click 1
    sleep 0.3
    xterm -T "$2" -e sleep 60 >/dev/null 2>&1 &
    until_ managed "$2"; ok $? "the window manager answers with the menu of $2 open"
    xdotool key Down Return
    sleep 0.3
    kill $!
    sleep 0.5
}
GY=376
try 545 netprobe
until_ grep -qs Slowfi "$WORK/connected"; ok $? "the network menu lists what was last read"
try 578 volprobe
until_ test -e "$WORK/louder"; ok $? "the volume menu works while the level is read"

# the script that hangs is stopped and run again
for i in $(seq 300); do
    [ "$(wc -l <"$WORK/weather.runs")" -ge 2 ] && break
    sleep 0.1
done
[ "$(wc -l <"$WORK/weather.runs")" -ge 2 ]; ok $? "a hung island script is stopped and asked again"
[ "$(pgrep -cf "^/bin/sh $WORK/weather")" -le 1 ]; ok $? "and does not pile up"
echo "1..$n"
[ "$fails" = 0 ]
