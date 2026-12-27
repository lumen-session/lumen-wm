#!/bin/bash
# Test the equalizer's effects, its limiter and its comparison
# (openbox/equalizer.c) on a PipeWire of its own, by what the output plays.
#
#   BUILD=build tests/shelf/effects-client.sh
set -u
CLIENT=${BUILD:-build}/eq-client
WORK=$(mktemp -d) || exit 1
trap 'exec 3>&-; kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
# without it all this would be done to the sound server in use
. "$(dirname "$0")/pipewire.sh" || exit 1
[ "$XDG_RUNTIME_DIR" = "$WORK/run" ] || exit 1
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
    for i in $(seq 12); do "$@" && return 0; sleep 0.1; done
    return 1
}
mkfifo "$WORK/in"
client() {
    : >"$WORK/out"
    "$CLIENT" <"$WORK/in" >"$WORK/out" 2>>"$WORK/client.log" & CLIENT_PID=$!
    exec 3>"$WORK/in"
    until_ says "$1"
}
quit() { exec 3>&-; wait "$CLIENT_PID"; }
tell() { echo "$*" >&3; }
says() { tell say; sleep 0.05; tail -n 1 "$WORK/out" | grep -q "^$1"; }
has() { tell effects; sleep 0.05; [ "$(tail -n 1 "$WORK/out")" = "$1" ]; }
INI=$XDG_DATA_HOME/lumen/equalizer.ini

pw_start
client "A can off"; tell on; until_ filter_is 1
play 80 0.2; tell high 1 80; until_ near A 141; ok $? "the high pass takes 3 dB where it is ($(level A))"
tell high 1 300; until_ near A 14; ok $? "and nearly all well under it ($(level A))"
tell high 0 300; until_ near A 200; ok $? "off, nothing ($(level A))"
play 6000 0.2; tell low 1 6000; until_ near A 141; ok $? "so does the low pass ($(level A))"
tell low 0 8000; until_ near A 200; ok $? "off, nothing ($(level A))"

# one side alone
play 5000 0.2 left; near A 200; tell space 2; until_ near A 100; ok $? "in mono, half of each side ($(level A))"
tell space 1; until_ near A 230; ok $? "wider, what only a side has is louder ($(level A))"
tell space 3; until_ near A 170; ok $? "for headphones, a high sound stays on its side ($(level A))"
tell space 0; until_ near A 200; ok $? "and none ($(level A))"

# what nothing would hold
for b in 0 1 2 3 4 5 6 7; do tell gain $b 12; done
play 5000 0.9; until_ near A 980; ok $? "what is too loud is held at the limit ($(level A))"
tell compare 1; until_ near A 900; ok $? "compared, the sound as it was ($(level A))"
tell compare 0; until_ near A 980; ok $? "and back ($(level A))"
tell preset 0; tell gain 7 -12; play 60 0.2; until_ near A 200; ok $? "one that is lowered does not raise the others ($(level A))"
tell preset 0

# ---- the graph's sound
# graph BAND: before and after, in hundredths of its height
graph() { tell graph "$1"; sleep 0.15; read -r before after <<<"$(tail -n 1 "$WORK/out")"; }
listening() { pactl list short source-outputs | awk '$3 != "-"' | grep -q .; }
silent() { ! listening; }
shows() { graph "$1"; [ "$before" -ge "$2" ] && [ "$after" -ge "$3" ] && [ "$after" -le "$4" ]; }
play 1000 0.02; until_ silent; ok $? "nobody listens"
tell listen 1; until_ listening; ok $? "until it is asked for"
tell gain 3 -12; until_ shows 3 50 30 50; ok $? "what comes in is known, and what goes out ($before $after)"
graph 7; [ "$before" -lt 20 ]; ok $? "only where it is ($before $after)"
pactl set-default-sink B; until_ silent; ok $? "without a filter it stops"
pactl set-default-sink A; until_ filter_is 1; until_ listening && until_ shows 3 50 30 50; ok $? "and starts with the next ($before $after)"
tell listen 0; until_ silent; ok $? "and it is let go"
for b in 1 2 3; do printf 'listen 1\nlisten 0\n' >&3; done; sleep 0.8; silent; ok $? "also before it was all there"
tell gain 3 0

