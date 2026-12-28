#!/bin/bash
# Test the network on the shelf against a NetworkManager of its own
# (fake_nm.py) on a bus of its own, and a cable that is only some files: the
# glyph, its zoom, and the panel with the networks and the password. What
# openbox/network.c does by itself is in network-client.sh.
#
#   tests/shelf/network.sh [PREFIX]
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
export DISPLAY=${DISP:-:92}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home" "$WORK/run" "$WORK/bin" "$WORK/net/lo/device" "$WORK/net/lo/statistics"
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
        tail -3 "$WORK/calls" 2>/dev/null | sed 's/^/# asked: /'
        sed 's/^/# nm: /' "$WORK/nm.err" 2>/dev/null | tail -4
    fi
}
until_() {
    local i
    for i in $(seq 40); do "$@" && return 0; sleep 0.1; done
    return 1
}
nm() {
    rm -f "$WORK/nm.in"; mkfifo "$WORK/nm.in"; : >"$WORK/calls"
    python3 "$ROOT/tests/shelf/fake_nm.py" "$WORK/calls" <"$WORK/nm.in" 2>"$WORK/nm.err" &
    exec 5>"$WORK/nm.in"
    until_ grep -q ready "$WORK/calls" || { echo "not ok - the fake NetworkManager starts"; cat "$WORK/nm.err"; exit 1; }
}
tell() { echo "$*" >&5; }
asked() { grep -qx -- "$1" "$WORK/calls"; }

# a card whose cable is in: the kernel's files, with the name of one that has an
# address everywhere
echo 1 >"$WORK/net/lo/type"; echo up >"$WORK/net/lo/operstate"; echo 1000 >"$WORK/net/lo/speed"
echo 5000 >"$WORK/net/lo/statistics/rx_bytes"; echo 5000 >"$WORK/net/lo/statistics/tx_bytes"
printf '#!/bin/sh\necho settings >>%s/settings\n' "$WORK" >"$WORK/bin/nm-connection-editor"
printf '#!/bin/sh\necho "$@" >>%s/nmcli\n' "$WORK" >"$WORK/bin/nmcli"
printf '#!/bin/sh\necho "Volume: 0.40"\n' >"$WORK/bin/wpctl"
chmod +x "$WORK/bin/"*
sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|<clock>[^<]*<|<clock>88:88<|
     s|<date>[^<]*<|<date>HHHH<|
     s|</shelf>|<lanDir>$WORK/net</lanDir><battery>no</battery><tray>no</tray><bluetooth>no</bluetooth></shelf>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"
sed "s|</shelf>|<network><list>echo '*:70:--:Mine'</list><connect>echo %s >$WORK/joined</connect></network></shelf>|" \
    "$WORK/rc.xml" >"$WORK/own.xml"

dbus-daemon --session --nofork --nopidfile --address="$DBUS_SYSTEM_BUS_ADDRESS" >/dev/null 2>&1 &
Xvfb "$DISPLAY" -screen 0 1000x700x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" >"$WORK/wm.log" 2>&1 &
WM=$!
sleep 2

