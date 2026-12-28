#!/bin/bash
# Test openbox/alarms.c by itself, with a clock of its own (alarms-client), a
# notification server that is only a script (fake_notify.py) and players that
# only write that they were called.
#
#   tests/shelf/alarms-client.sh [PREFIX]
#
# BUILD is where alarms-client was built (default build), ALARMS_CLIENT names
# another. Needs dbus-daemon and python3 with GObject, or it is skipped.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CLIENT=${ALARMS_CLIENT:-${BUILD:-$ROOT/build}/alarms-client}
[ -x "$CLIENT" ] && command -v dbus-daemon >/dev/null && python3 -c 'from gi.repository import Gio' 2>/dev/null ||
    { echo "1..0 # SKIP no alarms-client, dbus-daemon or python3-gi"; exit 0; }
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/bin" "$WORK/data/sounds/freedesktop/stereo"
export HOME=$WORK XDG_DATA_HOME=$WORK/data XDG_DATA_DIRS=$WORK/none DBUS_SESSION_BUS_ADDRESS=unix:path=$WORK/bus \
    PATH=$WORK/bin:$PATH LC_ALL=C.UTF-8 TZ=America/Santiago
FILE=$WORK/data/lumen/alarms.ini
: >"$WORK/data/sounds/freedesktop/stereo/alarm-clock-elapsed.oga"
player() { printf '#!/bin/sh\necho "%s $*" >>%s/played\n%s\n' "$1" "$WORK" "$2" >"$WORK/bin/$1"; chmod +x "$WORK/bin/$1"; }
player paplay 'exec sleep 0.8'$$; player pw-play 'exec sleep 0.8'$$; player canberra-gtk-play 'exec sleep 0.8'$$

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
silent() { local a; a=$(wc -l <"$WORK/played"); sleep 1.4; [ "$a" = "$(wc -l <"$WORK/played")" ] && ! pgrep -f "^sleep 0.8$$\$" >/dev/null; }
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

: >"$WORK/err"; clear_
# one that the bus can start, which isn't the one in use
mkdir -p "$WORK/data/dbus-1/services"
printf '#!/bin/sh\necho started >>%s/other\n' "$WORK" >"$WORK/bin/other"; chmod +x "$WORK/bin/other"
printf '[D-BUS Service]\nName=org.freedesktop.Notifications\nExec=%s/bin/other\n' "$WORK" >"$WORK/data/dbus-1/services/other.service"
dbus-daemon --session --nofork --nopidfile --address="$DBUS_SESSION_BUS_ADDRESS" >/dev/null 2>&1 &
sleep 0.3
notes 0
client "$(at 07:00)"
[ "$(now)" = "well:" ]; ok $? "none at first"
[ ! -e "$FILE" ]; ok $? "and no file for that"

# one for once
do_ set 0 07:30 0 0 "Take the bread"; until_ says "[Take the bread 07:30 Today on]"; ok $? "an alarm for once"
grep -q "^time=07:30" "$FILE" && grep -q "^date=2026-12-22" "$FILE"; ok $? "is written"
[ "$(stat -c %a "$WORK/data/lumen")" = 700 ]; ok $? "where only who set it sees it"
do_ now $(($(at 07:30) - 2)); sleep 0.6; do_ set 0 09:00 0x7f 0 Daily; until_ says Daily; ! says ringing; ok $? "it doesn't ring before"
until_ says "ringing"; ok $? "it rings at its time by itself"
until_ noted "[Take the bread] [07:30] urgency=2 for=0 default,snooze,stop"; ok $? "with a notification that stays, even in do not disturb"
until_ count 1 "alarm-clock-elapsed.oga" played; grep -q "^paplay .*role=alarm" "$WORK/played"; ok $? "and a sound"
says "well: [Take the bread"; ok $? "it is the first of the list"
until_ count 2 "alarm-clock-elapsed.oga" played; ok $? "that is repeated"
tell click snooze; until_ says "[Take the bread 07:30 Today off snoozed]"; ok $? "snoozed"
silent; ok $? "it is silent"
clear_; do_ now $(($(at 07:40) - 30)); sleep 0.4; do_ off none; ! says ringing; ok $? "for ten minutes"
do_ now $(($(sed -n "s/^snooze=//p" "$FILE") - $(date -d "2026-12-22 00:00" +%s))); do_ off Daily; until_ says "[Take the bread 07:30 Today off snoozed ringing]"; ok $? "then it rings again"
until_ noted "[Take the bread]"; tell click stop; until_ says "[Take the bread 07:30 Today off]"; ok $? "stopped, it is off"
silent; ok $? "and silent"
clear_; do_ on "Take"; do_ del "Take the bread"; do_ set 0 07:42 0 0 A; do_ now "$(at 07:42 1)"; do_ on Daily; until_ says "[A 07:42 Today on ringing]"; until_ noted "[A]"; tell click default
until_ says "[A 07:42 Today off]"; ok $? "a click on the notification stops it"
do_ on A; until_ says "[A 07:42 Tomorrow on]"; ok $? "set again, it is for tomorrow"
do_ off A; until_ says "[A 07:42 Tomorrow off]"

