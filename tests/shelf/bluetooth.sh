#!/bin/bash
# Test Bluetooth on the shelf against a BlueZ of its own (fake_bluez.py) on a
# bus of its own: the glyph, its zoom, and the panel with the devices and the
# codes. What openbox/bluetooth.c does by itself is in bluetooth-client.sh.
#
#   tests/shelf/bluetooth.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). LUMEN names another
# binary. Needs Xvfb, xdotool, ImageMagick, dbus-daemon and python3 with
# GObject; without the last two it is skipped. KEEP=dir keeps pictures.
set -u
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
command -v dbus-daemon >/dev/null && python3 -c 'from gi.repository import Gio' 2>/dev/null ||
    { echo "1..0 # SKIP no dbus-daemon or python3-gi"; exit 0; }
export DISPLAY=${DISP:-:93}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home" "$WORK/run" "$WORK/bin"
chmod 700 "$WORK/run"
# never the user's own
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config XDG_RUNTIME_DIR=$WORK/run \
    DBUS_SYSTEM_BUS_ADDRESS=unix:path=$WORK/bus PULSE_SERVER=unix:$WORK/none PATH=$WORK/bin:$PATH
unset DBUS_SESSION_BUS_ADDRESS PIPEWIRE_REMOTE

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else
        echo "not ok $n - $2"; fails=$((fails + 1))
        [ -z "${KEEP:-}" ] || import -window root "$KEEP/fail$n.png"
        sed 's/^/# bluez: /' "$WORK/bluez.err" 2>/dev/null | tail -4
    fi
}
until_() {
    local i
    for i in $(seq 40); do "$@" && return 0; sleep 0.1; done
    return 1
}
bluez() {
    rm -f "$WORK/bluez.in"; mkfifo "$WORK/bluez.in"; : >"$WORK/calls"
    python3 "$ROOT/tests/shelf/fake_bluez.py" "$WORK/calls" <"$WORK/bluez.in" 2>"$WORK/bluez.err" &
    exec 5>"$WORK/bluez.in"
    until_ grep -q ready "$WORK/calls" || { echo "not ok - the fake BlueZ starts"; cat "$WORK/bluez.err"; exit 1; }
}
tell() { echo "$*" >&5; }
asked() { grep -qx -- "$1" "$WORK/calls"; }

printf '#!/bin/sh\necho "$@" >>%s/settings\n' "$WORK" >"$WORK/bin/lumen-settings"
printf '#!/bin/sh\necho "Volume: 0.40"\n' >"$WORK/bin/wpctl"
chmod +x "$WORK/bin/"*
sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|<clock>[^<]*<|<clock>88:88<|
     s|<date>[^<]*<|<date>HHHH<|
     s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><network></network></shelf>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"
sed 's|</shelf>|<bluetooth>no</bluetooth></shelf>|' "$WORK/rc.xml" >"$WORK/no.xml"

dbus-daemon --session --nofork --nopidfile --address="$DBUS_SYSTEM_BUS_ADDRESS" >/dev/null 2>&1 &
Xvfb "$DISPLAY" -screen 0 1000x700x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" >"$WORK/wm.log" 2>&1 &
WM=$!
sleep 2

# where things are: the glyph, left of the volume, and the panel over it
# (openbox/bluetooth-panel.c), which ends at BOTTOM
GX=545 GY=656 PX=$((545 - 150)) BOTTOM=618
at() { xdotool mousemove "$1" "$2"; }
click() { at "$1" "$2"; xdotool click "${3:-1}"; }
shot() { import -window root "$WORK/$1.png"; [ -z "${KEEP:-}" ] || cp "$WORK/$1.png" "$KEEP"; }
part() { convert "$WORK/$1.png" -crop "$2" +repage "$WORK/part-$1.png"; }
differ() { # picture, picture, area: how many pixels are not the same
    part "$1" "$3"; part "$2" "$3"
    [ "$(compare -metric AE "$WORK/part-$1.png" "$WORK/part-$2.png" null: 2>&1 |
        awk '{ printf "%d", $1 }')" -gt "${4:-4}" ]
}
GLYPH=30x40+$((GX - 15))+636
PANEL=280x90+$((PX + 10))+$((BOTTOM - 100))
is_open() { shot now; differ now closed "$PANEL" 2000; }
is_closed() { ! is_open; }
# the settings that start have a tile on the shelf, which moves what is on it;
# it goes, as these never have a window
DOCK=150x40+350+636
starts() { shot now; differ now closed "$DOCK" 50; }
rests() { ! starts; }
top() { echo $((BOTTOM - 139 - 34 * $1)); }     # with that many devices (one row for none)
row() { click $((PX + 100)) $(($(top "$1") + 50 + 34 * $2 + 17)); }  # of so many, the nth
search() { click $((PX + 100)) $((BOTTOM - 61)); }
settings() { click $((PX + 100)) $((BOTTOM - 27)); }
# not at once: a click just as they come up is for what was there before
no() { sleep 0.7; click $((PX + 80)) $((BOTTOM - 32)); }
yes_() { sleep 0.7; click $((PX + 220)) $((BOTTOM - 32)); }
away() { at 100 100; sleep 0.3; }
toggle() { click "$GX" "$GY"; sleep 0.3; }

