#!/bin/bash
# Test the volume on the shelf against a sound server of its own: that it
# follows the server at once, the zoom that says whether it goes up or down,
# and the panel with the outputs and the microphones.
#
#   tests/shelf/volume.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). LUMEN names another
# binary, PULSEAUDIO the server. Needs Xvfb, xdotool, ImageMagick, pactl and
# pulseaudio; without the last two it is skipped. KEEP=dir keeps pictures.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
PULSEAUDIO=${PULSEAUDIO:-pulseaudio}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
for c in "$PULSEAUDIO" pactl; do
    command -v "$c" >/dev/null || { echo "1..0 # SKIP no $c"; exit 0; }
done
ldd "$LUMEN" | grep -q libpulse ||
    { echo "1..0 # SKIP built without libpulse"; exit 0; }
export DISPLAY=${DISP:-:92}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home" "$WORK/run" "$WORK/bin"
chmod 700 "$WORK/run"
# never the user's own server
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config \
    XDG_RUNTIME_DIR=$WORK/run PULSE_RUNTIME_PATH=$WORK/run \
    PULSE_SERVER=unix:$WORK/run/native PATH=$WORK/bin:$PATH
unset DBUS_SESSION_BUS_ADDRESS PIPEWIRE_REMOTE

n=0
fails=0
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
server() {
    # it does not start where a server is named already
    env -u PULSE_SERVER "$PULSEAUDIO" -n --daemonize=no --use-pid-file=no --exit-idle-time=-1 \
        --disallow-exit \
        -L "module-native-protocol-unix auth-anonymous=1 socket=$WORK/run/native" \
        -L "module-null-sink sink_name=A sink_properties=device.description=Speakers" \
        -L "module-null-sink sink_name=B sink_properties=device.description=Headphones" \
        -L "module-null-source source_name=M description=Desk" \
        -L "module-null-source source_name=N description=Camera" \
        >"$WORK/server.log" 2>&1 &
    SERVER=$!
    until_ pactl info >/dev/null 2>&1 ||
        { echo "not ok - the sound server starts"; cat "$WORK/server.log"; exit 1; }
    pactl set-default-sink A
    pactl set-default-source M
    pactl set-sink-volume A "$1"
    pactl set-source-volume M 50%
}
out() { pactl get-sink-volume "${1:-A}" | grep -o '[0-9]*%' | head -1; }
mic() { pactl get-source-volume "${1:-M}" | grep -o '[0-9]*%' | head -1; }
is() { [ "$($1 ${3:-})" = "$2" ]; }
sink() { [ "$(pactl get-default-sink)" = "$1" ]; }
source_() { [ "$(pactl get-default-source)" = "$1" ]; }
muted() { pactl get-sink-mute A | grep -q yes; }
mic_muted() { pactl get-source-mute M | grep -q yes; }

# what stands for the settings and for PipeWire's tool, which only serves while
# there is no server
cat >"$WORK/bin/lumen-settings" <<END
#!/bin/sh
echo "\$@" >>$WORK/settings
END
cat >"$WORK/bin/wpctl" <<END
#!/bin/sh
[ "\$1" = get-volume ] && cat $WORK/level || echo "\$@" >>$WORK/wpctl
END
echo "Volume: 0.40" >"$WORK/level"
chmod +x "$WORK/bin/"*
sed "0,/<enabled>no</s//<enabled>yes</
     s|<material>theme<|<material>dark<|
     s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><network><list>true</list></network></shelf>|
     s|</keyboard>|<keybind key=\"XF86AudioRaiseVolume\"><action name=\"Execute\"><command>pactl set-sink-volume A +5%</command></action></keybind><keybind key=\"XF86Calculator\"><action name=\"Execute\"><command>touch $WORK/program</command></action></keybind></keyboard>|" \
    "$ROOT/data/rc.xml" >"$WORK/rc.xml"

Xvfb "$DISPLAY" -screen 0 1000x700x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" >"$WORK/wm.log" 2>&1 &
WM=$!
sleep 2