# weekly ones, and the panel's answers
clear_; do_ now "$(at 09:00 1)"; do_ on none; do_ set A 09:30 0x02 0 A; until_ says "[A 09:30 Tue on]"; do_ now "$(at 09:30)"; do_ off Daily
until_ says "[A 09:30 Tue on ringing]"; ok $? "a weekly one rings on its day"
until_ noted "[A]"; do_ stop A; until_ says "[A 09:30 Tue on]"; ok $? "and is on after it"
until_ noted "close"; ok $? "answered in the panel, its notification goes"
clear_; do_ set A 09:31 0x04 0 A; until_ says "Wed on"; do_ now "$(at 09:31)"; do_ off Daily; sleep 0.4; ! says ringing; ok $? "not on another"
do_ now $((86400 + $(at 09:31))); do_ off Daily; until_ says "[A 09:31 Wed on ringing]"; ok $? "a day later it does"
do_ snooze A; until_ says "[A 09:31 Wed on snoozed]"; do_ off A; until_ says "[A 09:31 Wed off]"; ok $? "off, it isn't snoozed either"
do_ set A 09:32 0x04 0 A; do_ now $((86400 + $(at 09:32))); do_ off Daily; until_ says ringing; tell slow on; do_ set A 09:33 0x04 0 A; until_ says "[A 09:33 Wed on]"; ok $? "changed while it rings, it stops"
clear_; do_ now $((86400 + $(at 09:33))); do_ off Daily; until_ says ringing; until_ noted "[A]"; do_ off A; until_ says "[A 09:33 Wed off]"; until_ noted "close"; ok $? "one answered before it showed is closed when it does"
tell slow off; silent; ok $? "in silence"

# nobody answers. The sound is of 3 s here, instead of 5 minutes
clear_; do_ set A 10:00 0 1 Milk; do_ now $((86400 + $(at 10:00))); do_ off Daily; until_ says ringing; sleep 3.4; silent; ok $? "the sound ends by itself"
says "[Milk 10:00 Tomorrow on ringing]"; ok $? "but it still waits for an answer"
count 0 "close" notes; ok $? "and shows"
tell click snooze; until_ says "[Milk 10:00 Tomorrow off snoozed]"; ok $? "that it takes"
clear_; do_ now $((86400 + $(at 10:10))); do_ off Daily; until_ says ringing; until_ noted Milk; tell close 1; sleep 0.4; says ringing; ok $? "one that only went from sight still rings"
do_ stop Milk; until_ says "[Milk 10:00 Tomorrow off]"; ok $? "until the panel stops it"
do_ on Milk; do_ set Milk 10:20 0 1 Milk; clear_; do_ now $((86400 + $(at 10:20))); do_ off Daily; until_ noted Milk; tell close 2; until_ says "[Milk 10:20 Tomorrow off]"; ok $? "one that was closed by hand is stopped"

# this ends in the middle
clear_; do_ set Milk 10:30 0 1 "Milk"; do_ now $((86400 + $(at 10:30))); do_ off Daily; until_ says ringing; until_ noted Milk; do_ restart; until_ noted close; ok $? "a restart takes its notification away"
until_ count 2 "show" notes; says "[Milk 10:30 Tomorrow on ringing]"; ok $? "and rings again"
do_ die; wait $CL; client $((86400 + $(at 10:30 1))); until_ says "[Milk 10:30 Tomorrow on ringing]"; ok $? "after a crash too"
do_ stop Milk; until_ says "[Milk 10:30 Tomorrow off]"

# those that were missed
do_ set 0 11:00 0x7f 0 "Day <b>1</b>"; do_ set Milk 11:01 0 1 Milk; until_ says "Milk 11:01"; do_ die; wait $CL; clear_
client $((3 * 86400 + $(at 12:00)))
until_ noted "[Missed alarm] [Day &lt;b&gt;1&lt;/b&gt;|Today, 11:00] urgency=1 for=0 -"; ok $? "one that couldn't ring is told of, once for all its days"
until_ noted "[Missed alarm] [Milk|Wed 23 Dec, 11:01]"; ok $? "with its day"
until_ says "[Milk 11:01 Tomorrow off]"; ok $? "that for once is off"
! says ringing && silent && count 2 show notes; ok $? "without a sound"
do_ restart; sleep 0.5; count 2 show notes; ok $? "and not again"

