#!/bin/bash
# Test the cards over the weather and the music: they open with the pointer on
# their islands and go without it. Runs Lumen on Xvfb and a bus of its own,
# with a player of its own (fake_player.py).
#
#   tests/shelf/popups.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local); LUMEN names another
# binary, and KEEP a directory for the pictures. Needs Xvfb, dbus-daemon,
# xdotool, xwininfo, ImageMagick and python3 with GObject.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
command -v dbus-daemon >/dev/null && python3 -c 'from gi.repository import Gio' 2>/dev/null ||
    { echo "1..0 # SKIP no dbus-daemon or python3-gi"; exit 0; }
export DISPLAY=${DISP:-:92}
WORK=$(mktemp -d) || exit 1
trap 'exec 5>&-; kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home"
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config
export DBUS_SESSION_BUS_ADDRESS=unix:path=$WORK/bus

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
# the card, "x y width height", or nothing; it is as wide as no other window
card() {
    xwininfo -root -children | sed -n 's/^ *0x.* \([0-9]*\)x\([0-9]*\)+[-0-9]*+[-0-9]*  +\([-0-9]*\)+\([-0-9]*\)$/\3 \4 \1 \2/p' |
        awk '$3 == 320 && $4 > 60 { print; exit }'
}
opened() { [ -n "$(card)" ]; }
gone() { ! opened; }
high() { [ "$(card | cut -d' ' -f4)" = "$1" ]; }
at() { xdotool mousemove "$1" "$2"; }
shot() { [ -n "${KEEP:-}" ] && import -window root "$KEEP/$1.png"; }
player() { echo "$*" >&5; }
asked() { grep -qx -- "$1" "$WORK/player"; }

# what the islands show, from files that the test writes
weather() { printf '%b' "$1" >"$WORK/weather"; }
music() { printf '%s\n' "$@" >"$WORK/music"; }
SHORT='27°\nCloudy\nThu|29°|sun\nFri|30°|cloud-sun\nSat|28°|rain\n'
LONG="$SHORT\nfact|Feels like|31°\nfact|Humidity|81%\nfact|Wind|19 km/h\nfact|Rain|0.4 mm\n"
for h in 21 22 23 00 01 02; do LONG="${LONG}hour|${h}h|2${h:1}°|cloud\n"; done
for d in Thursday Friday Saturday Sunday Monday Tuesday Wednesday; do LONG="${LONG}day|$d|sun|14°|29°|10%\n"; done
LONG="${LONG}foot|Sun 06:32 – 20:54\n"
weather "$LONG"; music Playing One "Band, Friend"
config() {
    sed "0,/<enabled>no</s//<enabled>yes</
         s|<material>theme<|<material>dark<|
         s|<previews>yes<|<previews>$1<|
         s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><media><command>cat $WORK/music</command><previous>echo prev >>$WORK/did</previous><toggle>echo toggle >>$WORK/did</toggle><next>echo next >>$WORK/did</next><interval>1</interval></media><weather><command>cat $WORK/weather</command><interval>1</interval></weather></shelf>|" \
        "$ROOT/data/rc.xml" >"$WORK/rc.xml"
}
config yes

Xvfb "$DISPLAY" -screen 0 1200x800x24 -nolisten tcp >/dev/null 2>&1 &
dbus-daemon --session --nofork --nopidfile --address="$DBUS_SESSION_BUS_ADDRESS" >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1; until_ test -S "$WORK/bus"
mkfifo "$WORK/in"
python3 "$ROOT/tests/shelf/fake_player.py" org.mpris.MediaPlayer2.lister list <"$WORK/in" >"$WORK/player" 2>&1 & PLAYER=$!
exec 5>"$WORK/in"
until_ asked ready
at 600 200
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" 2>"$WORK/err" 5>&- &
WM=$!
until_ sh -c 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id"'
sleep 2.2

# where the islands are: along the shelf, the first place where each opens
Y=756
find_() {
    local x
    for x in $(seq "$1" 40 1150); do
        at "$x" $Y; sleep 0.55
        opened && { echo "$x"; return; }
    done
}
MX=$(find_ 100); at 600 200; until_ gone
read -r _ _ _ mh <<<"$(at "$MX" $Y; until_ opened; sleep 0.4; card)"
[ -n "$MX" ]; ok $? "the music opens its card (at ${MX:-nowhere}, $mh high)"
shot music
read -r cx cy cw ch <<<"$(card)"
[ $((cy + ch)) -le 728 ] && [ "$cx" -ge 8 ]; ok $? "over the shelf ($cx $cy $cw $ch)"

