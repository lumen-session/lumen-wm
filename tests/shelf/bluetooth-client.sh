#!/bin/bash
# Test openbox/bluetooth.c against a BlueZ of its own (fake_bluez.py), on a bus
# of its own: never the computer's.
#
#   tests/shelf/bluetooth-client.sh
#
# BT_CLIENT is the program (default $BUILD/bt-client). Needs dbus-daemon and
# python3 with GObject; without them it is skipped.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CLIENT=${BT_CLIENT:-${BUILD:-$ROOT/build}/bt-client}
command -v dbus-daemon >/dev/null && python3 -c 'from gi.repository import Gio' 2>/dev/null ||
    { echo "1..0 # SKIP no dbus-daemon or python3-gi"; exit 0; }
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$WORK/bus
unset DBUS_SESSION_BUS_ADDRESS DISPLAY

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else
        echo "not ok $n - $2"; fails=$((fails + 1)); echo "#   $(now)"
        sed 's/^/# bluez: /' "$WORK/bluez.err" 2>/dev/null | tail -4
    fi
}
until_() {
    local i
    for i in $(seq 50); do "$@" && return 0; sleep 0.1; done
    return 1
}
bus() {
    rm -f "$WORK/bus"
    dbus-daemon --session --nofork --nopidfile --address="$DBUS_SYSTEM_BUS_ADDRESS" >/dev/null 2>&1 &
    BUS=$!
    until_ test -S "$WORK/bus"
}
bluez() {
    rm -f "$WORK/bluez.in"; mkfifo "$WORK/bluez.in"; : >"$WORK/calls"
    python3 "$ROOT/tests/shelf/fake_bluez.py" "$WORK/calls" <"$WORK/bluez.in" 2>"$WORK/bluez.err" &
    exec 5>"$WORK/bluez.in"
    until_ grep -q ready "$WORK/calls" || { echo "not ok - the fake BlueZ starts"; cat "$WORK/bluez.err"; exit 1; }
}
tell() { echo "$*" >&5; }
do_() { echo "$*" >&6; }
now() { tail -1 "$WORK/out"; }
says() { now | grep -qF -- "$1"; }
quiet() { ! says "$1"; }
asked() { grep -qx -- "$1" "$WORK/calls"; }
times() { [ "$(grep -cx -- "$2" "$WORK/calls")" = "$1" ]; }

bus
mkfifo "$WORK/in"
"$CLIENT" <"$WORK/in" >"$WORK/out" 2>"$WORK/err" &
PID=$!
exec 6>"$WORK/in"
sleep 0.5
! grep -q present=1 "$WORK/out"; ok $? "without BlueZ there is no adapter"
bluez
until_ says "present=1 powered=1"; ok $? "BlueZ comes: the adapter shows"
tell add Zeta paired battery=80; tell add alpha paired connected
until_ says "[alpha paired connected -1 ] [Zeta paired 80 ]"; ok $? "paired devices, by name, with their battery"
says "connected=1"; ok $? "and how many are connected"
tell set Zeta battery=79; until_ says "Zeta paired 79"; ok $? "the battery follows"
tell set Zeta battery=none; until_ says "Zeta paired -1"; ok $? "and may go"
tell set alpha connected=0; until_ says "connected=0"; ok $? "a device disconnects by itself"

do_ use Zeta; until_ says "Zeta paired connected"; ok $? "using a paired one connects it"
asked "Connect Zeta"; ok $? "BlueZ was asked"
do_ use Zeta; until_ says "[Zeta paired -1 ]"; ok $? "using it again disconnects it"
tell set Zeta connect=br-connection-page-timeout; do_ use Zeta
until_ says "Zeta paired -1 !It is off or too far away"; ok $? "a failure says why"
tell set Zeta connect=ok; do_ use Zeta; until_ says "[Zeta paired connected -1 ]"; ok $? "and is forgotten when it works"
tell set alpha connect=slow; do_ use alpha; until_ says "alpha paired -1 connecting"; ok $? "it says that it is connecting"
do_ use alpha; until_ asked "Disconnect alpha"; until_ says "[alpha paired -1 ]"; ok $? "using it meanwhile gives up, without an error"