# nobody shows them
clear_; kill $NT; wait $NT 2>/dev/null; do_ set 0 12:30 0 3 Tea; do_ now $((3 * 86400 + $(at 12:30))); do_ off Daily; until_ says ringing; until_ test -s "$WORK/played"; ok $? "with no notifications there is the sound"
sleep 1.5; [ ! -e "$WORK/other" ]; ok $? "the bus isn't made to start another for them at once"
for i in $(seq 16); do [ -e "$WORK/other" ] && break; sleep 1; done; [ -e "$WORK/other" ]; ok $? "but it is when none comes"
notes 0; until_ noted "[Tea]"; ok $? "and the notification once it can be"
r=$(grep -c ready "$WORK/notes"); kill $NT; wait $NT 2>/dev/null; notes "$r"; until_ count 2 "[Tea]" notes; ok $? "again when who showed it starts anew"
do_ stop Tea; until_ says "Tea 12:30 Fri 25 Dec off"
do_ off "Day <b>1</b>"; do_ set Tea 12:40 0 3 Tea; rm "$WORK/bin/paplay"; player paplay "exit 1"; clear_; do_ now $((3 * 86400 + $(at 12:40))); do_ off Daily; until_ grep -q pw-play "$WORK/played"; ok $? "a player that fails gives way to another"
do_ stop Tea; until_ says "Tea 12:40 Fri 25 Dec off"

# the clock is set
do_ set Tea 12:50 0x7f 0 Tea; until_ says "Tea 12:50 Every day on"; do_ now $((900 * 86400)); do_ off Daily; until_ noted "[Missed"; do_ now $((3 * 86400 + $(at 12:49))); do_ off Daily; sleep 0.3; clear_
do_ now $((3 * 86400 + $(at 12:50))); do_ off Daily; until_ says "Tea 12:50 Every day on ringing"; ok $? "a clock that was years ahead doesn't silence it"
do_ stop Tea; until_ says "Tea 12:50 Every day on]"; clear_; do_ now $((3 * 86400 + $(at 12:50) - 1)); sleep 1.3; do_ off Daily; sleep 0.3; ! says ringing; ok $? "nor does one a second behind ring it twice"

# the computer is suspended while it rings
do_ set Tea 13:00 0x7f 0 Tea; until_ says "13:00 Every day on]"; do_ now $((3 * 86400 + $(at 13:00))); do_ off Daily; until_ says "Tea 13:00 Every day on ringing"; until_ noted "13:00"; do_ now $((3 * 86400 + $(at 19:00))); do_ off Daily; sleep 0.3; silent; ok $? "it doesn't sound hours later"
says "13:00 Every day on ringing"; ok $? "but it still shows"
do_ stop Tea; until_ says "13:00 Every day on]"
# the clock is behind when this starts, as it is with another system in the computer
do_ quit; wait $CL; clear_; client $((3 * 86400 + $(at 16:00))); sleep 0.3; do_ now $((3 * 86400 + $(at 19:01))); do_ off Daily; sleep 1; ! noted Missed && ! says ringing; ok $? "one that was answered isn't missed when the clock is set right"
do_ off Tea; until_ says "13:00 Every day off]"

# another window manager, on another screen and with a bus of its own, has the same
other() { ( unset DBUS_SESSION_BUS_ADDRESS; export XDG_RUNTIME_DIR=$WORK/none ${2:-X=1}
    rm -f "$WORK/oin"; mkfifo "$WORK/oin"; NOW=$1 exec "$CLIENT" <"$WORK/oin" >"$WORK/oout" 2>>"$WORK/err" ) & OT=$!; until_ test -p "$WORK/oin"; exec 6>"$WORK/oin"; until_ test -s "$WORK/oout"; }
