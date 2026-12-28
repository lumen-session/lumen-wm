#!/bin/bash
# Test the usage island: it shows what its command says, closes the rings as more is used, changes their colour when
# little is left, counts the time and hides without anything to say.
#
#   tests/shelf/usage.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). LUMEN names another binary; SHOT=dir keeps the pictures.
# Needs Xvfb and ImageMagick.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DISPLAY=${DISP:-:91}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config
unset XDG_STATE_HOME
FILE=$HOME/.local/state/lumen/claude-usage
mkdir -p "$(dirname "$FILE")"

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else echo "not ok $n - $2"; fails=$((fails + 1)); fi
}

sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|<clock>[^<]*<|<clock>88:88<|
     s|<accent/>|<accent>#00ff00</accent>|; s|<accent></accent>|<accent>#00ff00</accent>|
     s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><network></network><usage><enabled>yes</enabled><interval>1</interval></usage></shelf>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"

# say AGE USED SECONDS [USED SECONDS]: told so long ago, how much is used, and until when
say() {
    now=$(date +%s)
    { echo $((now - $1)); shift; while [ $# -gt 1 ]; do echo "5 h|$1|$((now + $2))"; shift 2; done; } >"$FILE.new"
    mv "$FILE.new" "$FILE"
    sleep 2.2
}
shot() { import -window root "$WORK/$1.png"; [ -n "${SHOT:-}" ] && mkdir -p "$SHOT" && cp "$WORK/$1.png" "$SHOT/usage-$1.png"; }
# colour SHOT RGB: how many pixels are nearly of it
colour() { convert "$WORK/$1.png" -fill black -fuzz 12% +opaque "$2" -fill white -opaque "$2" -format '%[fx:int(mean*w*h+.5)]' info:; }
differ() { compare -metric AE -fuzz 4% "$WORK/$1.png" "$WORK/$2.png" null: 2>&1 | awk '{print int($1)}'; }

# a lumen-claude-usage of the test's own, which only notes how it was run
mkdir "$WORK/bin"
printf '#!/bin/sh\necho "$*" >>"%s/setup"\n' "$WORK" >"$WORK/bin/lumen-claude-usage"
chmod +x "$WORK/bin/lumen-claude-usage"
export PATH=$WORK/bin:$PATH

Xvfb "$DISPLAY" -screen 0 1000x200x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" >/dev/null 2>&1 &
sleep 3
GREEN='#00ff00' ORANGE='rgb(245,148,41)' RED='rgb(237,69,69)'
shot none
grep -qx -- --setup "$WORK/setup" 2>/dev/null; ok $? "the island being on sets Claude Code up"
say 0 20 9000 40 200000; shot some
[ "$(differ none some)" -gt 1000 ]; ok $? "the island comes with the first numbers"
a=$(colour some "$GREEN")
say 0 40 9000 70 200000; shot more
b=$(colour more "$GREEN")
[ "$a" -gt 40 ] && [ "$b" -gt $((a * 3 / 2)) ]; ok $? "the rings close as more is used ($a, then $b pixels)"
say 0 80 9000 95 200000; shot full
[ "$(colour full "$ORANGE")" -gt 40 ] && [ "$(colour full "$RED")" -gt 40 ] && [ "$(colour full "$GREEN")" -lt 5 ]
ok $? "they are orange, then red, when little is left"
say 0 40 9000 70 65; shot soon
say 0 40 9000 70 55; shot sooner
[ "$(differ soon sooner)" -gt 3 ]; ok $? "the time that is left counts down"
say 4000 40 9000 70 200000; shot old
[ "$(colour old "$GREEN")" -gt 40 ]; ok $? "what was told long ago is as solid"
say 0 90 -5 90 -5; shot again
[ "$(colour again "$RED")" -lt 5 ]; ok $? "nothing is used once it started again"
printf 'odd\n|||\n5 h|x\n\xff\xfe|1|2\n' >"$FILE"; sleep 2.2; shot odd
kill -0 %2 2>/dev/null; ok $? "odd output does no harm"
rm "$FILE"; sleep 2.2; shot gone
[ "$(differ none gone)" -lt 60 ]; ok $? "and it goes when there is nothing to say"
echo "1..$n"
[ "$fails" = 0 ]
