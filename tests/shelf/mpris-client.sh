#!/bin/bash
# Test openbox/mpris.c against players of its own (fake_player.py), on a bus of
# its own: never the session's. And with VLC, where there is one.
#
#   tests/shelf/mpris-client.sh
#
# MPRIS_CLIENT is the program (default $BUILD/mpris-client). Needs dbus-daemon
# and python3 with GObject; without them it is skipped.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CLIENT=${MPRIS_CLIENT:-${BUILD:-$ROOT/build}/mpris-client}
command -v dbus-daemon >/dev/null && python3 -c 'from gi.repository import Gio' 2>/dev/null ||
    { echo "1..0 # SKIP no dbus-daemon or python3-gi"; exit 0; }
WORK=$(mktemp -d) || exit 1
trap 'exec 3>&- 5>&- 6>&-; kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export DBUS_SESSION_BUS_ADDRESS=unix:path=$WORK/bus HOME=$WORK
unset DISPLAY XDG_CONFIG_HOME XDG_RUNTIME_DIR

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else echo "not ok $n - $2"; fails=$((fails + 1)); echo "#   $(now)"; fi
}
until_() {
    local i
    for i in $(seq 40); do "$@" && return 0; sleep 0.1; done
    return 1
}
now() { tail -1 "$WORK/out"; }
says() { [ "$(now)" = "$1" ]; }
do_() { echo "$*" >&3; }

dbus-daemon --session --nofork --nopidfile --address="$DBUS_SESSION_BUS_ADDRESS" >/dev/null 2>&1 & BUS=$!
until_ test -S "$WORK/bus"
mkfifo "$WORK/in" "$WORK/a" "$WORK/b"
"$CLIENT" <"$WORK/in" >"$WORK/out" 2>"$WORK/err" & PID=$!
exec 3>"$WORK/in"

do_ open One; sleep 0.4; [ ! -s "$WORK/out" ]; ok $? "without players there is nothing to tell"
do_ close
python3 "$ROOT/tests/shelf/fake_player.py" org.mpris.MediaPlayer2.lister list <"$WORK/a" >"$WORK/a.out" 2>"$WORK/a.err" & A=$!
exec 5>"$WORK/a"
python3 "$ROOT/tests/shelf/fake_player.py" org.mpris.MediaPlayer2.browser <"$WORK/b" >"$WORK/b.out" 2>"$WORK/b.err" & B=$!
exec 6>"$WORK/b"
until_ grep -q ready "$WORK/a.out" && until_ grep -q ready "$WORK/b.out"; ok $? "two players"
a() { echo "$*" >&5; }
b() { echo "$*" >&6; }
b track 2; b status Paused; until_ grep -q 'did status' "$WORK/b.out"

do_ open One
until_ says "One|Band, Friend|Record|225|playing|>Two/Band, Friend|>Three/Band, Friend|>Four/Band, Friend"
ok $? "what plays, and what comes after"
do_ at; until_ grep -q '^at 6[56]' "$WORK/out"; ok $? "how far it is ($(now))"
sleep 0.5; do_ at; sleep 0.2; [ "$(now | cut -c4-)" -ge 655 ]; ok $? "and it goes on ($(now))"
a seek 100; sleep 0.2; do_ at; sleep 0.2; [[ "$(now)" == "at 100"* ]]; ok $? "taken elsewhere, it is there ($(now))"
a status Paused; until_ says "One|Band, Friend|Record|225|paused|>Two/Band, Friend|>Three/Band, Friend|>Four/Band, Friend"
ok $? "it pauses"
a status Playing
do_ play 1; until_ grep -qx "GoTo /t/2" "$WORK/a.out"; ok $? "another of the list is played"
until_ says "Three|Band, Friend|Record|225|playing|>Four/Band, Friend"; ok $? "and the list is what comes after that"
a track 3; until_ says "Four|Band, Friend|Record|225|playing"; ok $? "after the last there is nothing"
do_ play 0; do_ play 7; sleep 0.2; [ "$(grep -c GoTo "$WORK/a.out")" = 1 ]; ok $? "nor can it be played"
a tracks One Two -no+tags Four Five; until_ says "Four|Band, Friend|Record|225|playing|>Five/Band, Friend"; ok $? "the list changes"
a track 1; until_ says "Two|Band, Friend|Record|225|playing|>-no tags.ogg/|>Four/Band, Friend|>Five/Band, Friend"
ok $? "a file without tags has its name"

