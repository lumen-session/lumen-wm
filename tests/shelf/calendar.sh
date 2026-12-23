#!/bin/bash
# Test the clock's panel: the month, and the alarms as they are set with the
# pointer and the keyboard, by what is written of them. What openbox/alarms.c
# does by itself is in alarms-client.sh, and the dates in calendar-panel.c.
#
#   tests/shelf/calendar.sh [PREFIX]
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
WORK=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home" "$WORK/run" "$WORK/bin" "$WORK/data/sounds/freedesktop/stereo"
chmod 700 "$WORK/run"
# never the user's own
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config XDG_DATA_HOME=$WORK/data XDG_RUNTIME_DIR=$WORK/run \
    DBUS_SESSION_BUS_ADDRESS=unix:path=$WORK/bus DBUS_SYSTEM_BUS_ADDRESS=unix:path=$WORK/none \
    PULSE_SERVER=unix:$WORK/none PATH=$WORK/bin:$PATH LC_ALL=C.UTF-8
unset PIPEWIRE_REMOTE
FILE=$WORK/data/lumen/alarms.ini

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else
        echo "not ok $n - $2"; fails=$((fails + 1))
        [ -z "${KEEP:-}" ] || import -window root "$KEEP/fail$n.png"
        sed 's/^/# file: /' "$FILE" 2>/dev/null; tail -3 "$WORK/notes" | sed 's/^/# notes: /'
    fi
}
until_() {
    local i
    for i in $(seq 40); do "$@" && return 0; sleep 0.1; done
    return 1
}
: >"$WORK/data/sounds/freedesktop/stereo/alarm-clock-elapsed.oga"
printf '#!/bin/sh\necho play >>%s/played\nexec sleep 0.8\n' "$WORK" >"$WORK/bin/paplay"
printf '#!/bin/sh\necho "Volume: 0.40"\n' >"$WORK/bin/wpctl"
chmod +x "$WORK/bin/"*
: >"$WORK/played"; : >"$WORK/notes"
sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|</shelf>|<battery>no</battery><tray>no</tray><lan>no</lan><bluetooth>no</bluetooth></shelf>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"
dbus-daemon --session --nofork --nopidfile --address="$DBUS_SESSION_BUS_ADDRESS" >/dev/null 2>&1 &
Xvfb "$DISPLAY" -screen 0 1000x760x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
mkfifo "$WORK/nin"; python3 "$ROOT/tests/shelf/fake_notify.py" "$WORK/notes" <"$WORK/nin" & exec 5>"$WORK/nin"
wm() { "$LUMEN" --sm-disable --config-file "$WORK/rc.xml" >>"$WORK/wm.log" 2>&1 & WM=$!; sleep 1.5; }
wm

# where things are: the clock, and the panel over it (openbox/calendar-panel.c),
# which ends at BOTTOM
GX=489 GY=715 BOTTOM=678 PX=$((489 - 158))
at() { xdotool mousemove "$1" "$2"; }
click() { at "$1" "$2"; xdotool click "${3:-1}"; }
shot() { import -window root "$WORK/$1.png"; [ -z "${KEEP:-}" ] || cp "$WORK/$1.png" "$KEEP"; }
differ() { # picture, picture, area, more than so many pixels
    local i
    for i in 1 2; do convert "$WORK/${!i}.png" -crop "$3" +repage "$WORK/part-$i.png"; done
    [ "$(compare -metric AE "$WORK/part-1.png" "$WORK/part-2.png" null: 2>&1 | awk '{ printf "%d", $1 }')" -gt "${4:-4}" ]
}
PANEL=280x60+$((PX + 18))+$((BOTTOM - 62)) MONTH=300x190+$((PX + 8))+$((BOTTOM - 440))
is_open() { shot now; differ now closed "$PANEL" 1500; }
is_closed() { ! is_open; }
away() { at 60 60; sleep 0.3; }
toggle() { click "$GX" "$GY"; sleep 0.3; }
key() { xdotool key "$@"; sleep 0.1; }
typed() { xdotool type --delay 30 "$1"; sleep 0.1; }
has() { grep -qx -- "$1" "$FILE" 2>/dev/null; }
until_has() { until_ has "$1"; }
# a guard: what came up just now isn't for this click
settle() { sleep 0.7; }
# with so many alarms, the nth from 0
row_y() { echo $((BOTTOM - 26 - 44 * ($1 - $2))); }
alarm() { settle; click $((PX + 110)) "$(row_y "$1" "$2")"; sleep 0.4; }
switch() { settle; click $((PX + 280)) "$(row_y "$1" "$2")"; }
new() { settle; click $((PX + 100)) $((BOTTOM - 30)); sleep 0.4; }
day_at() { echo $((PX + 33 + $2 * 417 / 10)) $((BOTTOM - 87 - 44 * $1 - 32 * (6 - $3) + 16)); }     # alarms, column, week
# the form, from under: the buttons, the name, the day, those of the week, the time
button() { settle; click $((PX + 12 + 292 * ($2 * 2 + 1) / ($1 * 2))) $((BOTTOM - 35)); sleep 0.2; }  # of so many, the nth
weekday() { click $((PX + 33 + $1 * 417 / 10)) $((BOTTOM - 164)); sleep 0.1; }
TIME_Y=$((BOTTOM - 232)) DATE_Y=$((BOTTOM - 124))

