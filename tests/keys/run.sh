#!/bin/bash
# Test that no key binding is lost when X says that the keyboard's map changed,
# as it does with the first key of each keyboard, and that a real change of it
# is followed. Runs Lumen on Xvfb.
#
#   tests/keys/run.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). Needs Xvfb, a C
# compiler, xdotool and xmodmap.
set -u
PREFIX=${1:-/usr/local}
HERE=$(cd "$(dirname "$0")" && pwd)
export DISPLAY=${DISP:-:92}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config
mkdir -p "$HOME"

n=0 fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else echo "not ok $n - $2"; fails=$((fails + 1)); fi
}
until_() {
    local i
    for i in $(seq 50); do "$@" && return 0; sleep 0.1; done
    return 1
}
runs() { [ "$(wc -l <"$WORK/ran")" = "$1" ]; }

cc -o "$WORK/remap" "$HERE/remap.c" -lX11 || exit 1
cat >"$WORK/ran.sh" <<X
#!/bin/sh
echo ran >>$WORK/ran
X
chmod +x "$WORK/ran.sh"; : >"$WORK/ran"
sed "s|</keyboard>|<keybind key=\"W-F7\"><action name=\"Execute\"><command>$WORK/ran.sh</command></action></keybind></keyboard>|" \
    "$HERE/../../data/rc.xml" >"$WORK/rc.xml"
Xvfb "$DISPLAY" -screen 0 800x600x24 -nolisten tcp >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1
"$PREFIX/bin/lumen-wm" --sm-disable --config-file "$WORK/rc.xml" >"$WORK/wm.log" 2>&1 & WM=$!
until_ sh -c 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q 0x'; sleep 0.5

xdotool key super+F7; until_ runs 1; ok $? "the first key of all runs its action"
"$WORK/remap" & REMAP=$!
: >"$WORK/ran"
for i in $(seq 100); do xdotool key --delay 2 super+F7; done
until_ runs 100; ok $? "none of a hundred is lost while the map is said to change (ran $(wc -l <"$WORK/ran"))"
kill $REMAP; wait $REMAP 2>/dev/null

# F7 goes to the key of F8
F7=$(xmodmap -pke | awk '$4 == "F7" { print $2; exit }') F8=$(xmodmap -pke | awk '$4 == "F8" { print $2; exit }')
xmodmap -e "keycode $F7 = F8" -e "keycode $F8 = F7"; sleep 0.5
: >"$WORK/ran"; xdotool key "super+$F8"
until_ runs 1; ok $? "a key that moves is followed"
: >"$WORK/ran"; xdotool key "super+$F7"; sleep 0.5
runs 0; ok $? "and not where it was"
kill -0 $WM; ok $? "the window manager is still there"

echo "1..$n"
[ "$fails" = 0 ]