do_ open Three; until_ says "Three|Band, Friend|Record|225|paused"; ok $? "the island shows another player: so does this, without a list"
do_ open Nobody; until_ says "Two|Band, Friend|Record|225|playing|>-no tags.ogg/|>Four/Band, Friend|>Five/Band, Friend"
ok $? "a title of none is of the one that plays"
do_ close; do_ say; until_ says none; ok $? "closed, it knows nothing"
lines=$(wc -l <"$WORK/out"); a track 0; a seek 3; sleep 0.4; [ "$(wc -l <"$WORK/out")" = "$lines" ]; ok $? "nor listens"

# many changes at once are not as many questions
do_ open Two; until_ says "Two|Band, Friend|Record|225|playing|>-no tags.ogg/|>Four/Band, Friend|>Five/Band, Friend"
was=$(grep -c GetTracks "$WORK/a.out"); for i in $(seq 200); do echo "tracks One Two Six"; done >&5
until_ says "Two|Band, Friend|Record|225|playing|>Six/Band, Friend"; sleep 0.3
[ $(($(grep -c GetTracks "$WORK/a.out") - was)) -lt 100 ]; ok $? "200 changes of the list are not 200 questions ($(($(grep -c GetTracks "$WORK/a.out") - was)))"
do_ close

# one that does not answer
a hang on; sleep 0.1; do_ open One; do_ close; do_ open One; do_ close; sleep 0.2; kill -0 $PID; ok $? "closed before it was answered"
do_ open Three; until_ says "Three|Band, Friend|Record|225|paused"; ok $? "a player that hangs does not hide the other ($(now))"
do_ close; exec 5>&-; kill $A; wait $A 2>/dev/null
do_ open Three; until_ says "Three|Band, Friend|Record|225|paused"
exec 6>&-; kill $B; wait $B 2>/dev/null; do_ open Other; until_ says none; ok $? "a player that ends is not there"
do_ close

if command -v cvlc >/dev/null && command -v ffmpeg >/dev/null; then
    for t in Uno Dos Tres; do
        ffmpeg -v error -f lavfi -i anullsrc=r=8000:cl=mono -t 20 -metadata title=$t -metadata artist=Grupo "$WORK/$t.flac" 2>/dev/null
    done
    cvlc --intf dummy --control dbus --aout dummy --no-video "$WORK/Uno.flac" "$WORK/Dos.flac" "$WORK/Tres.flac" >"$WORK/vlc.log" 2>&1 & VLC=$!
    if until_ sh -c 'dbus-send --session --print-reply --dest=org.freedesktop.DBus / org.freedesktop.DBus.ListNames | grep -q MediaPlayer2.vlc'; then
        do_ open Uno; until_ sh -c "tail -1 '$WORK/out' | grep -q '^Uno|Grupo|.*|20|playing.*>Dos.*>Tres'"
        ok $? "VLC's list ($(now))"
        dos=$(dbus-send --session --print-reply --dest=org.mpris.MediaPlayer2.vlc /org/mpris/MediaPlayer2 org.freedesktop.DBus.Properties.Get string:org.mpris.MediaPlayer2.TrackList string:Tracks | grep -o '/org/videolan/vlc/playlist/[0-9]*' | sed -n 2p)
        dbus-send --session --print-reply --dest=org.mpris.MediaPlayer2.vlc /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.TrackList.RemoveTrack objpath:"$dos" >/dev/null
        until_ sh -c "tail -1 '$WORK/out' | grep -q '^Uno|.*playing|>Tres/Grupo$'"; ok $? "one that is taken from it goes ($(now))"
        do_ play 0; until_ sh -c "tail -1 '$WORK/out' | grep -q '^Tres|'"; ok $? "and it plays what is chosen ($(now))"
    fi
    kill $VLC; wait $VLC 2>/dev/null
fi
# the end of the bus is not the end of who asks
do_ open Uno; sleep 0.3; kill $BUS; wait $BUS 2>/dev/null; sleep 0.4; do_ close; do_ open Uno; sleep 0.2
kill -0 $PID; ok $? "the bus ends, and it goes on"
kill -0 $PID && [ ! -s "$WORK/err" ]; ok $? "nothing to complain about $(head -c 300 "$WORK/err")"
echo "1..$n"
[ "$fails" = 0 ]
