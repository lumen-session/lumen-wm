#!/bin/bash
# Test openbox/network.c against a NetworkManager of its own (fake_nm.py), on a
# bus of its own: never the computer's.
#
#   tests/shelf/network-client.sh
#
# NET_CLIENT is the program (default $BUILD/net-client). Needs dbus-daemon and
# python3 with GObject; without them it is skipped.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CLIENT=${NET_CLIENT:-${BUILD:-$ROOT/build}/net-client}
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
        tail -3 "$WORK/calls" | sed 's/^/# asked: /'
        sed 's/^/# nm: /' "$WORK/nm.err" 2>/dev/null | tail -4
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
nm() {
    rm -f "$WORK/nm.in"; mkfifo "$WORK/nm.in"; : >"$WORK/calls"
    python3 "$ROOT/tests/shelf/fake_nm.py" "$WORK/calls" <"$WORK/nm.in" 2>"$WORK/nm.err" &
    exec 5>"$WORK/nm.in"
    until_ grep -q ready "$WORK/calls" || { echo "not ok - the fake NetworkManager starts"; cat "$WORK/nm.err"; exit 1; }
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
sleep 0.4
! grep -q here=1 "$WORK/out"; ok $? "without NetworkManager there is none"
nm
until_ says "here=1 present=1 powered=1"; ok $? "it comes, with its card"

tell ap Far strength=20; tell ap Near sec=psk strength=90 password=rightpass; tell ap Home sec=psk strength=40 password=homepass
tell save Home sec=psk password=homepass
until_ says "[Home 40 password saved] [Near 90 password asks] [Far 20 open]"; ok $? "the saved ones first, then by signal"
tell set Far strength=95; until_ says "[Far 95 open] [Near 90"; ok $? "the signal is followed"
tell ap Home id=Home2 sec=psk strength=70 password=homepass; until_ says "[Home 70 password saved]"; ok $? "two access points of a network are one, with the best signal"
tell ap Home id=Trap strength=99; until_ says "[Home 99 open]"; ok $? "but not one of its name without its password"
says "[Home 70 password saved]"; ok $? "which doesn't pass for the saved one"
tell del Trap; tell ap Hidden hex=0000 id=Zeros; tell ap Bad hex=41ff0a42 id=Bad; until_ says "[A"; ok $? "a name of any bytes is one line"
quiet "[?" && quiet "[ "; ok $? "a hidden network isn't listed"
tell del Bad; tell ap Work sec=eap strength=10; tell ap Old sec=wep strength=5 password=12345; until_ says "[Old 5 wep asks]"; ok $? "WEP asks for its key"
says "[Work 10 setup]"; ok $? "one that needs more than a password says so"
do_ use Work; until_ grep -q "refused Work" "$WORK/out"; ok $? "and isn't tried"

do_ use Home; until_ says "[Home 70 password saved connecting]"; ok $? "a saved one: it says that it is connecting"
until_ says "connected=Home "; ok $? "and that it is connected"
asked "Activate Home Home2"; ok $? "to the access point with the best signal"
tell set Home2 strength=66; until_ says "[Home 66"; ok $? "its signal is that of the one in use"
tell set Home strength=99; sleep 0.3; says "[Home 66"; ok $? "even if there is a better one"
tell roam; sleep 0.3; says "connected=Home "; ok $? "still connected between two access points"
tell del Home2; tell del Home; sleep 0.4; says "[Home 99 password saved connected]"; ok $? "even when none of them is heard, with the last signal"
tell ap Home id=Home2 sec=psk strength=66 password=homepass; tell ap Home sec=psk strength=99 password=homepass; sleep 0.3
do_ use Home; until_ says "connected=- "; ok $? "using it again disconnects it"
asked Disconnect; ok $? "so that it doesn't come back by itself"
says "[Home 99 password saved]"; ok $? "and it is still there"

do_ use Far; until_ says "connected=Far "; ok $? "an open one connects at once"
asked "Add Far"; ok $? "with nothing to say"
until_ says "[Far 95 open saved connected]"; ok $? "and is saved"
do_ use Near; until_ grep -q "refused Near" "$WORK/out"; ok $? "one with a password isn't tried without it"
do_ use Near wrongpass; until_ says "[Near 90 password saved connecting]"; ok $? "with one it connects"
until_ says "[Near 90 password asks !Wrong password, or a weak signal]"; ok $? "a wrong one says so"
until_ asked "Delete Near"; ok $? "and nothing of it is kept"
do_ use Near invalid1; until_ says "connecting" ; until_ says "[Near 90 password asks !That can't be its password]"; ok $? "nor of one that can't be"
do_ use Near rightpass; until_ says "connected=Near "; ok $? "the right one connects"
says "[Near 90 password saved connected]"; ok $? "and the network is saved, without the error"
times 1 "Delete Near"; ok $? "it stays"

# a saved one whose password was changed
do_ use Near; until_ says "connected=- "; tell set Near password=newpass99
do_ use Near; until_ says "[Near 90 password saved asks !Wrong password, or a weak signal]"; ok $? "a saved one with an old password asks again"
do_ use Near typo12345; until_ asked "Update Near typo12345 keeps"; until_ asked "Update Near rightpass keeps"; ok $? "a new one that is wrong isn't kept: the one there was is"
until_ says "[Near 90 password saved asks !Wrong"; tell set Near password=rightpass; do_ use Near '""'; until_ says "connected=Near "; ok $? "and may be tried again as it is"
times 1 "Update Near rightpass keeps"; ok $? "without a change"
do_ use Near; until_ says "connected=- "; tell set Near connect=7; do_ use Near; until_ says "[Near 90 password saved asks !Wrong"
tell set Near connect=slow; do_ use Near typo12345; until_ says "[Near 90 password saved asks connecting]"; until_ asked "Activate Near Near"; sleep 0.3; do_ use Near
until_ times 2 "Update Near rightpass keeps"; ok $? "nor when it is given up"
tell set Near connect=ok password=newpass99
do_ use Near newpass99; until_ says "connected=Near "; ok $? "and connects with the new one"
sleep 0.3; times 2 "Update Near rightpass keeps"; ok $? "which stays"
asked "Update Near newpass99 keeps"; ok $? "the rest of its settings are kept"
times 1 "Delete Near"; ok $? "a saved one is never deleted"

do_ use Old 54321; until_ says "[Old 5 wep asks !It gave no address]"; ok $? "a wrong WEP key is asked for again"
do_ use Old 12345; until_ says "connected=Old "; ok $? "the right one connects"

# an open one with an encrypted twin of another name
tell ap Twin sec=owe strength=3; tell ap Open strength=4 twin=Twin; until_ says "[Twin"; do_ use Open; until_ says "connected=Twin "; ok $? "it may end in an access point of another name"
quiet connecting; ok $? "and that is the end of it"
do_ use Far; until_ says "connected=Far "; ! asked "Delete Open"; ok $? "its profile stays"
tell del Twin; tell del Open; tell perm auth; sleep 0.3; tell ap Mine; until_ says "[Mine"; do_ use Mine; until_ asked "Add Mine for user:$(id -un):"; ok $? "who may not save it for everybody does it for themselves"
until_ says "connected=Mine "; tell perm yes; sleep 0.2; tell del Mine

# failures and giving up
tell ap Dhcp connect=17; until_ says "[Dhcp"; do_ use Dhcp; until_ says "[Dhcp 50 open !It gave no address]"; ok $? "another failure says why"
tell ap Slow connect=slow; until_ says "[Slow"; do_ use Slow; until_ says "[Slow 50 open saved connecting]"; ok $? "the error of the last one goes with the next try"
quiet "It gave"; ok $? "there is only one at a time"
do_ use Slow; until_ says "[Slow 50 open]"; ok $? "using it while it connects gives up, and leaves no trace"
asked "Delete Slow"; ok $? "nor in NetworkManager"
: >"$WORK/calls"; do_ use Slow; until_ says "saved connecting"; do_ use Home; until_ says "connected=Home "; ok $? "another one takes its place"
until_ says "[Slow 50 open]"; ok $? "and nothing of the first is kept"
tell answer 300; do_ use Slow; sleep 0.1; do_ use Slow; until_ says "[Slow 50 open]"; until_ asked "Delete Slow"; sleep 1; says "[Slow 50 open]"; ok $? "given up before it was answered, it is undone after"
: >"$WORK/calls"; tell set Slow connect=ok; do_ use Slow; until_ says "connected=Slow "; sleep 0.8; says "connected=Slow " && ! asked "Delete Slow"; ok $? "connected before it was answered, it stays"
tell answer 0

# other programs
tell set Home connect=ok; tell other Home; until_ says "connected=Home "; ok $? "what another program connects shows"
tell set Home connect=slow; do_ use Home; until_ says "connected=- "; tell other Home; until_ says "[Home 99 password saved connecting]"; ok $? "and what it is connecting"
do_ use Home; until_ says "[Home 99 password saved]"; ok $? "which can be stopped too"
tell set Home connect=53; tell other Home; sleep 0.6; says "[Home 99 password saved]"; ok $? "its failures aren't ours"
tell answer 500; tell other Home; do_ use Dhcp; tell set Dhcp connect=ok; until_ says "connected=Dhcp "; ! grep -q "Dhcp 50 open[^]]*out of reach" "$WORK/out"; ok $? "nor taken for those of the one that waits"
tell answer 0
tell set Home connect=ok; do_ use Slow; tell set Slow connect=slow; until_ says "connected=Slow "
do_ use Slow; until_ says "connected=- "; do_ use Slow; until_ says "[Slow 50 open saved connecting]"; tell other Home; until_ says "connected=Home "; sleep 0.8
says "[Slow 50 open saved]"; ok $? "one that another program takes over ends without an error"

# the order while it is looked at
tell power off; until_ says powered=0; do_ search; tell power on; until_ says "[Home"; [ "$(now | grep -o "\[Far 95.*\[Dhcp 50.*\[Work 10" | wc -l)" = 1 ]; ok $? "those that come together are in order"
do_ end
do_ search; until_ asked Scan; ok $? "it looks for networks"
until_ says searching=0; ok $? "and tells when it did"
order() { now | grep -o '\[[A-Za-z]*' | tr -d '[\n'; }
before=$(order); tell set Far strength=1; tell ap New strength=100; until_ says "[New 100 open]"
[ "$(order)" = "${before}New" ]; ok $? "meanwhile none moves, and a new one goes last"
do_ use Home; until_ says "connected=- "; [ "$(order)" = "${before}New" ]; ok $? "nor when one connects or disconnects"
do_ end; tell set New strength=99; until_ says "[New 99"; [ "$(order)" != "${before}New" ]; ok $? "after that they are in order again"

# the card
do_ power off; until_ says "powered=0 switching=0"; ok $? "it is switched off"
quiet "[Home"; ok $? "and no network shows"
do_ power on; until_ says "powered=1 switching=0"; ok $? "and on"
tell stuck on; do_ power off; until_ says "switching=1"; until_ says "powered=1 switching=0 searching=0 connected=- error=It did not work"; ok $? "a switch that does nothing doesn't wait for ever"
tell stuck off
tell power off; until_ says "powered=0"; ok $? "another program switches it off"
tell power on; until_ says "powered=1"; tell hw off; until_ says "powered=0"; ok $? "or a switch of the computer"
do_ power on; until_ says "error=Blocked: airplane mode or a switch"; ok $? "which this one can't undo, and says so"
tell hw on; until_ says "powered=1 switching=0"; ok $? "it comes back"
tell deny on; do_ power off; until_ says "switching=0 searching=0 connected=- error=Not allowed to change the network"; ok $? "who may not switch it is told"
do_ use Home; until_ says "saved !Not allowed to change the network]"; ok $? "nor connect"
tell deny off; do_ search; do_ end; until_ says "[Home 99 password saved]"; ok $? "once it was seen, why it failed is forgotten"
tell forget Near; until_ says "[Near 90 password asks]"; ok $? "one that is forgotten elsewhere asks again"
tell save Shared mode=ap; tell ap Shared; until_ says "[Shared 50 open]"; ok $? "a network of this computer's own isn't a saved one"
tell save Home sec=psk password=x used=99; sleep 0.3; [ "$(now | grep -o "\[Home" | wc -l)" = 1 ]; ok $? "two saved for one network show once"
do_ use Near newpass99; until_ says "connected=Near "; tell card off; until_ says "present=0"; ok $? "the card goes"
quiet "[Near"; ok $? "with its networks"
tell card on; until_ says "present=1"; ok $? "and comes back"

# NetworkManager and the bus go
do_ use Slow; until_ says "connecting"; tell die; until_ says "here=0"; ok $? "NetworkManager goes while it connects"
exec 5>&-; nm; tell ap Again; until_ says "[Again 50 open]"; ok $? "and is followed when it comes back"
quiet "connecting" && quiet "[Home"; ok $? "with nothing from before"
kill $BUS; until_ says "here=0"; ok $? "the bus goes"
exec 5>&-; bus; nm; tell ap More; until_ says "[More 50 open]"; ok $? "and comes back"
do_ restart; until_ says "[More 50 open]"; ok $? "it starts again"
kill -0 $PID; ok $? "it is still there"
do_ use More; do_ search; do_ quit; until_ grep -q bye "$WORK/out"; ok $? "and ends in the middle of a connection"
! grep -q REENTERED "$WORK/out"; ok $? "nothing is told from inside a call"
! grep -qiE "critical|warning|error" "$WORK/err"; ok $? "nothing to complain about"
head -5 "$WORK/err" | sed 's/^/# /'
echo "1..$n"
exit $((fails > 0))