# strangers
tell add Stranger; tell add Nameless noname; sleep 0.4
quiet Stranger; ok $? "a device that isn't paired is not listed"
do_ search; until_ says "searching=1"; until_ says "[Stranger new -1 ]"; ok $? "looking for devices lists it"
quiet AA; ok $? "but not one without a name"
do_ use Stranger; until_ says "[Stranger paired connected -1 ]"; ok $? "using it pairs and connects it"
asked "Set Stranger org.bluez.Device1 Trusted True"; ok $? "and trusts it, to connect by itself later"
asked "StopDiscovery /org/bluez/hci0"; ok $? "after it stops looking"
tell add Thief pair=AuthenticationRejected; do_ search; until_ says "Thief new"; do_ use Thief
until_ says "Thief new -1 !The device refused"; ok $? "a pairing that fails says why"
! asked "Connect Thief"; ok $? "and doesn't connect it"
! asked "Set Thief org.bluez.Device1 Trusted True"; ok $? "nor trusts it"
do_ end; until_ quiet Thief; ok $? "at the end the new ones go"
says "searching=0"; ok $? "and nothing is looked for"
tell add Slow pair=slow; do_ search; until_ says "Slow new"; do_ use Slow; until_ says "Slow new -1 pairing"
do_ use Slow; until_ asked "CancelPairing Slow"; until_ says "[Slow new -1 ]"; ok $? "a pairing can be given up"
do_ end

# the codes
new() { # name, how it pairs: found, and being paired
    tell add "$1" "pair=$2"; do_ search; until_ says "[$1 new"; do_ use "$1"
}
until_ asked "RegisterAgent /org/bluez /org/lumen/wm/bluetooth KeyboardDisplay"; ok $? "it answers for the codes"
asked "RequestDefaultAgent /org/bluez /org/lumen/wm/bluetooth"; ok $? "also of those who ask on their own"
new Phone confirm:42; until_ says "ask=confirm:Phone:000042:0:ours"; ok $? "a code to compare, with its zeros"
do_ yes; until_ says "[Phone paired connected -1 ]"; ok $? "saying yes pairs it"
quiet ask=; ok $? "and nothing more is asked"
new Fake confirm:7; until_ says ask=confirm:Fake; do_ reject; until_ says "[Fake new -1 ]"; ok $? "saying no doesn't, and is no error"
asked "agent RequestConfirmation error org.bluez.Error.Rejected"; ok $? "BlueZ is told"
new Keys passkey:123456; until_ says ask=digits:Keys; do_ answer 123456; until_ says "[Keys paired connected"; ok $? "a number is typed here"
new Keys2 passkey:000777; until_ says ask=digits:Keys2; do_ answer 777777; until_ says "[Keys2 new -1 !The code was not right]"; ok $? "a wrong one is said to be"
new Old pin:0000; until_ says ask=pin:Old; do_ answer 0000; until_ says "[Old paired connected"; ok $? "a PIN of an old device"
new Board show:1234; until_ says "ask=show:Board:001234:0:ours"; ok $? "a number to type on it"
tell typed Board 3; until_ says "ask=show:Board:001234:3"; ok $? "with how much was typed"
tell set Board typed=1; until_ says "[Board paired connected"; until_ quiet ask=; ok $? "it goes when it is done"
new Board2 show:99; until_ says ask=show:Board2; do_ reject; until_ asked "CancelPairing Board2"; until_ quiet ask=; ok $? "or when it is given up"
until_ says "[Board2 new -1 ]"; ok $? "and the device is as it was"
new Easy authorize; until_ says "[Easy paired connected"; ok $? "what was asked for here isn't asked again"
new Gone confirm:5; until_ says ask=confirm:Gone; tell del Gone; until_ quiet ask=; ok $? "the device goes with its question"
new Off confirm:5; until_ says ask=confirm:Off; tell cancel; until_ quiet ask=; ok $? "BlueZ takes it back"
do_ end
tell add Guest; tell ask Guest confirm:8; until_ says ask=confirm:Guest:000008:0:theirs; ok $? "one that asks on its own"
tell add Guest2; tell ask Guest2 confirm:9; until_ asked "asked Guest2 False"; ok $? "a second one is refused"
says ask=confirm:Guest:; ok $? "and the first still waits"
do_ yes; until_ asked "asked Guest True"; ok $? "it is let in"
tell ask Guest authorize; until_ says ask=allow:Guest; do_ reject; until_ quiet ask=; ok $? "or not"
busctl --version >/dev/null 2>&1 && NAME=$(busctl --address="$DBUS_SYSTEM_BUS_ADDRESS" --no-legend list | awk '$3 == "bt-client" || $3 ~ /client/ { print $1; exit }')
gdbus call --address "$DBUS_SYSTEM_BUS_ADDRESS" --dest "${NAME:-:1.1}" --object-path /org/lumen/wm/bluetooth \
    --method org.bluez.Agent1.RequestConfirmation /org/bluez/hci0/dev_AA_BB_CC_DD_EE_01 5 >"$WORK/other" 2>&1
