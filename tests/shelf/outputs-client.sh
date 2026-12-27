#!/bin/bash
# Test that choosing an output (openbox/audio.c) takes there what plays, also
# the programs that WirePlumber remembers with another one, on a PipeWire of
# its own.
#
#   BUILD=build tests/shelf/outputs-client.sh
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
    for i in $(seq 30); do "$@" && return 0; sleep 0.1; done
    return 1
}
tell() { echo "$*" >&3; }
says() { tell say; sleep 0.05; tail -n 1 "$WORK/out" | grep -q "^$1"; }
# of the program, not of the equalizer
stream() { pactl list short sink-inputs | awk -v f="$1" '$3 != "-" { print $f; exit }'; }
on() { [ "$(pactl list short sinks | awk -v s="$(stream 2)" '$1 == s { print $2 }')" = "$1" ]; }
stays() { sleep 0.8; on "$1"; }
pin() { pactl move-sink-input "$(stream 1)" "$1"; until_ on "$1"; }

pw_start
mkfifo "$WORK/in"; : >"$WORK/out"
"$CLIENT" <"$WORK/in" >"$WORK/out" 2>"$WORK/client.log" & CLIENT_PID=$!
exec 3>"$WORK/in"
until_ says "A can off"

tell label 1; sleep 0.1; [ "$(tail -n 1 "$WORK/out")" = "<Head phones>" ]; ok $? "a name is one line without spaces around ($(tail -n 1 "$WORK/out"))"
play 60 0.2; on A; ok $? "a program plays on the default output"
tell choose 1; until_ on B; ok $? "another is chosen: it goes there"
tell choose 0; until_ on A; pin B; stays B; ok $? "one that was given an output stays on it"
tell choose 0; until_ on A && stays A; ok $? "until one is chosen, also the one that is chosen already"
late=0
for i in 1 2 3 4 5; do
    pin C; tell choose 1; until_ on B || late=1
    pin C; tell choose 0; until_ on A || late=1
done
stays A && [ $late = 0 ]; ok $? "every time"
pactl set-default-sink B; until_ on B; ok $? "and from then on it follows the default one"

# remembered, while it does not play
pactl set-default-sink A; until_ on A; pin B; stop
play 60 0.2; stays B; ok $? "one that is remembered on an output comes back to it"
stop; tell choose 0; sleep 0.3; tell choose 2; sleep 0.3; tell choose 0; sleep 0.3
play 60 0.2; until_ on A && stays A; ok $? "but not after another was chosen"
stop; play 60 0.2; stays A; ok $? "nor the next time"
pin B; stop; play 60 0.2; stays B; ok $? "unless it is given one again"
stop
pw-play --target B "$WORK/tone.wav" >/dev/null 2>&1 3>&- & TONE=$!
tell choose 0; until_ on A; stop
pw-play --target B "$WORK/tone.wav" >/dev/null 2>&1 3>&- & TONE=$!
sleep 0.6; stays B; ok $? "one that asks for an output itself gets it"
stop

# what is in a filter was put there on purpose
pw-cli create-node adapter '{ factory.name=support.null-audio-sink node.name=V media.class=Audio/Sink audio.position=[FL FR] node.virtual=true object.linger=true }' >/dev/null
play 60 0.2; pin V; tell choose 1; sleep 0.5; stays V; ok $? "one that plays in a filter stays in it"
stop; tell choose 0; sleep 0.3; play 60 0.2; stays V; ok $? "also one that is remembered there"
tell choose 0; pactl move-sink-input "$(stream 1)" A; until_ on A

# a server that takes too long, or never does it: nothing is moved later on
read -r _ WP _ <<<"$PW"
pin C; kill -STOP "$WP"; tell choose 1; sleep 3.6; kill -CONT "$WP"; sleep 0.5
stays C; ok $? "a choice that is not done in time moves nothing later"
pactl set-default-sink A; stays C; ok $? "nor when another is chosen elsewhere"
tell choose 0; until_ on A; ok $? "and the next choice does"
stop

# the equalizer's own sound is not a program's
play 60 0.2; tell choose 0; tell on; tell gain 0 -12; until_ filter_is 1; until_ near A 50
tell choose 0; sleep 0.8; near A 50; ok $? "with the equalizer it is still heard through it ($(level A))"
tell choose 1; until_ near B 200; ok $? "and goes to another output without it ($(level B))"
tell choose 0; until_ near A 50; ok $? "and back ($(level A))"
kill -0 "$CLIENT_PID"; ok $? "nothing crashed"

echo "1..$n"
[ "$fails" = 0 ]