# where things are: the glyph, and the panel over it with 2 outputs and 2
# microphones (openbox/volume-panel.c)
GX=579 GY=656
PX=$((GX - 150)) PY=$((700 - 16 - 56 - 10 - 320))
OUT_Y=$((PY + 54)) MIC_Y=$((PY + 189))
at() { xdotool mousemove "$1" "$2"; }
click() { at "$1" "$2"; xdotool click "${3:-1}"; }
shot() { import -window root "$WORK/$1.png"; [ -z "${KEEP:-}" ] || cp "$WORK/$1.png" "$KEEP"; }
part() { convert "$WORK/$1.png" -crop "$2" +repage "$WORK/part-$1.png"; }
differ() { # picture, picture, area: how many pixels are not the same
    part "$1" "$3"; part "$2" "$3"
    [ "$(compare -metric AE "$WORK/part-$1.png" "$WORK/part-$2.png" null: 2>&1 |
        awk '{ printf "%d", $1 }')" -gt "${4:-4}" ]
}
GLYPH=36x44+$((GX - 18))+634
PANEL=280x300+$((PX + 10))+$((PY + 9))
panel_open() { shot now; differ now closed "$PANEL" 2000; }
panel_closed() { ! panel_open; }
gone() { ! kill -0 "$1" 2>/dev/null; }

# ---- no server: the commands
at "$GX" "$GY"; sleep 0.3
xdotool click 4
until_ grep -qs "set-volume.*5%+" "$WORK/wpctl"; ok $? "without a server the wheel runs the command"

# ---- the server comes after the shelf
server 40%
sleep 2.5
rm -f "$WORK/wpctl"
at 100 100; sleep 0.6; shot closed

pactl set-sink-volume A 70%; sleep 0.25; shot fast; sleep 0.6; shot after
differ fast closed "$GLYPH"; ok $? "a change made elsewhere shows at once"
differ after closed "$GLYPH"; ok $? "and stays"

# over the glyph: only a copy larger than it gets there
AROUND=30x8+$((GX - 15))+632
zooms() { # from, to: pictures around the change, any of them may catch it
    local i
    pactl set-sink-volume A "$1"; sleep 0.6
    for i in 0 1 2 3 4 5 6 7; do
        { sleep "0.$((i * 5 / 10))$((i * 5 % 10))"; shot "moving$i"; } &
        shots[i]=$!
    done
    pactl set-sink-volume A "$2"
    wait "${shots[@]}"; sleep 0.4; shot still
    for i in 0 1 2 3 4 5 6 7; do
        differ "moving$i" still "$AROUND" 10 && return 0
    done
    return 1
}
zooms 70% 80%; ok $? "it zooms when it goes up"
zooms 80% 60%; ok $? "it zooms when it goes down"

pactl set-sink-volume A 40%; sleep 0.5
at "$GX" "$GY"
xdotool click --repeat 5 --delay 15 4
until_ is out 65%; ok $? "five fast steps of the wheel are 25 %"
xdotool click --repeat 12 --delay 10 4
until_ is out 100%; sleep 0.4; is out 100%; ok $? "and it stops at 100 %"
pactl set-sink-volume A 120%; sleep 0.4
xdotool click 4; sleep 0.4
is out 120%; ok $? "a step up leaves a higher level as it is"
xdotool click 5
until_ is out 115%; ok $? "and a step down lowers it"
[ ! -e "$WORK/wpctl" ]; ok $? "none of it ran a command"
pactl set-sink-volume A 40%; sleep 0.6; shot loud
xdotool click 2
until_ muted; ok $? "the middle button mutes"
sleep 0.5; shot mute
differ loud mute "$GLYPH"; ok $? "and it shows"
xdotool click 2; until_ eval '! muted'

# ---- the panel
at 100 100; sleep 0.5; shot closed
click "$GX" "$GY" 3; at $((GX)) $((GY))
until_ panel_open; ok $? "the right button opens the panel"
sleep 0.3; shot panel
xdotool key Escape
until_ panel_closed; ok $? "Escape closes it"
click "$GX" "$GY"
until_ panel_open; ok $? "the left button opens it"