away; shot bare
bluez; sleep 0.8; shot closed
differ closed bare 400x60+300+630 300; ok $? "an adapter brings its glyph"
tell power off; sleep 0.5; shot off; differ off closed "$GLYPH"; ok $? "it says when it is off"
tell power on; sleep 0.6
tell add Headphones paired battery=80; tell add Keyboard paired; sleep 0.5
shot closed

# over the glyph: only a copy larger than it gets there
AROUND=30x6+$((GX - 15))+642
zooms() { # command: pictures around the change, any of them may catch it
    local i
    for i in 0 1 2 3 4 5 6 7; do
        { sleep "0.$((i * 5 / 10))$((i * 5 % 10))"; shot "moving$i"; } &
        shots[i]=$!
    done
    tell "$@"
    wait "${shots[@]}"; sleep 0.4; shot still
    for i in 0 1 2 3 4 5 6 7; do
        differ "moving$i" still "$AROUND" 10 && return 0
    done
    return 1
}
zooms set Headphones connected=1; ok $? "it zooms when a device connects"
differ still closed "$GLYPH"; ok $? "and says that there is one"
zooms set Headphones connected=0; ok $? "it zooms when it goes"

toggle; is_open; ok $? "a click opens the panel"
shot panel
row 2 0; until_ asked "Connect Headphones"; ok $? "a click on a device connects it"
until_ grep -q "Connect Headphones" "$WORK/calls"; sleep 0.4; away; shot on
differ on panel "280x34+$((PX + 10))+$(($(top 2) + 50))"; ok $? "and its row says so"
is_open; ok $? "the panel stays"
row 2 0; until_ asked "Disconnect Headphones"; ok $? "another click disconnects it"
tell set Keyboard connect=br-connection-page-timeout; row 2 1; sleep 0.4; away; shot error
differ error on "280x34+$((PX + 10))+$(($(top 2) + 84))" 60; ok $? "what fails is told in its row"
xdotool key Escape; until_ is_closed; ok $? "Escape closes it"
click "$GX" "$GY" 3; sleep 0.3; is_open; ok $? "the right button opens it too"
click 100 100; until_ is_closed; ok $? "a click elsewhere closes it"
click "$GX" "$GY"; sleep 0.3; settings; until_ grep -qsx bluetooth "$WORK/settings"; ok $? "the settings open"
until_ is_closed; ok $? "and the panel goes"
until_ starts; ok $? "they show on the shelf while they start"
away; sleep 1; until_ rests; ok $? "and no more when they end"

toggle; click $((PX + 270)) $(($(top 2) + 30)); until_ asked "Set /org/bluez/hci0 org.bluez.Adapter1 Powered False"; ok $? "the switch switches it off"
sleep 0.8; click $((PX + 270)) $((BOTTOM - 105 + 30)); until_ asked "Set /org/bluez/hci0 org.bluez.Adapter1 Powered True"; ok $? "and on"
sleep 0.8        # a click counts for what has been there for 0.6 s

# new devices, and their codes
tell add Phone pair=confirm:42; search; until_ asked "StartDiscovery /org/bluez/hci0"; ok $? "it looks for devices"
sleep 0.8; row 3 2; until_ asked "Pair Phone"; ok $? "a click on a new one pairs it"
sleep 0.4; away; shot confirm
yes_; until_ asked "agent RequestConfirmation ok "; ok $? "the code is confirmed in the panel"
until_ asked "Connect Phone"; ok $? "and it connects"
sleep 0.8
tell add Remote pair=confirm:43; search; sleep 0.8; row 4 3; until_ asked "Pair Remote"; sleep 0.4
no; until_ asked "agent RequestConfirmation error org.bluez.Error.Rejected"; ok $? "or refused"
sleep 0.8
tell del Remote; tell add Pad pair=passkey:123456; search; sleep 0.8; row 4 3; until_ asked "Pair Pad"; sleep 0.4
xdotool type --delay 40 "12x3457"; xdotool key BackSpace; xdotool type --delay 40 6; sleep 0.2; shot typing
xdotool key Return; until_ asked "agent RequestPasskey ok 123456"; ok $? "a number is typed"
until_ asked "Connect Pad"; ok $? "and it is the right one"
sleep 0.8; tell add Tv pair=confirm:44; search; sleep 0.8; row 5 4; until_ asked "Pair Tv"; sleep 0.4
: >"$WORK/calls"; click 100 100; until_ asked "agent RequestConfirmation error org.bluez.Error.Rejected"; ok $? "closing the panel refuses"
until_ asked "StopDiscovery /org/bluez/hci0" || ! asked "StartDiscovery /org/bluez/hci0"; until_ is_closed; ok $? "and closes it"