grep -q Rejected "$WORK/other" && quiet ask=; ok $? "another program than BlueZ asks nothing"

tell ask Guest service; until_ says ask=service:Guest; ok $? "a device that isn't trusted asks to be let in"
do_ yes; until_ asked "agent AuthorizeService ok "; ok $? "and is"
do_ use Zeta; sleep 0.3; do_ use Zeta; until_ says "[Zeta paired connected"; tell ask Zeta service
until_ times 2 "agent AuthorizeService ok "; quiet ask=; ok $? "one that was connected from here needs no question"
tell ask Guest confirm:3; until_ says ask=confirm:Guest; until_ quiet ask=; ok $? "nobody answers: the question doesn't stay for ever"

# what may go wrong
tell set Zeta connected=0 connect=link:br-connection-profile-unavailable; sleep 0.2; do_ use Zeta; sleep 0.6
says "[Zeta paired -1 !There is nothing to connect it to]"; ok $? "it fails with the link up: it says why all the same"
tell set Zeta connect=ok; do_ use Zeta; until_ says "[Zeta paired connected -1 ]"
: >"$WORK/calls"; tell slow-search 300; do_ search; do_ end; sleep 0.8
[ "$(grep -c "^StopDiscovery" "$WORK/calls")" -ge 1 ] && tail -1 "$WORK/calls" | grep -q "^StopDiscovery"; ok $? "ended before it began, it doesn't go on looking"
do_ search; sleep 0.6; says "searching=1" && says "error=-"; ok $? "and can look again"
tell slow-search 0; tell adapter2 on; tell adapter2 off; sleep 0.3; says "searching=1"; ok $? "another adapter goes: this one still looks"
tell power off; until_ says "powered=0 switching=0 searching=0"; ok $? "switched off by others, it isn't looking"
tell power on; until_ says powered=1; do_ end
tell set alpha connect=slow; do_ use alpha; until_ says "alpha paired -1 connecting"; tell del alpha
until_ quiet alpha; ok $? "a device goes while it connects"
kill -0 $PID; ok $? "and nothing breaks"
tell add bad+name+$'\x1b'[31m paired; until_ says "bad name [31m"; ok $? "a name has no control characters"
do_ power off; until_ says "powered=0"; ok $? "it switches off"
do_ power on; until_ says "powered=1 switching=0"; ok $? "and on"
tell power off; until_ says "powered=0"; ok $? "another program switches it"
tell power-error Blocked through rfkill; do_ power on; until_ says "error=Blocked"; ok $? "switching it fails, and says why"
tell power-error; do_ power on; until_ says "powered=1 switching=0 searching=0 connected=7 error=-"; ok $? "until it works"
tell adapter off; until_ says "present=0"; ok $? "the adapter is taken out"
! now | grep -q '\['; ok $? "with its devices"
tell adapter on; until_ says "present=1"; ok $? "and back in"
tell add One paired; until_ says "[One paired"
tell die; until_ says "present=0"; ok $? "BlueZ goes"
exec 5>&-
bluez; until_ says "present=1"; ok $? "and comes back"
quiet One; ok $? "with nothing from before"
kill $BUS; wait $BUS 2>/dev/null; until_ says "present=0"; ok $? "the bus goes"
exec 5>&-
kill -0 $PID; ok $? "without taking the program with it"
sleep 1.5       # and it tries in vain
bus; bluez; until_ says "present=1" || until_ says "present=1"; ok $? "and comes back"
do_ restart; sleep 0.3; tell add Two paired; until_ says "[Two paired"; ok $? "it can stop and start again"
grep -q REENTERED "$WORK/out"; [ $? = 1 ]; ok $? "nothing is announced from inside a call"
do_ quit; until_ says bye; ok $? "it ends"
[ ! -s "$WORK/err" ]; ok $? "with nothing to complain about"
[ -s "$WORK/err" ] && head -5 "$WORK/err"
echo "1..$n"
exit $((fails > 0))
