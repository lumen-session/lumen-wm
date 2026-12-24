# For the equalizer's tests, which source it: a PipeWire of their own, with the
# outputs A and B and no hardware. Needs WORK, a directory that is removed.
# pw_missing says what is not installed, pw_start starts it, pw_stop stops it.
pw_missing() {
    local c d
    for c in pipewire pipewire-pulse wireplumber pw-cli pw-play pw-record pw-link pactl python3; do
        command -v "$c" >/dev/null || { echo "$c"; return; }
    done
    for d in /usr/share /usr/local/share; do
        [ -e "$d/wireplumber/scripts/lib/filter-utils.lua" ] && return
    done
    echo "WirePlumber 0.5"
}
mkdir -p "$WORK/run" "$WORK/home/.config/pipewire/pipewire.conf.d" \
    "$WORK/home/.config/wireplumber/wireplumber.conf.d"
chmod 700 "$WORK/run"
# never the user's own server, nor the bus it is on
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config \
    XDG_DATA_HOME=$WORK/home/.local/share XDG_STATE_HOME=$WORK/home/.state \
    XDG_RUNTIME_DIR=$WORK/run PIPEWIRE_RUNTIME_DIR=$WORK/run \
    PULSE_SERVER=unix:$WORK/run/pulse/native \
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent \
    DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
unset PIPEWIRE_REMOTE PULSE_RUNTIME_PATH
cat >"$HOME/.config/wireplumber/wireplumber.conf.d/test.conf" <<'X'
wireplumber.profiles = { main = {
  hardware.audio = disabled hardware.bluetooth = disabled hardware.video-capture = disabled
  support.dbus = disabled support.reserve-device = disabled support.logind = disabled
  support.portal-permissionstore = disabled
} }
X
sink_() {
    echo "{ factory = adapter args = { factory.name = support.null-audio-sink node.name = $1 node.description = $2" \
        "media.class = Audio/Sink audio.position = [ $3 ] monitor.channel-volumes = true priority.session = $4 } }"
}
{
    echo "context.objects = ["
    sink_ A Speakers "FL FR" 1000
    # as some headsets call themselves
    sink_ B '"  Head\n phones\r\n"' "FL FR" 900
    sink_ C Cinema "FL FR FC LFE RL RR" 800
    echo "]"
} >"$HOME/.config/pipewire/pipewire.conf.d/test.conf"

PW=
pw_start() {
    local i
    pipewire >>"$WORK/pw.log" 2>&1 3>&- & PW=$!
    for i in $(seq 40); do [ -S "$WORK/run/pipewire-0" ] && break; sleep 0.1; done
    wireplumber >>"$WORK/pw.log" 2>&1 3>&- & PW="$! $PW"
    pipewire-pulse >>"$WORK/pw.log" 2>&1 3>&- & PW="$! $PW"
    for i in $(seq 60); do
        pactl set-default-sink A 2>/dev/null && [ "$(pactl get-default-sink)" = A ] && return
        sleep 0.1
    done
    echo "Bail out! the sound server does not start"; cat "$WORK/pw.log"; exit 1
}
pw_stop() { kill $PW 2>/dev/null; wait $PW 2>/dev/null; rm -f "$WORK"/run/pipewire-0* "$WORK"/run/pulse/native; }

filters() { pactl list short sinks | awk '$2 == "lumen_eq"' | wc -l; }
filter_is() { [ "$(filters)" = "$1" ]; }
# play HZ LEVEL [left]: a tone, on both sides or one, until it is stopped
play() {
    stop
    python3 - "$1" "$2" "$WORK/tone.wav" "${3:-}" <<'X'
import math, struct, sys, wave
hz, level = float(sys.argv[1]), float(sys.argv[2])
with wave.open(sys.argv[3], "wb") as w:
    w.setparams((2, 2, 48000, 0, "NONE", ""))
    right = 0 if sys.argv[4] == "left" else 1
    one = b"".join(struct.pack("<hh", *[round(32767 * level * side * math.sin(2 * math.pi * hz * i / 48000))
                                        for side in (1, right)])
                   for i in range(4800))    # whole periods of multiples of 10 Hz
    w.writeframes(one * 600)
X
    pw-play "$WORK/tone.wav" >/dev/null 2>&1 3>&- & TONE=$!
    sleep 0.6
}
TONE=
stop() { [ -n "$TONE" ] && { kill "$TONE"; wait "$TONE"; } 2>/dev/null; TONE=; }
# level OUTPUT: the peak of what it plays, in thousandths. Linked by hand: what
# records an output's monitor is given the filter's, from before it
level() {
    local ear i
    rm -f "$WORK/heard.wav"
    pw-record -P '{ node.name = ear node.autoconnect = false }' --format=f32 --rate=48000 \
        --channels=2 "$WORK/heard.wav" >/dev/null 2>&1 3>&- & ear=$!
    for i in $(seq 40); do pw-link -i 2>/dev/null | grep -q '^ear:input_FR' && break; sleep 0.05; done
    pw-link "$1:monitor_FL" ear:input_FL 2>/dev/null
    pw-link "$1:monitor_FR" ear:input_FR 2>/dev/null
    sleep 0.4
    kill -INT "$ear"; wait "$ear" 2>/dev/null
    python3 - "$WORK/heard.wav" <<'X'
import array, sys
data = open(sys.argv[1], "rb").read()
data = data[data.find(b"data") + 8:]
a = array.array("f"); a.frombytes(data[:len(data) // 4 * 4])
print(round(1000 * max(map(abs, a[len(a) // 2:]), default=0)))
X
}
# near OUTPUT LEVEL: within 6 %
near() { local l; l=$(level "$1"); [ $((l * 100)) -ge $(($2 * 94)) ] && [ $((l * 100)) -le $(($2 * 106 + 100)) ]; }