SX=$((PX + 50))
at $((SX + 71)) "$OUT_Y"; xdotool mousedown 1
for x in 80 95 110 120 134; do at $((SX + x)) $((OUT_Y + 3)); sleep 0.02; done
until_ is out 75%; ok $? "a drag sets the level"
at $((SX + 500)) $((OUT_Y - 80)); until_ is out 100%; ok $? "also away from the slider"
at $((SX + 89)) "$OUT_Y"; xdotool mouseup 1
until_ is out 50%; sleep 0.3; is out 50%; ok $? "and stays where it was let go"
panel_open; ok $? "the panel stays open"
is mic 50%; ok $? "the microphone was left alone"
click $((SX + 142)) "$MIC_Y"
until_ is mic 79%; ok $? "a click sets the microphone"
xdotool click 5
until_ is mic 74%; ok $? "the wheel steps what it is over"
click $((PX + 26)) "$MIC_Y"
until_ mic_muted; ok $? "its button mutes the microphone"
! muted; ok $? "and nothing else"
click $((PX + 26)) "$OUT_Y"
until_ muted; ok $? "the speaker's mutes the output"
click $((PX + 26)) "$OUT_Y"; until_ eval '! muted'

shot before; pactl set-sink-volume A 20%; sleep 0.6; shot after
differ before after "200x30+$SX+$((OUT_Y - 15))" 50; ok $? "the panel follows changes made elsewhere"
xdotool key XF86AudioRaiseVolume
until_ is out 25%; ok $? "a volume key works with it open"
panel_open; ok $? "and leaves it open"

# a key that starts a program (a locker needs the pointer and the keyboard)
xdotool key XF86Calculator
until_ test -e "$WORK/program"; ok $? "a key that starts a program works too"
until_ panel_closed; ok $? "and closes it"
click "$GX" "$GY"; until_ panel_open

# a window more makes the shelf wider: the panel goes with its glyph
place_of() { xwininfo -root -tree | grep -o '300x320+[0-9]*+' | head -1; }
was=$(place_of)
xterm -geometry 20x5+0+0 -e sleep 60 & XTERM=$!
moved() { [ -n "$(place_of)" ] && [ "$(place_of)" != "$was" ]; }
until_ moved; ok $? "the panel follows its glyph when the shelf changes"
kill "$XTERM"; back() { [ "$(place_of)" = "$was" ]; }
until_ back

# the output goes while its slider is held
C=$(pactl load-module module-null-sink sink_name=C)
pactl set-sink-volume A 20%; pactl set-default-sink C; sleep 0.6
CY=$((OUT_Y - 30))      # a device more
at $((SX + 71)) "$CY"; xdotool mousedown 1; sleep 0.2
until_ is out 40% C
pactl unload-module "$C"; until_ sink A; sleep 0.5
at $((SX + 160)) "$OUT_Y"; sleep 0.4
is out 20%; ok $? "a drag ends with its output, and leaves the next one alone"
xdotool mouseup 1; pactl set-sink-volume A 25%

click $((PX + 120)) $((PY + 117))
until_ sink B; ok $? "a click makes an output the default"
click $((PX + 120)) $((PY + 252))
until_ source_ N; ok $? "and a microphone"
sleep 0.8; at 100 100
shot before
pactl unload-module "$(pactl list short modules | awk '/sink_name=B/ { print $1 }')"
until_ sink A; sleep 0.5; shot after
kill -0 "$WM"; ok $? "the default output goes away with the panel open"
differ before after "$PANEL" 200; ok $? "and leaves the panel"
[ "$(xwininfo -root -tree | grep -c '300x290')" = 1 ]; ok $? "which takes its new size"
click $((PX + 120)) $((PY + 295))
until_ grep -qs sound "$WORK/settings"; ok $? "the last entry opens the settings"
until_ panel_closed; ok $? "and closes the panel"
at 100 100; sleep 5     # they have a tile on the shelf while they start
click "$GX" "$GY"; until_ panel_open
click 100 100
until_ panel_closed; ok $? "a click elsewhere closes it"

# ---- the server goes, and comes back
at 100 100; pactl set-sink-volume A 80%; echo "Volume: 0.80" >"$WORK/level"
sleep 0.8; shot before
click "$GX" "$GY"; until_ panel_open
kill "$SERVER"; until_ gone "$SERVER"; sleep 0.5
kill -0 "$WM"; ok $? "the server goes with the panel open"
until_ panel_closed; ok $? "which closes it"
at 100 100; shot after
! differ before after "$GLYPH"; ok $? "and the level is not one from before the server"
rm -f "$WORK/run/native"
server 80%
sleep 2.5
at "$GX" "$GY"; xdotool click 5
until_ is out 75%; ok $? "a server that comes back is followed again"

echo "1..$n"
[ "$fails" = 0 ]
