# What calendar.sh and calendar-events.sh have in common: a Lumen with a shelf
# and nothing of the user's, and where things are in the clock's panel. Needs
# PREFIX, their first argument; LUMEN and KEEP are said there.
set -u
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
command -v dbus-daemon >/dev/null && python3 -c 'from gi.repository import Gio' 2>/dev/null ||
    { echo "1..0 # SKIP no dbus-daemon or python3-gi"; exit 0; }
export DISPLAY=${DISP:-:93}
WORK=$(mktemp -d) || exit 1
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
# the events, between the month and the alarms, are so high
GX=489 GY=715 BOTTOM=678 PX=$((489 - 158)) EV=129
at() { xdotool mousemove "$1" "$2"; }
click() { at "$1" "$2"; xdotool click "${3:-1}"; }
shot() { import -window root "$WORK/$1.png"; [ -z "${KEEP:-}" ] || cp "$WORK/$1.png" "$KEEP"; }
differ() { # picture, picture, area, more than so many pixels
    local i
    for i in 1 2; do convert "$WORK/${!i}.png" -crop "$3" +repage "$WORK/part-$i.png"; done
    [ "$(compare -metric AE "$WORK/part-1.png" "$WORK/part-2.png" null: 2>&1 | awk '{ printf "%d", $1 }')" -gt "${4:-4}" ]
}
PANEL=280x60+$((PX + 18))+$((BOTTOM - 62)) MONTH=300x190+$((PX + 8))+$((BOTTOM - 440 - EV))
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
day_at() { echo $((PX + 33 + $2 * 417 / 10)) $((BOTTOM - 87 - EV - 44 * $1 - 32 * (6 - $3) + 16)); }     # alarms, column, week
# the form, from under: the buttons, the name, the day, those of the week, the time
button() { settle; click $((PX + 12 + 292 * ($2 * 2 + 1) / ($1 * 2))) $((BOTTOM - 35)); sleep 0.2; }  # of so many, the nth
weekday() { click $((PX + 33 + $1 * 417 / 10)) $((BOTTOM - 164)); sleep 0.1; }
TIME_Y=$((BOTTOM - 232)) DATE_Y=$((BOTTOM - 124))