# where things are: the glyphs, and the panel over them
# (openbox/network-panel.c), which ends at BOTTOM
GX=588 GY=656 LX=542 BOTTOM=618 PX=$((588 - 150))
at() { xdotool mousemove "$1" "$2"; }
click() { at "$1" "$2"; xdotool click "${3:-1}"; }
shot() { import -window root "$WORK/$1.png"; [ -z "${KEEP:-}" ] || cp "$WORK/$1.png" "$KEEP"; }
part() { convert "$WORK/$1.png" -crop "$2" +repage "$WORK/part-$1.png"; }
differ() { # picture, picture, area, more than so many pixels
    part "$1" "$3"; part "$2" "$3"
    [ "$(compare -metric AE "$WORK/part-$1.png" "$WORK/part-$2.png" null: 2>&1 |
        awk '{ printf "%d", $1 }')" -gt "${4:-4}" ]
}
GLYPH=30x40+$((GX - 15))+636
PANEL=280x60+$((PX + 10))+$((BOTTOM - 62))
is_open() { shot now; differ now closed "$PANEL" 1500; }
is_closed() { ! is_open; }
# the settings that start have a tile on the shelf, which moves what is on it;
# it goes, as these never have a window
DOCK=150x40+350+636
starts() { shot now; differ now closed "$DOCK" 50; }
rests() { ! starts; }
# of so many networks, the nth from 0; with the cable and the settings under
row_y() { echo $((BOTTOM - 143 - 34 * ($1 - 1 - $2))); }
row() { click $((PX + 100)) "$(row_y "$1" "$2")"; }
switch() { click $((PX + 272)) $((BOTTOM - 146 - 34 * $1)); }
settings() { click $((PX + 100)) $((BOTTOM - 27)); }
no() { sleep 0.7; click $((PX + 80)) $((BOTTOM - 32)); }
yes_() { sleep 0.7; click $((PX + 220)) $((BOTTOM - 32)); }
away() { at 100 100; sleep 0.3; }
toggle() { click "$GX" "$GY"; sleep 0.3; }
typed() { xdotool type --delay 30 "$1"; }

# without NetworkManager: it informs, and that is all. The cable's glyph is
# elsewhere: there is no other one.
away; shot closed
click 525 "$GY"; sleep 0.4; shot cable
C=280x50+$((525 + 17 - 140))+$((BOTTOM - 60))
differ cable closed "$C" 1500; ok $? "a click on the cable opens the panel, without NetworkManager"
! differ cable closed "280x30+$((525 + 17 - 140))+$((BOTTOM - 115))" 100; ok $? "with no more than the cable and its address"
echo down >"$WORK/net/lo/operstate"; sleep 3; shot gone
! differ gone closed 400x100+300+500 100; ok $? "the cable goes, and the panel with it"
echo up >"$WORK/net/lo/operstate"; sleep 3; shot bare
! differ bare closed 500x60+250+630 300; ok $? "and comes back"

nm; sleep 0.8; shot closed
differ closed bare 500x60+250+630 300; ok $? "a Wi-Fi card brings its glyph"
[ ! -e "$WORK/nmcli" ]; ok $? "no command is run for it"
tell power off; sleep 0.5; shot off; differ off closed "$GLYPH"; ok $? "it says when it is off"
tell power on; sleep 0.5
tell save Home sec=psk password=homepass; tell ap Home sec=psk strength=80 password=homepass
tell ap Near sec=psk strength=60 password=rightpass; tell ap Cafe strength=40; tell ap Work sec=eap strength=20; sleep 0.6
shot closed

AROUND=30x6+$((GX - 15))+642      # over the glyph: only a larger copy gets there
zooms() { # command: pictures around the change, any of them may catch it
    local i
    for i in 0 1 2 3 4 5 6 7 8 9; do
        { sleep "0.$((i * 5 / 10))$((i * 5 % 10))"; shot "moving$i"; } &
        shots[i]=$!
    done
    "$@"
    wait "${shots[@]}"; sleep 0.4; shot still
    for i in 0 1 2 3 4 5 6 7 8 9; do
        differ "moving$i" still "$AROUND" 10 && return 0
    done
    return 1
}
zooms tell other Home; ok $? "it zooms when it connects"
differ still closed "$GLYPH" 20; ok $? "and shows the signal"
tell set Home strength=20; sleep 0.4; shot weak; differ weak still "$GLYPH" 10; ok $? "which is followed"
tell set Home strength=80; sleep 0.3
zooms tell power off; ok $? "it zooms when it goes"
tell power on; sleep 0.5; shot closed

toggle; is_open; ok $? "a click opens the panel"
until_ asked Scan; ok $? "and looks for networks"
row 4 0; until_ asked "Activate Home Home"; ok $? "a click on a saved one connects it"
until_ asked "up Home"; sleep 0.4; away; shot on
is_open; ok $? "the panel stays"
row 4 0; until_ asked Disconnect; ok $? "another click disconnects it"
sleep 0.4; away; shot list; differ on list "280x34+$((PX + 10))+$(($(row_y 4 0) - 17))"; ok $? "and its row says so"
row 4 2; until_ asked "Add Cafe"; ok $? "an open one needs nothing"
sleep 0.5