# ---- where the filter plays
play 60 0.2; tell gain 0 -12; until_ near A 50
own() { pactl list short sink-inputs | awk '$3 == "-" { print $1; exit }'; }
pactl move-sink-input "$(own)" B 2>/dev/null; sleep 0.5; near A 50; ok $? "its sound can't be sent elsewhere ($(level A))"
tell off; until_ filter_is 0; tell on; until_ filter_is 1; until_ near A 50; ok $? "nor is that remembered ($(level A))"
pw-loopback --capture-props='{ media.class = Audio/Sink node.name = V }' --playback-props='{ node.name = V_out target.object = B }' >/dev/null 2>&1 3>&- & LOOP=$!
until_ pactl set-default-sink V 2>/dev/null; until_ says "V can off"; tell on; tell gain 0 -12
until_ filter_is 1; until_ near B 50; ok $? "an output that is a filter itself has its equalizer too ($(level B))"
pactl set-default-sink A; kill $LOOP; until_ says "A can on"; until_ filter_is 1; tell gain 0 0

# ---- kept
tell high 1 120; tell low 0 5000; tell space 3; sleep 0.7
grep -q '^highpass=true' "$INI" && ! grep -q '^lowpass=' "$INI" && grep -q '^space=headphones' "$INI"; ok $? "they are written"
quit; client "A can on"; until_ has "1 120 0 5000 3"; ok $? "and are there the next time"
quit; printf '[A]\non=true\ngains=0;0;0;0;0;0;0;0;\nhighpass=maybe\nhighpass-hz=9999\nlowpass-hz=-5\nspace=cave\n' >"$INI"
client "A can on"; until_ has "0 300 0 8000 0"; ok $? "what makes no sense is the default"
tell high 0 80; sleep 0.7; ! grep -q 'pass\|space' "$INI"; ok $? "and the default is not written"
# not in the same instant: PipeWire then has another default now and then without
# telling its clients, pw-metadata neither
tell compare 1; sleep 0.2; tell gain 0 -12; sleep 0.2; pactl set-default-sink B; until_ says "B can off"; pactl set-default-sink A
until_ says "A can on"; until_ filter_is 1; play 60 0.2; until_ near A 50; ok $? "another output ends the comparison ($(level A))"
# what tells the filter is late, and the output is another by then
mkdir "$WORK/late"; printf '#!/bin/sh\n[ "$1" = set-param ] && [ -e %s/slow ] && sleep 2\nexec %s "$@"\n' "$WORK" "$(command -v pw-cli)" >"$WORK/late/pw-cli"
chmod +x "$WORK/late/pw-cli"; quit; PATH=$WORK/late:$PATH client "A can on"; until_ filter_is 1; until_ near A 50
touch "$WORK/slow"; tell gain 0 12; sleep 0.2; tell gain 0 -12; pactl set-default-sink B; until_ says "B can off"
pactl set-default-sink A; until_ says "A can on"; until_ filter_is 1; until_ near A 50; sleep 2.2; near A 50
ok $? "what was for the filter before is not for the next ($(level A))"; rm "$WORK/slow"
quit

# ---- a PipeWire without what the limiter is made of
real=$(command -v pipewire)
printf '#!/bin/sh\ngrep -q sqrt "$2" && exit 1\nexec %s "$@"\n' "$real" >"$WORK/pipewire"; chmod +x "$WORK/pipewire"
stop; tone=$PATH; PATH=$WORK:$PATH; client "A can on -12"; PATH=$tone
for i in 1 2 3 4 5; do until_ filter_is 1 && break; done; ok $? "without the limiter there is a filter all the same"
play 60 0.2; tell gain 0 12; until_ near A 200; ok $? "and the whole is lowered by as much as it was raised ($(level A))"
quit

echo "1..$n"
[ "$fails" = 0 ]