o() { echo "$*" >&6; }
osays() { [[ "$(tail -1 "$WORK/oout")" == *"$1"* ]]; }
both() { do_ now $((3 * 86400 + $(at $1))); o now $((3 * 86400 + $(at $1))); do_ off none; o off none; }
other $((3 * 86400 + $(at 19:02))); do_ now $((3 * 86400 + $(at 19:02)))
do_ set 0 20:00 0x7f 0 Here; until_ osays "[Here 20:00 Every day on]"; ok $? "one that is set in one is in the other"
o set 0 20:10 0x7f 0 There; until_ says "[There 20:10 Every day on]" && says "[Here 20:00"; ok $? "and the other way, with none lost"
clear_; both 20:00; until_ says "Here 20:00 Every day on ringing" && until_ osays "Here 20:00 Every day on ringing"; ok $? "both know that it rings"
until_ noted "[Here]"; sleep 1.5; p=$(wc -l <"$WORK/played"); [ "$p" -ge 1 ] && [ "$p" -le 3 ]; ok $? "it sounds once, where there is who shows it"
do_ stop Here; until_ osays "Here 20:00 Every day on]"; ok $? "stopped in one it is in both"
silent; ok $? "in silence"
clear_; both 20:10; until_ noted "[There]"; o snooze There; until_ says "There 20:10 Every day on snoozed]"; until_ noted close; ok $? "and from the other"
o off There; until_ says "There 20:10 Every day off"
do_ set Here 20:20 0x7f 0 Here; until_ osays "Here 20:20"; clear_; kill -STOP $CL; o now $((3 * 86400 + $(at 20:20))); o off none; until_ osays ringing; until_ test -s "$WORK/played"; ok $? "alone, the one that nobody sees sounds"
o stop Here; until_ osays "Here 20:20 Every day on]"; kill -CONT $CL
# both at once
for i in $(seq 20); do do_ set 0 10:00 0x7f 0 a$i; o set 0 10:00 0x7f 0 b$i; done
all() { local i; for i in $(seq 20); do "$1" "[a$i 10:00" && "$1" "[b$i 10:00" || return 1; done; }
until_ all says && until_ all osays; ok $? "what both set at the same time is all there"
for i in $(seq 20); do do_ del b$i; o del a$i; done
until_ eval '! says "10:00" && ! osays "10:00"'; ok $? "and what both take away is all gone"
do_ set Here 20:30 0x7f 0 Here; until_ osays "Here 20:30"; clear_; both 20:30; until_ noted "[Here]"; do_ die; wait $CL; : >"$WORK/played"; until_ test -s "$WORK/played"; ok $? "when who rings it dies the other goes on"
o stop Here; until_ osays "Here 20:30 Every day on]"
o quit; wait $OT; exec 6>&-
client $((3 * 86400 + $(at 21:00)))

# the file
do_ quit; wait $CL
printf '[alarm 1]\ntime=06:15\ndays=mon;sun\nname=By hand\non=true\n[alarm 2]\ntime=25:00\ndays=mon\n[alarm 3]\ntime=7:05\ndate=2026-02-31\n[alarm 4]\ntime=08:00\ndate=2027-01-02\n' >"$FILE"
client "$(at 08:00)"; [ "$(now)" = "Some could not be read: [By hand 06:15 Mon, Sun on] [- 08:00 Sat 2 Jan 2027 off]" ]; ok $? "what is wrong in the file is left out, and it says so"
do_ on "By hand"; do_ set 0 05:00 0x7f 0 New; until_ says "New"; sleep 0.2
grep -q "25:00" "$FILE.bad" && ! grep -q "25:00" "$FILE" && grep -q "By hand" "$FILE"; ok $? "and kept aside"
do_ quit; wait $CL; head -c 3000 /dev/urandom >"$FILE"; cp "$FILE" "$WORK/junk"
client "$(at 08:00)"; [ "$(now)" = "Some could not be read:" ] && cmp -s "$WORK/junk" "$FILE"; ok $? "one that is no file of alarms is left there"
do_ set 0 09:00 0x1f 0 "$(printf 'Caf\xc3\xa9; [x]=1 \\n')"; until_ says "Caf"; a=$(now); cmp -s "$WORK/junk" "$FILE.bad2" && grep -q 25:00 "$FILE.bad"; ok $? "until one is set, and then kept beside the other"
do_ restart; sleep 0.2; [ "$(now | cut -d: -f2-)" = "$(echo "$a" | cut -d: -f2-)" ]; ok $? "any name is read as it was written"
for i in $(seq 105); do do_ set 0 10:00 0x7f 0 "n$i"; done; until_ says "n99 "; sleep 0.3; [ "$(now | grep -o ' \[' | wc -l)" = 101 ]; ok $? "there is an end to them"
do_ quit; wait $CL; r=$?; [ $r = 0 ]; ok $? "it ends well"
rm -rf "$WORK/data/lumen"; : >"$WORK/data/lumen"         # not a directory: nobody can write there, root neither
client "$(at 08:00)"; do_ set 0 09:00 0x1f 0 X; until_ says "They can't be saved:"; ok $? "it tells when it can't be saved"
do_ quit; wait $CL
! grep -E "CRITICAL|WARNING|runtime error|AddressSanitizer" "$WORK/err"; ok $? "without a complaint"
echo "1..$n"
exit $((fails > 0))