# the password
row 4 1; sleep 0.4; shot ask; differ ask list "$PANEL" 1500; ok $? "one with a password asks for it"
! grep -q "Add Near" "$WORK/calls"; ok $? "before anything is tried"
typed short; xdotool key Return; sleep 0.3; ! grep -q "Add Near" "$WORK/calls"; ok $? "one too short isn't sent"
shot dots; sleep 0.4; click $((PX + 150)) $((BOTTOM - 78)); sleep 0.2; shot shown
differ dots shown "260x36+$((PX + 20))+$((BOTTOM - 96))" 30; ok $? "it shows when it is asked to"
for _ in 1 2 3 4 5; do xdotool key BackSpace; done; typed 'wrong pass'; xdotool key Return
until_ asked "Add Near with wrong pass"; ok $? "Enter sends it"
until_ asked "Delete Near"; sleep 0.4; away; shot wrong
differ wrong list "200x34+$((PX + 10))+$(($(row_y 4 1) - 17))" 60; ok $? "a wrong one is told in its row"
row 4 1; sleep 0.3; typed rightpass; yes_; until_ asked "Add Near with rightpass"; ok $? "the button sends it too"
until_ asked "up Near"; ok $? "and it connects"
sleep 0.3; row 4 1; until_ asked Disconnect; tell forget Near; sleep 0.6; row 4 1; sleep 0.3; typed rightpass; no; sleep 0.3
[ "$(grep -c "Add Near with rightpass" "$WORK/calls")" = 1 ] && is_open; ok $? "Cancel goes back to the list"
sleep 0.5; row 4 1; sleep 0.3; typed abc; xdotool key Escape; sleep 0.3; is_open; ok $? "so does Escape"
xdotool key Escape; until_ is_closed; ok $? "and another one closes the panel"
# Cafe, that is connected, and Home, that is saved, are before it now
times() { [ "$(grep -cx -- "$2" "$WORK/calls")" = "$1" ]; }
toggle; row 4 2; sleep 0.3; typed rightpass; tell del Near; sleep 0.4; xdotool key Return; sleep 0.3
is_open; ok $? "the network may go while it is typed"
tell ap Near sec=psk strength=60 password=rightpass; sleep 0.4; xdotool key Return
until_ times 2 "Add Near with rightpass" && until_ times 2 "up Near"; ok $? "what was typed is still there when it is back"
xdotool key Escape; until_ is_closed

# a keyboard with dead keys, as in Spanish. The keys are named by what is on them
# in an American one.
if command -v setxkbmap >/dev/null && setxkbmap es 2>/dev/null; then
    tell ap Keys sec=psk strength=5; sleep 0.4; toggle; sleep 0.3; row 5 4; sleep 0.4
    code() { xdotool key "$@"; sleep 0.05; }
    typed abcd; code 34; code 65; code shift+34; code 65            # ` and ^, with a space
    code 48; code 26; code shift+48; code 30                        # ´ and e, ¨ and u
    code 47; code ISO_Level3_Shift+11                               # ñ, and @ with AltGr
    code super+l; code alt+x; code ctrl+v; sleep 0.2; code Return
    until_ grep -q "Add Keys" "$WORK/calls"; grep -qxF 'Add Keys with abcd`^éüñ@' "$WORK/calls"; ok $? "what dead keys and AltGr make can be typed, and a shortcut types nothing"
    grep "Add Keys" "$WORK/calls" | sed 's/^/# /'
    setxkbmap us; xdotool key Escape; until_ is_closed; tell del Keys; sleep 0.4
fi

