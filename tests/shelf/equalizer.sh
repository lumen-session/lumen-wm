#!/bin/bash
# Test the equalizer in the volume's panel, on a PipeWire of its own.
#
#   tests/shelf/equalizer.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). Needs Xvfb, xdotool,
# ImageMagick, and what tests/shelf/pipewire.sh does; without PipeWire it is
# skipped. KEEP=dir keeps pictures.
set -u
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
# without it all this would be done to the sound server in use
. "$ROOT/tests/shelf/pipewire.sh" || exit 1
[ "$XDG_RUNTIME_DIR" = "$WORK/run" ] || exit 1
ldd "$LUMEN" | grep -q libpulse || { echo "1..0 # SKIP built without libpulse"; exit 0; }
no=$(pw_missing); [ -z "$no" ] || { echo "1..0 # SKIP no $no"; exit 0; }
export DISPLAY=${DISP:-:98}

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
INI=$XDG_DATA_HOME/lumen/equalizer.ini
# saved OUTPUT ON GAINS: what the file has of an output, but for its effects
saved() {
    [ "$(sed -n "/^\[$1\]/,/^\$/p" "$INI" 2>/dev/null | grep '^on=\|^gains=' | paste -sd' ' | sed 's/ *$//')" = "on=$2 gains=$3;" ]
}
mkdir -p "$WORK/bin"
printf '#!/bin/sh\n' >"$WORK/bin/lumen-settings"; chmod +x "$WORK/bin/lumen-settings"; PATH=$WORK/bin:$PATH
sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><network><list>true</list></network></shelf>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"
pw_start
Xvfb "$DISPLAY" -screen 0 1000x900x24 -nolisten tcp >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" >"$WORK/wm.log" 2>&1 & WM=$!
sleep 2

shot() { import -window root "$WORK/$1.png"; [ -z "${KEEP:-}" ] || cp "$WORK/$1.png" "$KEEP"; }
# the panel: PX PY PH; fails when it is not open
panel() {
    local g
    g=$(xwininfo -root -tree | grep -o '300x[0-9]*+[0-9]*+[0-9]*' | awk -F'[x+]' '$2 > 200' | head -1)
    [ -n "$g" ] || return 1
    IFS='x+' read -r _ PH PX PY <<<"$g"
}
closed() { ! panel; }
tall() { panel && [ "$PH" -gt "$1" ]; }
low() { panel && [ "$PH" -lt "$1" ]; }
at() { xdotool mousemove "$1" "$2"; sleep 0.05; }
click() { at "$1" "$2"; xdotool click "${3:-1}"; sleep 0.1; }
# with three outputs (openbox/volume-panel.c)
SWITCH=190 PRESETS=314 TRACK=357 EFFECTS=489      # of the panel's height; the track's top, 4 px a dB
band() { echo $((PX + 10 + 35 * $1 + 17)); }
db() { echo $((PY + TRACK + 4 * (12 - $1))); }

GX=579 GY=856
opens() { panel || { click $GX $GY; until_ panel; }; }
opens || opens; ok $? "the panel opens"
short=$PH; shot off
! [ -e "$INI" ] && filter_is 0; ok $? "with the equalizer off"
click $((PX + 260)) $((PY + SWITCH))
until_ tall $((short + 100)); ok $? "its switch shows the bands"
until_ filter_is 1; ok $? "and starts it"
panel; at $((PX + 150)) $((PY + 20)); sleep 0.2; shot flat
until_ saved A true "0;0;0;0;0;0;0;0"; ok $? "it is saved"

at "$(band 0)" "$(db 0)"; xdotool mousedown 1; at "$(band 0)" "$(db 3)"; at "$(band 1)" "$(db 8)"; xdotool mouseup 1
until_ saved A true "8;0;0;0;0;0;0;0"; ok $? "a drag sets a band, and only that one"
click "$(band 7)" "$(db -5)"; until_ saved A true "8;0;0;0;0;0;0;-5"; ok $? "a click sets one"
at "$(band 3)" "$(db 0)"; xdotool click 4 click 4 click 4 click 5
until_ saved A true "8;0;0;2;0;0;0;-5"; ok $? "the wheel steps the one it is over"
sleep 0.6; at "$(band 0)" "$(db 8)"; xdotool click --repeat 2 --delay 60 1
until_ saved A true "0;0;0;2;0;0;0;-5"; ok $? "a double click puts it at 0"
sleep 0.6; click "$(band 4)" "$(db 1)"; click "$(band 5)" "$(db 1)"
until_ saved A true "0;0;0;2;1;1;0;-5"; ok $? "two clicks on two bands are not one"
sleep 0.6; click "$(band 4)" "$(db 3)"; click "$(band 4)" "$(db 9)"
until_ saved A true "0;0;0;2;9;1;0;-5"; ok $? "two clicks at two heights are not one either"
sleep 0.6; at "$(band 4)" "$(db 9)"; xdotool mousedown 1; at "$(band 4)" "$(db 6)"; at "$(band 4)" "$(db 9)"; xdotool mouseup 1
xdotool mousedown 1; at "$(band 4)" "$(db 1)"; xdotool mouseup 1
until_ saved A true "0;0;0;2;1;1;0;-5"; ok $? "a drag can be taken up again at once"
at "$(band 2)" "$(db 0)"; xdotool mousedown 1; at "$(band 2)" $((PY - 200)); at "$(band 2)" $((PY + 840)); xdotool mouseup 1
until_ saved A true "0;0;-12;2;1;1;0;-5"; ok $? "it stops at the ends"
panel; ok $? "and the panel stays"
click $((PX + 115)) $((PY + PRESETS)); until_ saved A true "6;5;3;1;0;0;0;0"; ok $? "a preset sets them all"
at $((PX + 150)) $((PY + 20)); sleep 0.2; shot bass
[ "$(pactl get-sink-volume A | grep -o '[0-9]*%' | head -1)" = 100% ]; ok $? "the volume was left alone"

