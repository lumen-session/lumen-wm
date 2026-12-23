#!/bin/bash
# Test the equalizer's filter (openbox/equalizer.c) on a PipeWire of its own:
# what the output plays, and that it is never there twice nor left behind.
#
#   BUILD=build tests/shelf/equalizer-client.sh
set -u
CLIENT=${BUILD:-build}/eq-client
WORK=$(mktemp -d)
trap 'exec 3>&-; kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
. "$(dirname "$0")/pipewire.sh"
[ -x "$CLIENT" ] || { echo "1..0 # SKIP built without libpulse"; exit 0; }
no=$(pw_missing); [ -z "$no" ] || { echo "1..0 # SKIP no $no"; exit 0; }

n=0 fails=0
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
mkfifo "$WORK/in"
client() {
    : >"$WORK/out"
    "$CLIENT" <"$WORK/in" >"$WORK/out" 2>>"$WORK/client.log" & CLIENT_PID=$!
    exec 3>"$WORK/in"
    until_ says "$1"
}
tell() { echo "$*" >&3; }
says() { tell say; sleep 0.05; tail -n 1 "$WORK/out" | grep -q "^$1"; }
eq_pids() { pgrep -f "pipewire -c $WORK/"; }

pw_start
client "A can off 0 0 0 0 0 0 0 0 of A B C"; ok $? "off and flat at first"
play 60 0.2; near A 200 && filter_is 0; ok $? "and there is no filter"
tell on; until_ filter_is 1; ok $? "on, there is"
sleep 0.5; near A 200; ok $? "flat, it changes nothing"
tell gain 0 -12; until_ near A 50; ok $? "60 Hz lowered by 12 dB is a quarter ($(level A))"
tell gain 0 12; until_ near A 200; ok $? "raised by 12, the whole is lowered as much ($(level A))"
tell gain 0 0; tell gain 5 12; until_ near A 50; ok $? "and so is what was not raised ($(level A))"
says "A can on 0 0 0 0 0 12 0 0 of A B C"; ok $? "the outputs are the same, without the filter"
[ "$(pactl get-default-sink)" = A ]; ok $? "and so is the default one"
for i in 11 10 9 8 7 6 5 4 3 2 1 0 -1 -2 -3 -4 -5 -6; do tell gain 0 $i; done; tell gain 5 0
until_ near A 100; ok $? "of many changes in a row the last one stays ($(level A))"
for b in 0 1 2 3 4 5 6 7; do tell gain $b 12; done
play 5000 0.99; sleep 0.3; l=$(level A); [ "$l" -gt 900 ] && [ "$l" -le 1000 ]; ok $? "everything raised, the loudest does not clip ($l)"

# ---- each output has its own
play 60 0.2; tell preset 0; tell gain 0 -12; until_ near A 50
pactl set-default-sink B; until_ says "B can off 0"; ok $? "another output has its own"
until_ filter_is 0 && near B 200; ok $? "which is none ($(level B))"
tell on; tell gain 0 -6; until_ near B 100; ok $? "until it is given one ($(level B))"
pactl set-default-sink A; until_ says "A can on -12"; until_ near A 50; ok $? "and the first one keeps its own ($(level A))"
pactl set-default-sink C; until_ says "C cannot off"; until_ filter_is 0; ok $? "one with more channels has none"
pactl set-default-sink A; until_ filter_is 1

# ---- the filter's life
[ "$(eq_pids | wc -l)" = 1 ]; ok $? "it is one process"
kill -9 "$(eq_pids)"; sleep 0.3; stop; play 60 0.2
until_ near A 50; ok $? "killed, it comes back"
tell off; until_ near A 200; until_ filter_is 0; ok $? "off, the sound is as it was ($(level A))"
tell on; tell off; tell on; tell off; tell on; sleep 1
filter_is 1 && [ "$(eq_pids | wc -l)" = 1 ]; ok $? "turned on and off in a hurry, there is one"
exec 3>&-; wait "$CLIENT_PID"; until_ filter_is 0; [ -z "$(eq_pids)" ]; ok $? "it goes with who started it"
client "A can on -12 0"; until_ filter_is 1; ok $? "and is back the next time, as it was"
kill -9 "$CLIENT_PID"; wait "$CLIENT_PID" 2>/dev/null; exec 3>&-; until_ filter_is 0; [ -z "$(eq_pids)" ]; ok $? "also when that one is killed"

client "A can on"; until_ filter_is 1; stop
pw_stop; until_ says "- cannot off"; ok $? "without a server there is none"
sleep 0.5; [ -z "$(eq_pids)" ]; ok $? "nor its process"
pw_start; until_ says "A can on -12"; until_ filter_is 1; [ "$(eq_pids | wc -l)" = 1 ]; ok $? "it is back with the server, once"
exec 3>&-; wait "$CLIENT_PID"

# ---- what it remembers
INI=$XDG_DATA_HOME/lumen/equalizer.ini
[ "$(grep -c '^\[' "$INI")" = 2 ]; ok $? "the file has both outputs"
printf '[A]\non=true\ngains=99;x;3\n\n[[B\n' >"$INI"
client "A can off 0 0 0 0 0 0 0 0"; ok $? "a damaged file is as none"
exec 3>&-; wait "$CLIENT_PID"
printf '[A]\non=true\ngains=99;-99;3;0;0;0;0;0\n' >"$INI"
client "A can on 12 -12 3 0"; ok $? "and levels out of range are brought in"
printf '#!/bin/sh\nexit 1\n' >"$WORK/pipewire"; chmod +x "$WORK/pipewire"
exec 3>&-; wait "$CLIENT_PID"
PATH=$WORK:$PATH client "A can on"; until_ grep -q failed "$WORK/out"; says "A can off 12"; ok $? "a filter that does not start is off, after some tries"
exec 3>&-

echo "1..$n"
[ "$fails" = 0 ]