away; shot closed
toggle; is_open; ok $? "a click on the clock opens the panel"
[ ! -e "$FILE" ]; ok $? "with no alarm there is no file"
away; shot first; xdotool key Right; sleep 0.2; shot next; differ first next "$MONTH" 300; ok $? "an arrow of the keyboard goes to the next month"
at $((PX + 150)) $((BOTTOM - 200)); xdotool click 4; away; shot back; ! differ first back "$MONTH" 60; ok $? "the wheel comes back"
click $((PX + 290)) $((BOTTOM - 322)); click $((PX + 290)) $((BOTTOM - 322)); away; shot two; differ first two "$MONTH" 300 && differ next two "$MONTH" 100; ok $? "the arrows of the panel too, as often as they are clicked"
click $((PX + 158)) $((BOTTOM - 322)); away; shot today; ! differ first today "$MONTH" 60; ok $? "the title is for today again"
key Escape; until_ is_closed; ok $? "Escape closes it"
toggle; click 60 60; until_ is_closed; ok $? "and a click elsewhere"

# a new one, with the keyboard
toggle; new; soon=$([ "$(date +%H%M)" -lt 0645 ] && date +%F || date -d tomorrow +%F)
typed 0645Gym; key Return; until_has "time=06:45"; ok $? "a new alarm, typed"
has "name=Gym" && has "date=$soon" && has "on=true"; ok $? "it is for the first time that it is that hour"
away; shot one; differ one first "250x40+$((PX + 20))+$((BOTTOM - 90))" 100; ok $? "and is in the list"

# changed, with the pointer
settle; at $((PX + 100)) $((BOTTOM - 30)); xdotool click --repeat 2 --delay 120 1; sleep 0.5; key Escape; [ "$(grep -c time= "$FILE")" = 1 ]; ok $? "a double click on the new one doesn't save it"
cp "$FILE" "$WORK/was"; alarm 1 0; for i in 1 2 3 4 5; do weekday $i; done; button 3 1; cmp -s "$FILE" "$WORK/was"; ok $? "given up, it is as it was"
alarm 1 0; for i in 1 2 3 4 5; do weekday $i; done
click $((PX + 204)) $((TIME_Y - 35)); click $((PX + 112)) $((TIME_Y + 35)); at $((PX + 204)) $TIME_Y; xdotool click 5; xdotool click 5; button 3 2
until_has "days=mon;tue;wed;thu;fri;"; ok $? "the days of the week are chosen"
has "time=05:40" && has "name=Gym" && ! grep -q date= "$FILE"; ok $? "and the time with its arrows and the wheel"
switch 1 0; until_has "on=false"; ok $? "the switch switches it off"
settle; click $((PX + 280)) "$(row_y 1 0)"; until_has "on=true"; ok $? "and on"

# for a day of the calendar
key Right; first=$(date -d "$(date +%Y-%m-01) +1 month" +%F); w=$(date -d "$first" +%w)
click $(day_at 1 3 2); day=$(date -d "$first +$((14 + 3 - w)) days" +%F); new; typed 9:30; key Return
until_has "date=$day"; ok $? "one for the day that was clicked"
has "time=09:30"; ok $? "at its time"
key Home; alarm 2 1; click $((PX + 285)) $DATE_Y; click $((PX + 285)) $DATE_Y; click $((PX + 30)) $DATE_Y; button 3 2; until_has "date=$(date -d "$day +1 day" +%F)"; ok $? "its day can be changed"
alarm 2 1; button 3 0; until_ eval '! grep -q date= "$FILE"'; ok $? "one is deleted"
has "name=Gym"; ok $? "and not the other"