# heard
play 60 0.2; l=$(level A); [ "$l" -gt 300 ]; ok $? "what is raised is louder ($l)"
play 5000 0.2; l=$(level A); [ "$l" -gt 140 ] && [ "$l" -lt 190 ]; ok $? "and the rest only a little lower ($l)"
stop

# the effects
effect() { echo $((PX + 10 + 93 * ($1 % 3) + 46)) $((PY + EFFECTS + 32 * ($1 / 3))); }
key() { [ "$(sed -n "/^\[A\]/,/^\$/s/^$1=//p" "$INI")" = "$2" ]; }
listening() { pactl list short source-outputs | awk '$3 != "-"' | grep -q .; }
silent() { ! listening; }
panel; listening; ok $? "the graph listens while the panel is open"
click $(effect 0); until_ key highpass true; ok $? "a button turns the high pass on"
at $(effect 0); xdotool click 4 click 4; until_ key highpass-hz 120; ok $? "the wheel over it moves where it starts"
click $(effect 1); until_ key lowpass true; ok $? "so does the low pass's"
click $(effect 2); until_ key space wide; ok $? "wider"
play 1000 0.1; sleep 0.3; at $((PX + 150)) $((PY + 20)); sleep 0.3; shot effects
click $(effect 4); until_ key space headphones; ok $? "headphones instead: one at a time"
click $(effect 4); until_ key space ""; ok $? "and none"
click $(effect 0); click $(effect 1); until_ key lowpass ""; key highpass "" && key highpass-hz 120; ok $? "off, where it starts is kept"
play 60 0.2; was=$(level A); at $(effect 5); xdotool mousedown 1; sleep 0.5; l=$(level A); shot compare; xdotool mouseup 1
[ "$l" -le "$was" ] && near A "$was"; ok $? "the comparison lasts while it is held ($was $l $(level A))"
xdotool mousemove $(effect 5) mousedown 1; sleep 0.3; xdotool key Escape; until_ closed; ok $? "closed while it is held"
xdotool mouseup 1; sleep 0.4; near A "$was" && silent; ok $? "the equalizer is back, and nobody listens ($(level A))"
stop; click $GX $GY; until_ panel

# held while its output changes
at "$(band 6)" "$(db 0)"; xdotool mousedown 1; sleep 0.1
pactl set-default-sink B; until_ low $((short + 50)); ok $? "another output shows its own, that is off"
at "$(band 6)" "$(db 9)"; xdotool mouseup 1; sleep 0.8
saved A true "6;5;3;1;0;0;0;0" && ! grep -q '^\[B' "$INI"; ok $? "and what was held changes neither"
until_ filter_is 0
pactl set-default-sink C; sleep 0.5; low $((short)); ok $? "one with more channels has no equalizer"
pactl set-default-sink A; until_ tall $((short + 100)); ok $? "back to the first, it is there"
until_ filter_is 1

was=$(pgrep -f "pipewire -c $WORK/")
xdotool key Escape; until_ closed; ok $? "Escape closes the panel"
"$LUMEN" --reconfigure; sleep 1.5
[ -n "$was" ] && [ "$(pgrep -f "pipewire -c $WORK/")" = "$was" ]; ok $? "reading the configuration again does not cut the sound"
"$LUMEN" --restart; sleep 3
kill -0 $WM && until_ filter_is 1 && [ "$(pgrep -f "pipewire -c $WORK/" | wc -l)" = 1 ]; ok $? "restarted in place, there is one"
[ -z "$(ps -o stat= --ppid $WM | grep Z)" ]; ok $? "and no dead process is left"
sed -i '/<shelf>/,/<\/shelf>/s/<enabled>yes</<enabled>no</' "$WORK/rc.xml"; "$LUMEN" --reconfigure
until_ filter_is 0; ok $? "without the shelf it goes"
kill -0 $WM; ok $? "and Lumen goes on"

! grep -q "waitid\|GLib-WARN\|CRITICAL" "$WORK/wm.log"; ok $? "nothing of it is complained about in the log"

echo "1..$n"
[ "$fails" = 0 ]