at $((cx + 160)) $((cy + 100)); sleep 0.6; opened; ok $? "it stays with the pointer in it"
rm -f "$WORK/did"
BY=$((cy + 16 + 72 + 6 + 26 + 4 + 16))
for x in 114 160 206; do at $((cx + x)) $BY; sleep 0.1; xdotool click 1; sleep 0.3; done
[ "$(paste -sd' ' "$WORK/did")" = "prev toggle next" ]; ok $? "its buttons are the island's ($(paste -sd' ' "$WORK/did"))"
at $((cx + 100)) $((BY + 16 + 34 + 26 + 13)); sleep 0.3; shot tracks; xdotool click 1
until_ asked "GoTo /t/2"; ok $? "a click on a track plays it"
until_ high $((ch - 26)) || { music Playing Three "Band, Friend"; until_ high $((ch - 52)); }
ok $? "and the list is shorter ($(card), was $ch)"
at 600 200; until_ gone; ok $? "it goes when the pointer leaves"
calls=$(wc -l <"$WORK/player"); player track 0; sleep 0.8; [ "$(grep -c GetTracks "$WORK/player")" = "$(head -n "$calls" "$WORK/player" | grep -c GetTracks)" ]
ok $? "and then the player is asked nothing"

# a long list: six at a time, and the wheel
player tracks One T2 T3 T4 T5 T6 T7 T8 T9 T10; music Playing One "Band, Friend"; sleep 1.5
at "$MX" $Y; until_ opened; until_ high $((mh + 78)); ok $? "six tracks at most ($(card), was $mh)"
read -r cx cy cw ch <<<"$(card)"
at $((cx + 100)) $((cy + ch - 20)); for i in 1 2 3 4 5 6; do xdotool click 5; done; sleep 0.2; shot wheel; xdotool click 1
until_ asked "GoTo /t/9"; ok $? "the wheel takes to the last one"
at 600 200; until_ gone

# a player without a list, and none
player status Playing; exec 5>&-; kill $PLAYER; wait $PLAYER 2>/dev/null
music Playing "Something else" Somebody; sleep 1.4
at "$MX" $Y; until_ opened; sleep 0.5; high 146; ok $? "without a player, what the island knows ($(card))"
shot alone
music ""; until_ gone; ok $? "nothing plays any more: neither does the card"
music Playing Again Somebody; sleep 1.5; at $((MX + 4)) $Y; until_ opened; ok $? "it plays again, and there it is"
music Playing One "Band, Friend"; at 600 200; sleep 1.4

# ---- the weather
WX=$(find_ $((MX + 400))); at 600 200; until_ gone
at "$WX" $Y; until_ opened; sleep 0.3; ok $? "the weather opens its card (at ${WX:-nowhere})"
shot weather; wh=$(card | cut -d' ' -f4); [ "$wh" != "$mh" ] && [ "$wh" -gt 300 ]; ok $? "with all of it ($(card))"
weather "${LONG%day|Wed*}"; until_ high $((wh - 26 - 32)); ok $? "it follows what the command says ($(card))"
at "$MX" $Y; until_ sh -c '! xwininfo -root -children | grep -q "320x'$((wh - 58))'+"'; opened; ok $? "from one to the other at once"
at "$WX" $Y; until_ high $((wh - 58)); ok $? "and back"
weather "$SHORT"; until_ gone; ok $? "a command without details has no card"
at 600 200; sleep 0.5; at "$WX" $Y; sleep 0.8; gone; ok $? "nor later"
weather "$LONG"; sleep 1.3; at 600 200; sleep 0.4; at "$WX" $Y; until_ opened; ok $? "with details again, it has"
# the islands take over a second to be back
"$LUMEN" --reconfigure; sleep 2.5; kill -0 $WM; ok $? "its configuration read again with it open"
at 600 200; until_ gone; at "$WX" $Y; until_ opened; ok $? "and it opens again"
at 600 200; until_ gone
config no; "$LUMEN" --reconfigure; sleep 2.5; at "$WX" $Y; sleep 0.8; gone; ok $? "<previews>no</previews> has none"
kill -0 $WM && ! grep -vE '^$' "$WORK/err" | grep -q .; ok $? "nothing to complain about $(head -c 300 "$WORK/err")"

echo "1..$n"
[ "$fails" = 0 ]
