#!/bin/bash
# Test openbox/agenda.c by itself, with a clock of its own (agenda-client), a
# notification server that is only a script (fake_notify.py) and a player that
# only writes that it was called.
#
#   tests/shelf/agenda-client.sh [PREFIX]
#
# BUILD is where agenda-client was built (default build). Needs dbus-daemon and
# python3 with GObject, or it is skipped.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CLIENT=${BUILD:-$ROOT/build}/agenda-client
[ -x "$CLIENT" ] && command -v dbus-daemon >/dev/null && python3 -c 'from gi.repository import Gio' 2>/dev/null ||
    { echo "1..0 # SKIP no agenda-client, dbus-daemon or python3-gi"; exit 0; }
WORK=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/bin" "$WORK/data/sounds/freedesktop/stereo"
export HOME=$WORK XDG_DATA_HOME=$WORK/data XDG_DATA_DIRS=$WORK/none DBUS_SESSION_BUS_ADDRESS=unix:path=$WORK/bus \
    PATH=$WORK/bin:$PATH LC_ALL=C.UTF-8 TZ=America/Santiago
FILE=$WORK/data/lumen/events.ini
: >"$WORK/data/sounds/freedesktop/stereo/complete.oga"
printf '#!/bin/sh\necho "$*" >>%s/played\n' "$WORK" >"$WORK/bin/paplay"; chmod +x "$WORK/bin/paplay"

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else
        echo "not ok $n - $2"; fails=$((fails + 1))
        now | sed 's/^/# says: /'; tail -3 "$WORK/notes" | sed 's/^/# notes: /'; tail -3 "$WORK/err" | sed 's/^/# /'
    fi
}
until_() {
    local i
    for i in $(seq 60); do "$@" && return 0; sleep 0.05; done
    return 1
}
now() { tail -1 "$WORK/out"; }
says() { [[ "$(now)" == *"$1"* ]]; }
noted() { grep -qF -- "$1" "$WORK/notes"; }
count() { [ "$(grep -cF -- "$2" "$WORK/$3")" = "$1" ]; }
do_() { echo "$*" >&4; }
tell() { echo "$*" >&5; }
client() {
    rm -f "$WORK/in"; mkfifo "$WORK/in"; : >"$WORK/out"
    NOW=$1 "$CLIENT" <"$WORK/in" >"$WORK/out" 2>>"$WORK/err" &
    CL=$!
    exec 4>"$WORK/in"
    until_ test -s "$WORK/out"
}
notes() {
    rm -f "$WORK/nin"; mkfifo "$WORK/nin"
    python3 "$ROOT/tests/shelf/fake_notify.py" "$WORK/notes" <"$WORK/nin" 2>>"$WORK/err" &
    NT=$!
    exec 5>"$WORK/nin"
    local r; for r in $(seq 60); do [ "$(grep -c ready "$WORK/notes")" -gt "$1" ] && return; sleep 0.05; done
}
clear_() { : >"$WORK/notes"; : >"$WORK/played"; }
# seconds of the day
at() { echo $((10#${1%:*} * 3600 + 10#${1#*:} * 60 + ${2:-0})); }
shown() { [ "$(grep -c '^show' "$WORK/notes")" = "$1" ]; }
played() { [ "$(wc -l <"$WORK/played")" = "$1" ]; }

: >"$WORK/err"; clear_
dbus-daemon --session --nofork --nopidfile --address="$DBUS_SESSION_BUS_ADDRESS" >/dev/null 2>&1 & BUS=$!
sleep 0.3
notes 0
client "$(at 07:00)"
[ "$(now)" = "well:" ] && [ ! -e "$FILE" ]; ok $? "none at first, and no file for that"

do_ set 0 960 1020 0 10 0 Dentist; until_ says "[Dentist 16:00–17:00]"; ok $? "an event"
grep -q "^date=2026-12-22" "$FILE" && grep -q "^start=16:00" "$FILE" && grep -q "^end=17:00" "$FILE" && grep -q "^remind=10" "$FILE"; ok $? "is written"
do_ set 0 -1 -1 3 -1 0 "Ana's birthday"; until_ says "well: [Ana's birthday All day] [Dentist"; ok $? "one that is all day is before it"
do_ set 0 600 600 0 -1 1 Other; sleep 0.3; ! says Other; ok $? "and one of another day isn't there"
do_ now "$(at 15:49)"; sleep 1.3; shown 0; ok $? "nothing is told before"
do_ now $(($(at 15:50) - 1)); until_ noted "[Dentist] [Today, 16:00–17:00] urgency=1 for=60000 -"; ok $? "it is told of at its time"
until_ played 1; grep -q "role=event .*complete.oga" "$WORK/played"; ok $? "with one sound"
sleep 1.6; shown 1 && played 1; ok $? "once"
do_ restart; sleep 1.3; shown 1; ok $? "also after a restart"

# more than one at a time, and what isn't to disturb
clear_; do_ set 0 1080 1080 0 0 0 One; do_ set 0 1080 1080 0 0 0 "<b>Two"; do_ now $(($(at 18:00) - 1)); until_ shown 2; ok $? "two of the same time are both told of"
sleep 1; played 1; ok $? "with one sound"
noted "[One] [Today, 18:00]"; ok $? "without an end there is only its hour"
clear_; tell dnd on; do_ set 0 1100 1100 0 0 0 Quiet; do_ now $(($(at 18:20) - 1)); until_ noted "[Quiet]"; sleep 1; played 0; ok $? "one that isn't to disturb has no sound"
tell dnd off; do_ now "$(at 18:21)"; sleep 1.3; shown 1; ok $? "and is told of all the same, once"

# later than it was to be
clear_; do_ set 0 1140 1200 0 10 0 "Late & <late>"; sleep 0.2; do_ now "$(at 19:30)"; until_ noted "[Late & <late>] [Today, 19:00–20:00]"; ok $? "one that is on already is told of late"
clear_; do_ set 0 1260 1290 0 10 0 "Missed & <i>"; sleep 0.2; do_ now $((86400 * 2)); until_ noted "[Missed event] [Missed &amp; &lt;i&gt;|Tue 22 Dec, 21:00–21:30]"; ok $? "and one that is over, as missed"
do_ now "$(at 12:00)"; sleep 0.2
clear_; do_ set 0 700 700 0 10 0 Past; sleep 1.4; shown 0; ok $? "a new one that is past isn't told of"

# nobody to show them
clear_; kill $NT; wait $NT 2>/dev/null; do_ set 0 750 750 0 0 0 Alone; do_ now "$(at 12:31)"; sleep 1.5; says Alone && shown 0; ok $? "with nobody to show it, it waits"
notes 0; until_ noted "[Alone]"; ok $? "until there is somebody"
clear_; do_ set 0 780 780 0 0 0 Dies; sleep 0.2; tell slow on; do_ now "$(at 13:00)"; until_ noted "[Dies]"; do_ die; wait $CL 2>/dev/null; tell slow off
client "$(at 13:00 20)"; until_ shown 2; ok $? "what ends it before the answer doesn't lose one"

# changed, and by others
do_ set Dentist 1000 1000 1 -1 0 Doctor; until_ says "[Doctor 16:40]"; ! says Dentist && grep -q "^repeat=week" "$FILE"; ok $? "one is changed"
do_ del Doctor; until_ eval '! says Doctor'; says birthday; ok $? "and one deleted"
printf '\n[mine]\ndate=2026-12-22\nname=By hand\nrepeat=month\n' >>"$FILE"; until_ says "[By hand All day]"; ok $? "one written by hand is there"
printf '\n[wrong]\ndate=2026-02-30\n\n[wrong 2]\ndate=2026-12-22\nend=10:00\n' >>"$FILE"; until_ says "Some could not be read:"; says "By hand"; ok $? "what can't be read is said"
do_ set 0 60 60 0 -1 0 New; until_ says New; grep -q "2026-02-30" "$FILE.bad" && ! grep -q wrong "$FILE"; ok $? "and is kept aside"
do_ quit; wait $CL; ok $? "it ends well"

# two with the same file, one of them slow to be answered
clear_; rm -f "$FILE"*; client "$(at 10:00)"; do_ set 0 610 610 0 0 0 Shared; until_ says Shared
mkfifo "$WORK/in2"; NOW=$(at 10:00) "$CLIENT" <"$WORK/in2" >"$WORK/out2" 2>>"$WORK/err" & C2=$!
exec 6>"$WORK/in2"; until_ grep -q Shared "$WORK/out2"; tell slow on
do_ now "$(at 10:10)"; echo "now $(at 10:10)" >&6; until_ shown 1; sleep 3; shown 1; ok $? "of two window managers, one tells"
echo "set 0 620 620 0 -1 0 Second" >&6; until_ says Second; ok $? "and each sees what the other writes"
exec 6>&-; do_ quit; wait $CL $C2
! grep -iE "critical|assert|warning" "$WORK/err"; ok $? "nothing to complain about"
echo "1..$n"
exit $((fails > 0))