# a saved one that failed: its password may be tried again. Nothing is connected,
# and it is after Home
tell power off; tell power on; sleep 0.5
tell forget Near; tell save Near sec=psk password=rightpass; tell set Near connect=7; sleep 0.4; toggle; row 4 1; until_ asked "Activate Near Near"; sleep 0.6
tell set Near connect=ok; row 4 1; sleep 0.4; shot again; before=$(grep -cx "up Near" "$WORK/calls"); xdotool key Return
until_ times $((before + 1)) "up Near"; ok $? "one that failed may be tried with the password it has"
! grep -q "Update Near" "$WORK/calls"; ok $? "that stays as it was"
sleep 0.7; row 4 1; sleep 0.8; : >"$WORK/calls"; at $((PX + 100)) "$(row_y 4 1)"; xdotool click --repeat 2 --delay 150 1; until_ asked "up Near"; sleep 0.4
! asked Disconnect; ok $? "a double click connects, and no more"
xdotool key Escape; until_ is_closed; tell power off; tell power on; tell forget Near; sleep 0.5

# what comes up under the pointer is not what was meant
tell power off; tell power on; sleep 0.5; toggle; sleep 0.5; : >"$WORK/calls"
at $((PX + 100)) "$(row_y 4 3)"; sleep 0.1; tell ap Trap strength=10; sleep 0.12; xdotool click 1; sleep 0.3
! grep -q "Add Trap" "$WORK/calls"; ok $? "a new network under the pointer isn't joined by a click for another"
sleep 0.5; xdotool click 1; until_ asked "Add Trap"; ok $? "but by one for it"
xdotool key Escape; until_ is_closed; tell del Trap; tell power off; tell power on; sleep 0.5

# more networks than fit
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do tell ap Net$i strength=$((i == 12 ? 1 : 15)); done; sleep 0.8
toggle; away; shot top; at $((PX + 100)) "$(row_y 10 5)"
xdotool click --repeat 12 --delay 30 5; away; shot end; differ end top "280x300+$((PX + 10))+$((BOTTOM - 440))" 300; ok $? "the wheel shows the rest"
: >"$WORK/calls"; row 10 9; until_ asked "Add Net12"; ok $? "down to the last one, and a click is for what is there now"
xdotool key Escape; until_ is_closed
tell power off; tell power on; for i in 1 2 3 4 5 6 7 8 9 10 11 12; do tell del Net$i; done; sleep 0.6

# the rest
toggle; row 4 3; until_ grep -qs settings "$WORK/settings"; ok $? "one that needs more opens the settings"
until_ is_closed; ok $? "and the panel goes"
until_ starts; ok $? "they show on the shelf while they start"
away; sleep 1; until_ rests; ok $? "and no more when they end"
rm "$WORK/settings"; toggle; settings; until_ grep -qs settings "$WORK/settings"; ok $? "so does their row"
away; sleep 2; until_ rests; click "$LX" "$GY"; sleep 0.3; shot cable; differ cable closed 280x90+410+520 1500; ok $? "the cable's glyph opens the same"
click 100 100; until_ is_closed; ok $? "a click elsewhere closes it"
toggle; switch 4; until_ asked "Set WirelessEnabled False"; ok $? "the switch switches it off"
sleep 0.8; switch 0; until_ asked "Set WirelessEnabled True"; ok $? "and on"
sleep 0.5; tell die; sleep 0.6; shot dead; exec 5>&-
kill -0 $WM; ok $? "NetworkManager goes with the panel open"
xdotool key Escape; sleep 0.3; nm; sleep 0.6

# the user's own commands
tell ap Near sec=psk strength=60; cp "$WORK/own.xml" "$WORK/rc.xml"; kill -USR2 $WM; sleep 2.5
: >"$WORK/calls"; shot closed; click "$GX" "$GY"; sleep 0.5; shot menu; differ menu closed 300x120+438+500 500; ok $? "a <network> of rc.xml has its own menu"
! asked Scan; ok $? "and NetworkManager is left alone"
xdotool key Escape
sed "s|<shelf>|<shelf><enabled>no</enabled>|; 0,/<enabled>yes</s//<enabled>no</" "$WORK/own.xml" >"$WORK/rc.xml"; sed -i "s|<network>.*</network>||" "$WORK/rc.xml"; kill -USR2 $WM; sleep 2
kill -0 $WM; ok $? "the window manager is still there"
! grep -qiE "critical|assert" "$WORK/wm.log"; ok $? "nothing to complain about"
grep -iE "critical|assert" "$WORK/wm.log" | head -3
echo "1..$n"
exit $((fails > 0))
