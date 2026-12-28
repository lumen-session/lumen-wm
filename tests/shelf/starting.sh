#!/bin/bash
# Test what the shelf shows of an application that starts: its tile hops, one
# of its own if it has no other, until it has a new window. By the word of GIO
# on the session bus, by a key and by the menus. Runs Lumen on Xvfb and a
# session bus of its own.
#
#   tests/shelf/starting.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). Needs Xvfb,
# dbus-run-session, gdbus, python3-gi, xterm, xdotool and ImageMagick.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
if [ -z "${SHELF_TEST_BUS:-}" ]; then
    exec env SHELF_TEST_BUS=1 dbus-run-session -- "$0" "$@"
fi
PREFIX=${1:-/usr/local}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DISPLAY=${DISP:-:91}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; pkill -f "$WORK/" 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home/.local/share/applications" "$WORK/home/.config/autostart"
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config XDG_DATA_HOME=$WORK/home/.local/share
APPS=$XDG_DATA_HOME/applications

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else echo "not ok $n - $2"; fails=$((fails + 1)); fi
}
until_() {
    local i
    for i in $(seq 40); do "$@" && return 0; sleep 0.1; done
    return 1
}
entry() {  # name exec more: a desktop file
    printf '[Desktop Entry]\nType=Application\nName=%s\nIcon=%s\nExec=%s\n%b' \
        "$1" "$WORK/icon.svg" "$2" "${3:-}" >"$APPS/$1.desktop"
}
launched() {  # path [pid]: as GIO says it
    gdbus emit --session -o /org/gtk/gio/DesktopAppInfo \
        -s org.gtk.gio.DesktopAppInfo.Launched \
        "b'$1'" "''" "int64 ${2:-0}" "@as []" "@a{sv} {}" >/dev/null
}
row() { import -window root -crop 1000x55+0+350 +repage "$1"; }
# the pixels of the icon that only the applications of here have
icons() {
    row "$WORK/shot.png"
    convert "$WORK/shot.png" -fuzz 3% -fill black +opaque '#ff00ff' \
        -format '%[fx:int(mean.r*w*h+0.5)]' info:
}
tiles() { [ $((($(icons) + 700) / 1500)) = "$1" ]; }  # how many of them
# where the shelf begins
left() {
    row "$WORK/shot.png"
    convert "$WORK/shot.png" -crop 1000x1+0+30 +repage -fuzz 8% -trim \
        -format '%X' info: | tr -d +
}
hops() {  # x of a tile's middle: it moves within a second
    local i first= now
    for i in $(seq 10); do
        now=$(import -window root -crop "44x55+$(($1 - 22))+350" +repage rgb:- | md5sum)
        [ "${first:=$now}" = "$now" ] || return 0
        sleep 0.07
    done
    return 1
}
rests() { ! hops "$1"; }
lines() { [ "$(cat "$1" 2>/dev/null | wc -l)" = "$2" ]; }
alive() { kill -0 "$wm" 2>/dev/null; }
win() { xdotool search --classname "^$1\$" 2>/dev/null | tail -1; }
has() { [ -n "$(win "$1")" ]; }
away() { xdotool mousemove 500 200; sleep 0.6; }

printf '<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64"><rect width="64" height="64" fill="#ff00ff"/></svg>' >"$WORK/icon.svg"
cat >"$WORK/menu" <<'X2'
#!/bin/sh
sleep 0.8
exec xterm -name menu -class Menu -geometry 20x4+50+50
X2
chmod +x "$WORK/menu"
sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|<launcher></launcher>|<launcher>$WORK/menu</launcher>|
     s|^ *<keyboard>|&\
<keybind key=\"W-F1\"><action name=\"Execute\"><command>slow --by-key</command></action></keybind>\
<keybind key=\"W-F2\"><action name=\"Execute\"><command>true</command></action></keybind>\
<keybind key=\"W-F3\"><action name=\"Execute\"><command>rofi -show drun</command></action></keybind>\
<keybind key=\"W-F4\"><action name=\"Execute\"><command>pinned --new</command></action></keybind>|
     s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><previews>no</previews><pinsFile></pinsFile></shelf>|" \
    "$ROOT/data/rc.xml" |
    python3 -c '
import re, sys
print(re.sub(r"(<shelf>.*?)<pins>.*?</pins>",
             r"\1<pins><pin><name>Pin</name><icon>/none</icon><command>pinned --new</command>"
             r"<class>Pinned</class></pin></pins>",
             sys.stdin.read(), count=1, flags=re.S))' >"$WORK/rc.xml"