# what comes up under the pointer is not what was meant. The list: Headphones,
# Keyboard, Pad and Phone
tell del Tv; sleep 0.4; toggle; search; until_ asked "StartDiscovery /org/bluez/hci0"; sleep 0.8
at $((PX + 100)) $(($(top 4) + 50 + 34 * 3 + 17)); sleep 0.1; tell add Stranger; sleep 0.15; xdotool click 1; sleep 0.4
! asked "Pair Stranger"; ok $? "a new device under the pointer isn't paired by a click for another"
sleep 0.5; xdotool click 1; until_ asked "Pair Stranger"; ok $? "but by one for it"
xdotool key Escape; until_ is_closed; tell del Stranger; sleep 0.3
tell add Dbl pair=confirm:45; toggle; search; sleep 0.8; row 5 4; until_ asked "Pair Dbl"; sleep 0.8
rm -f "$WORK/settings"; at $((PX + 220)) $((BOTTOM - 32)); xdotool click --repeat 2 --delay 120 1; sleep 0.5
[ ! -e "$WORK/settings" ] && is_open; ok $? "a double click on Pair doesn't open the settings"
xdotool key Escape; until_ is_closed; tell del Dbl

# one that asks on its own
away; tell set Pad connected=0; tell set Phone connected=0; sleep 1; shot closed
tell add Guest; tell ask Guest confirm:8; sleep 0.5; is_closed; ok $? "one that asks on its own doesn't open it"
beats() { local i; for i in $(seq 30); do shot beat; differ beat closed "$AROUND" 10 && return 0; sleep 0.03; done; return 1; }
beats; ok $? "the glyph beats"
toggle; is_open; ok $? "and a click shows what it asks"
xdotool key Return; sleep 0.3; ! grep -q "asked Guest" "$WORK/calls"; ok $? "no key lets it in"
is_open; ok $? "and the question stays"
yes_; until_ asked "asked Guest True"; ok $? "a click does"
xdotool key Escape; until_ is_closed

# a click meant for a device is no answer to what came up under it
toggle; before=$(grep -c "agent RequestConfirmation ok" "$WORK/calls"); tell ask Guest confirm:9; sleep 0.15; click $((PX + 220)) $((BOTTOM - 32)); sleep 0.3
[ "$(grep -c "agent RequestConfirmation ok" "$WORK/calls")" = "$before" ]; ok $? "a click just as it comes up doesn't answer"
xdotool key Escape; until_ is_closed
tell add Evil; tell ask Guest confirm:10; sleep 0.3; toggle; sleep 0.7; at $((PX + 220)) $((BOTTOM - 32))
printf 'cancel\nask Evil confirm:11\n' >&5; sleep 0.06; xdotool click 1; sleep 0.4
! asked "asked Evil True"; ok $? "nor one for the question that was there before"
xdotool key Escape; until_ is_closed

toggle; tell adapter off; until_ is_closed; ok $? "without the adapter the panel goes"
sleep 0.4; shot gone; ! differ gone bare 400x60+300+630 300; ok $? "and the glyph"
tell adapter on; sleep 0.6
tell add One paired; sleep 0.3; toggle; is_open; tell die; until_ is_closed; ok $? "or without BlueZ"
exec 5>&-
kill -0 $WM; ok $? "the window manager is still there"
bluez; sleep 0.6
cp "$WORK/no.xml" "$WORK/rc.xml"; kill -USR2 $WM; sleep 2; shot no
kill -0 $WM; ok $? "it reads its configuration again"
! differ no bare 400x60+300+630 300; ok $? "<bluetooth>no</bluetooth> hides it"
! grep -qiE "critical|assert" "$WORK/wm.log"; ok $? "nothing to complain about"
grep -iE "critical|assert" "$WORK/wm.log" | head -3
echo "1..$n"
exit $((fails > 0))