# what is typed for a name, on a keyboard with dead keys
if command -v setxkbmap >/dev/null && setxkbmap es 2>/dev/null; then
    alarm 1 0; key Tab Tab; key BackSpace BackSpace BackSpace; key c a f; xdotool key 48; xdotool key 26; key 47; key ctrl+a; key Return
    until_has "name=$(printf 'caf\xc3\xa9\xc3\xb1')"; ok $? "accents in the name"
    setxkbmap us
fi
alarm 1 0; key Tab Tab; for i in $(seq 70); do printf x; done | xdotool type --delay 5 --file -; key Return; sleep 0.4; grep -q "^name=.*x$" "$FILE"; ok $? "a long name has an end"
away; shot long; key Escape; until_ is_closed

# the configuration is read again
kill -USR2 $WM; sleep 2; shot closed; toggle; is_open; ok $? "a new configuration keeps the clock's panel"
away; shot again; ! differ again long "290x40+$((PX + 10))+$((BOTTOM - 90))" 60; ok $? "and the alarms"
key Escape; until_ is_closed

# one that rings
kill $WM; wait $WM 2>/dev/null
ring() { printf '[a]\ntime=03:00\ndays=mon;tue;wed;thu;fri;sat;sun\nname=Bread\non=true\nsnooze=%s\n' $(($(date +%s) + $1)) >"$FILE"; }
ring 4; wm; away; shot closed; toggle; away; shot before; : >"$WORK/played"
until_ grep -q "Bread" "$WORK/notes"; ok $? "it rings at its time"
until_ test -s "$WORK/played"; ok $? "with a sound"
sleep 0.3; shot rings; differ rings before "290x50+$((PX + 10))+$((BOTTOM - 100))" 1000; ok $? "the open panel says so"
kill -USR2 $WM; sleep 2; [ "$(grep -c Bread "$WORK/notes")" = 1 ]; ok $? "a new configuration doesn't ring it again"
toggle; settle; click $((PX + 80)) $((BOTTOM - 71)); until_ grep -q "^close" "$WORK/notes"; ok $? "snoozed in the panel, the notification goes"
# the file has the one it rang for until it is saved
snoozed() { local s; s=$(sed -n 's/^snooze=//p' "$FILE"); [ $((${s:-0} - $(date +%s))) -gt 590 ]; }
until_ snoozed; ok $? "for ten minutes"
sleep 1; a=$(wc -l <"$WORK/played"); sleep 1.2; [ "$a" = "$(wc -l <"$WORK/played")" ]; ok $? "and the sound with it"
key Escape; until_ is_closed; kill $WM; wait $WM 2>/dev/null; ring 2; : >"$WORK/notes"; wm; until_ grep -q "Bread" "$WORK/notes"
"$LUMEN" --restart; sleep 0.5; until_ eval '[ "$(grep -c Bread "$WORK/notes")" = 2 ]'; ok $? "a restart in the middle rings it again"
sleep 1.5; toggle; settle; click $((PX + 230)) $((BOTTOM - 71)); until_ eval '! grep -q "^snooze=" "$FILE"' && has "on=true"; ok $? "and it is stopped"
key Escape

# the file changes under the open panel, while the pointer moves over it
for i in 1 2 3 4 5 6; do printf '[alarm %s]\ntime=0%s:00\ndays=mon\nname=N%s\non=true\n' $i $i $i; done >"$WORK/six"; cp "$WORK/six" "$FILE"
shot closed; toggle; for i in $(seq 40); do at $((PX + 60 + i * 4)) $((BOTTOM - 100 + i % 7)); [ $((i % 8)) = 0 ] && { [ $((i % 16)) = 0 ] && cp "$WORK/six" "$FILE" || : >"$FILE"; }; done; sleep 0.4
kill -0 $WM && is_open; ok $? "alarms that go from the file while they show do no harm"
away; shot none; cp "$WORK/six" "$FILE"; sleep 0.6; shot six; differ none six "290x100+$((PX + 10))+$((BOTTOM - 150))" 300; ok $? "and what is written there shows"
key Escape; until_ is_closed

# without the shelf
kill $WM; wait $WM 2>/dev/null; ring 5; : >"$WORK/notes"; wm
sed -i 's|<shelf>|<shelf><enabled>no</enabled>|; 0,/<enabled>yes</s//<enabled>no</' "$WORK/rc.xml"; kill -USR2 $WM; sleep 5
kill -0 $WM && ! grep -q Bread "$WORK/notes"; ok $? "without the shelf there are no alarms"
kill $WM; wait $WM; ok $? "it ends well"
! grep -iE "critical|assert" "$WORK/wm.log"; ok $? "nothing to complain about"
echo "1..$n"
exit $((fails > 0))