mkdir "$WORK/bin"
export PATH=$WORK/bin:$PATH
printf '#!/bin/sh\necho x >>%s/slow\nsleep ${SLOW:-2}\nexec xterm -name slow -class Slow -geometry 20x4+300+50\n' "$WORK" >"$WORK/bin/slow"
printf '#!/bin/sh\necho x >>%s/pin\nsleep 3\n' "$WORK" >"$WORK/bin/pinned"
printf '#!/bin/sh\nsleep 20\n' >"$WORK/bin/rofi"
chmod +x "$WORK/bin/"*
entry slow "slow %U"
entry rofi "rofi -show"
entry other "other"
entry third "third"
entry fourth "fourth"
entry fifth "fifth"
entry hidden "hidden" 'NoDisplay=true\n'
entry pinned "/opt/pinned --other"
cp "$APPS/other.desktop" "$HOME/.config/autostart/"

Xvfb "$DISPLAY" -screen 0 1000x420x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
# freed memory is filled with junk, so that using it shows
MALLOC_PERTURB_=165 "$PREFIX/bin/lumen-wm" --sm-disable \
    --config-file "$WORK/rc.xml" 2>"$WORK/wm.log" &
wm=$!
sleep 2.5
xdotool mousemove 500 200

launched "$APPS/other.desktop"; sleep 0.6
tiles 0; ok $? "what starts with the session shows nothing"

# keys
xdotool key super+F2; xdotool key super+F3; sleep 0.6
tiles 0; ok $? "a command without a window shows nothing"
pin=$(($(left) + 8 + 40 + 17 + 20))
rests $pin; ok $? "the pin rests"
xdotool key super+F4; sleep 0.2
hops $pin; ok $? "a key with a pin's command makes it hop"
until_ lines "$WORK/pin" 1
xdotool mousemove $pin 380 click 1; sleep 0.3; xdotool click 1; away
lines "$WORK/pin" 1 && hops $pin; ok $? "and a click then doesn't start it again"
"$PREFIX/bin/lumen-wm" --reconfigure; sleep 1.5
rests $pin && tiles 0; ok $? "read again, the configuration leaves nothing behind"
xdotool mousemove $pin 380 click 1; sleep 0.3; xdotool click 1; away
lines "$WORK/pin" 2; ok $? "two clicks on a pin start it once"
"$PREFIX/bin/lumen-wm" --reconfigure; sleep 1.5
# one that shows no window, and ends at once
cp "$WORK/bin/pinned" "$WORK/pinned"
printf '#!/bin/sh\necho x >>%s/ended\n' "$WORK" >"$WORK/bin/pinned"
xdotool mousemove $pin 380 click 1; sleep 0.3; xdotool click 1; sleep 0.5
lines "$WORK/ended" 1; ok $? "so do they one whose command ends at once"
sleep 3; xdotool click 1; away
lines "$WORK/ended" 2 && hops $pin; ok $? "which a later click starts again"
cp "$WORK/pinned" "$WORK/bin/pinned"
"$PREFIX/bin/lumen-wm" --reconfigure; sleep 1.5

xdotool key super+F1
until_ tiles 1; ok $? "a key that starts an application shows it"
at=$((pin + 24))      # the row grows to both sides
hops $at; ok $? "hopping"
xdotool mousemove $at 380 click 3; sleep 0.3; xdotool click 1; away
alive; ok $? "a click on it does no harm"
until_ has slow; sleep 1.5
tiles 0 && [ -n "$(win slow)" ]; ok $? "it is its window's once it has one"

# its window has a tile now: that one hops for the next
rests $at; ok $? "which rests"
launched "$APPS/slow.desktop"; sleep 0.3
hops $at && tiles 0; ok $? "but hops when another one is started"
SLOW=0 slow & sleep 1.5
until_ rests $((at - 24)); ok $? "until there is a new window"
pkill -f "name slow"; sleep 1

# the word on the bus
python3 -c 'import sys
from gi.repository import Gio
Gio.DesktopAppInfo.new_from_filename(sys.argv[1]).launch([], None)
Gio.bus_get_sync(Gio.BusType.SESSION).flush_sync()' "$APPS/slow.desktop"
until_ tiles 1; ok $? "one that GIO starts shows"
until_ has slow; sleep 1.5
tiles 0; ok $? "until its window does"
pkill -f "name slow"; sleep 1
launched "$APPS/other.desktop"
until_ tiles 1; ok $? "one that another program starts shows too"
launched "$APPS/other.desktop"; sleep 0.5
tiles 1; ok $? "once"
launched "$APPS/hidden.desktop"; launched "$APPS/rofi.desktop"
launched "$HOME/.config/autostart/other.desktop"; sleep 0.5
tiles 1; ok $? "not one without an icon in the menus, nor one without a window"
for i in third fourth fifth; do launched "$APPS/$i.desktop"; done; sleep 0.6
tiles 3; ok $? "and only so many at once"
xterm -name other -class Other -geometry 20x4+50+50 & other=$!
until_ tiles 2; ok $? "the window of one takes its place"
sleep 10
tiles 0; ok $? "and what never shows a window goes after a while"
kill $other
launched "$APPS/pinned.desktop"; sleep 0.3
hops $pin; ok $? "a pin hops for its application"
xterm -name pinned -class Pinned -geometry 20x4+50+50 & p=$!
sleep 1.8; rests $pin; ok $? "until it has a window"
sleep 0.5 & gone=$!
launched "$APPS/other.desktop" $gone; until_ tiles 1; sleep 5
tiles 0; ok $? "one whose process ends without a window goes sooner"

# a window's menu
xdotool mousemove $pin 380 click 3; sleep 0.5
xdotool key Down; sleep 0.2; xdotool key Return; away
until_ lines "$WORK/pin" 3 && hops $pin; ok $? "\"New window\" hops too"
"$PREFIX/bin/lumen-wm" --reconfigure; sleep 1.5
kill $p; sleep 1
xterm -name slow -class Slow -geometry 20x4+300+50 & sleep 1.5
xdotool mousemove $at 380 click 3; sleep 0.5
xdotool key Down; sleep 0.2; xdotool key Return; away
until_ lines "$WORK/slow" 4; ok $? "also that of a window that is no pin's"
hops $at; ok $? "which hops"
pkill -f "name slow -class Slow -geometry 20x4"; sleep 0.8
alive; ok $? "one that closes meanwhile does no harm"
sleep 3; pkill -f "name slow"

# a pin that goes while it hops, with another that does too
xdotool mousemove $pin 380 click 1; sleep 0.3; launched "$APPS/other.desktop"
xdotool click 3; sleep 0.4; xdotool key Down; sleep 0.1; xdotool key Down
sleep 0.1; xdotool key Return; away
alive && until_ tiles 1; ok $? "a pin that is taken away while it hops does no harm"
sleep 10; "$PREFIX/bin/lumen-wm" --reconfigure; sleep 1.5

# what is no such signal
b="gdbus emit --session -o /org/gtk/gio/DesktopAppInfo -s org.gtk.gio.DesktopAppInfo.Launched"
$b; $b "'$APPS/other.desktop'" "''" "int64 1" "@as []" "@a{sv} {}"
$b "b'$APPS/other.desktop'"
mkfifo "$APPS/pipe.desktop"; launched "$APPS/pipe.desktop"
launched /dev/zero; launched ""; launched "/none/such.desktop"; launched "../../x.desktop"
$b "b'/dev/zero.desktop'" "''" "int64 -5" "@as []" "{'startup-id': <int32 5>}"
sleep 1
alive && tiles 0; ok $? "strange words show nothing"

# icons without a size, and with one that takes seconds to draw
for size in 0 12000; do
    printf '<svg xmlns="http://www.w3.org/2000/svg" width="%s" height="%s"><rect width="100%%" height="100%%" fill="#ff00ff"/></svg>' \
        $size $size >"$WORK/$size.svg"
    printf '[Desktop Entry]\nType=Application\nName=x\nExec=size%s\nIcon=%s\n' \
        $size "$WORK/$size.svg" >"$APPS/size$size.desktop"
    was=$(left)
    launched "$APPS/size$size.desktop"; sleep 0.8
    alive && [ "$(left)" -lt "$was" ] && tiles 0
    ok $? "an icon of $size by $size pixels isn't drawn, but its tile is there"
done
sleep 11
sent=
for i in $(seq 40); do
    launched "$APPS/other.desktop" & sent="$sent $!"
    launched "$APPS/none$i.desktop" & sent="$sent $!"
done
wait $sent 2>/dev/null
until_ tiles 1; ok $? "nor do many of them do harm"
"$PREFIX/bin/lumen-wm" --reconfigure; launched "$APPS/third.desktop"; sleep 1.5
alive; ok $? "nor one that comes while the configuration is read"
sleep 11

# the first tile, lighter while it is pressed, wherever the row begins
pressed() {
    import -window root -crop "1x1+$(($(left) + 12))+380" +repage "$WORK/dot.png"
    [ "$(convert "$WORK/dot.png" -format '%[fx:int(255*p{0,0}.r)]' info:)" -gt "$1" ]
}
xdotool mousemove $(($(left) + 28)) 380; sleep 0.6
for tint in $(seq 0 5 255); do pressed $tint || break; done
! pressed $((tint + 20)); ok $? "the start menu's tile rests"
xdotool click 1; sleep 0.15
pressed $((tint + 20)); ok $? "it is pressed at once"
until_ has menu; sleep 0.3
! pressed $((tint + 20)); ok $? "until the menu shows"
xdotool mousemove $(($(left) + 28)) 380 click 1; sleep 0.1; kill $(pgrep -f "name menu"); sleep 0.4
! pressed $((tint + 20)); ok $? "or goes"
alive; ok $? "and Lumen is still running"

echo "1..$n"
if [ $fails != 0 ]; then
    sed 's/^/# wm: /' "$WORK/wm.log"
    exit 1
fi
