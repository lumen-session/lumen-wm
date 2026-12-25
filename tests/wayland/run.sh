#!/bin/sh
# Tests of the compositor alone: starts Lumen on headless wlroots outputs
# and runs the clients of tests/wayland. Skips where Lumen was built without
# the Wayland backend.
#
#   tests/wayland/run.sh [PREFIX]
#
# BUILD is the build directory (default: build).
set -u
PREFIX=${1:-/usr/local}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BUILD=${BUILD:-$ROOT/build}
if [ ! -x "$BUILD/security-context" ]; then
    echo "1..0 # SKIP built without the Wayland backend"
    exit 0
fi

WORK=$(mktemp -d)
wm=
trap 'kill $wm 2>/dev/null; wait $wm 2>/dev/null; rm -rf "$WORK"' EXIT

# a runtime directory of its own, so the socket is the only one there
export XDG_RUNTIME_DIR=$WORK/run
mkdir -m 700 "$XDG_RUNTIME_DIR" "$WORK/home"
unset DISPLAY WAYLAND_DISPLAY
STATE=$WORK/home/.local/state
CONFIG=$ROOT/data/rc.xml
LOG=$WORK/home/.cache/openbox/openbox.log
# not the one of the machine
export XKB_DEFAULT_LAYOUT=us

status=0

# start_wm OUTPUTS [VAR=VALUE...]: Lumen on that many outputs
start_wm() {
    outputs=$1
    shift
    rm -f "$XDG_RUNTIME_DIR"/wayland-*
    env HOME="$WORK/home" XDG_CONFIG_HOME="$WORK/home/.config" \
        XDG_STATE_HOME="$STATE" XDG_CACHE_HOME="$WORK/home/.cache" \
        XDG_DATA_DIRS="$PREFIX/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
        LUMEN_BACKEND=wayland LUMEN_TEST_PROTOCOL=1 \
        WLR_BACKENDS=headless WLR_RENDERER="${WLR_RENDERER:-pixman}" \
        WLR_HEADLESS_OUTPUTS="$outputs" XWAYLAND_NO_GLAMOR=1 "$@" \
        "$PREFIX/bin/lumen-wm" --sm-disable \
        --config-file "$CONFIG" >"$WORK/wm.log" 2>&1 &
    wm=$!
    export LUMEN_PID=$wm
    i=0
    until ls "$XDG_RUNTIME_DIR" 2>/dev/null | grep -q '^wayland-[0-9]*$' ||
          [ $i -ge 50 ]; do
        sleep 0.1; i=$((i + 1))
    done
    WAYLAND_DISPLAY=$(ls "$XDG_RUNTIME_DIR" | grep -m1 '^wayland-[0-9]*$')
    export WAYLAND_DISPLAY
    # Lumen's own Xwayland, never the display the tests were started from
    X11=$(sed -n 's/.*X11 clients on DISPLAY=\(:[0-9]*\).*/\1/p' \
          "$WORK/wm.log")
}

# run_test NAME [ARG...]
run_test() {
    echo "# $*"
    t=$BUILD/$1
    shift
    timeout 30 "$t" "$@"
    s=$?
    [ $s -gt $status ] && status=$s
    [ $s -eq 0 ] || bad=1
}

# check WHAT COMMAND...: whether the command succeeds, or fails for "! COMMAND"
check() {
    what=$1
    shift
    not=no
    [ "$1" = ! ] && not=yes && shift
    if "$@" >/dev/null 2>&1; then failed=no; else failed=yes; fi
    if [ $failed = $not ]; then
        echo "# ok: $what"
    else
        echo "# FAILED: $what"
        status=1
        bad=1
    fi
}

stop_wm() {
    # it may have been told already
    kill $wm 2>/dev/null
    wait $wm
    s=$?
    wm=
    if [ $s -eq 0 ]; then
        echo "# Lumen exits cleanly"
    else
        echo "# FAILED: Lumen exited with status $s"
        status=1
        bad=1
    fi
    if [ $bad -ne 0 ]; then
        echo "# window manager log:"
        sed 's/^/#   /' "$WORK/wm.log"
    fi
    bad=0
}
bad=0

start_wm 1
run_test security-context
run_test popups
run_test pointer
if [ -x "$BUILD/pointer-x11" ] && [ -n "$X11" ]; then
    export DISPLAY="$X11"
    run_test pointer-x11
    unset DISPLAY
fi
# last, as it leaves other monitors than there were
run_test lock
stop_wm

# clients that go away
start_wm 1
run_test teardown
stop_wm
CONFIG=$WORK/kill.xml
sed 's|<keybind key="A-Escape">|&<action name="Kill"/>|' \
    "$ROOT/data/rc.xml" >"$CONFIG"
start_wm 1 LD_PRELOAD="$BUILD/no-pid.so" \
    ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0"
run_test teardown kill
stop_wm
CONFIG=$ROOT/data/rc.xml

# what it has to live through; its log, and what does not touch it
start_wm 1
check "wlroots' own messages stay out of the log" ! grep -q '^wlroots-Debug' "$LOG"
inode=$(ls -i "$LOG")
for arg in --version --help --reconfigure --none-such; do
    env HOME="$WORK/home" XDG_CACHE_HOME="$WORK/home/.cache" \
        LUMEN_BACKEND=wayland "$PREFIX/bin/lumen-wm" $arg >/dev/null 2>&1
    check "$arg leaves the log of the Lumen that runs" \
        test "$(ls -i "$LOG")" = "$inode"
done
kill -PIPE $wm
sleep 0.3
check "SIGPIPE does not end it" kill -0 $wm
run_test survive hung
stop_wm
cp "$LOG" "$WORK/last.log"
start_wm 1 LUMEN_WLR_DEBUG=1
check "the last Lumen's log is kept" cmp "$WORK/last.log" "$LOG.old"
check "with LUMEN_WLR_DEBUG they are in it" grep -q '^wlroots-Debug' "$LOG"
run_test survive held
stop_wm

# services learn where Lumen is from the autostart, never in a session of
# another
mkdir "$WORK/bin"
printf '#!/bin/sh\necho "$@" >>"$HOME/told"\n' \
    >"$WORK/bin/dbus-update-activation-environment"
for tool in hsetroot esetroot xsetroot; do
    printf '#!/bin/sh\n' >"$WORK/bin/$tool"
done
chmod 755 "$WORK/bin"/*
sed '/^[^#]*openbox-xdg-autostart/d' "$PREFIX/libexec/openbox-autostart" \
    >"$WORK/autostart"
for backend in x11 wayland; do
    rm -f "$WORK/home/told"
    env HOME="$WORK/home" XDG_CONFIG_HOME="$WORK/home/.config" \
        PATH="$WORK/bin:$PATH" LUMEN_BACKEND=$backend \
        WAYLAND_DISPLAY=wayland-none sh "$WORK/autostart"
    if [ $backend = wayland ]; then
        check "services are told WAYLAND_DISPLAY" \
            grep -q -- '--systemd.* WAYLAND_DISPLAY' "$WORK/home/told"
    else
        check "but nothing on X11" ! test -e "$WORK/home/told"
    fi
done
bad=0

# Xwayland that doesn't start, that is still starting as Lumen exits, and one
# that dies
if [ -x "$BUILD/x11-death" ]; then
    for how in dies slow; do
        echo "# Xwayland: $how"
        # what is freed is filled, so that using it shows
        start_wm 1 WLR_XWAYLAND="$BUILD/fake-xwayland" FAKE_XWAYLAND=$how \
            MALLOC_PERTURB_=221 ASAN_OPTIONS="${ASAN_OPTIONS:-}:\
max_free_fill_size=65536:free_fill_byte=221"
        if [ -n "$X11" ]; then
            export DISPLAY="$X11"
            run_test survive xwayland
            unset DISPLAY
        fi
        stop_wm
    done
    real=${WLR_XWAYLAND:-$(command -v Xwayland)}
    printf '#!/bin/sh\necho $$ >"%s"\nexec "%s" "$@"\n' \
        "$WORK/xwayland.pid" "$real" >"$WORK/Xwayland"
    chmod 755 "$WORK/Xwayland"
    start_wm 1 WLR_XWAYLAND="$WORK/Xwayland" LD_PRELOAD="$BUILD/closes.so" \
        ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0"
    if [ -n "$real" ] && [ -n "$X11" ]; then
        export DISPLAY="$X11"
        run_test x11-death redirect
        unset DISPLAY
        kill -9 "$(cat "$WORK/xwayland.pid")"
        sleep 0.5
        check "it lives on without Xwayland" kill -0 $wm
        check "no descriptor is closed twice" \
            ! grep -q 'closed twice' "$WORK/wm.log"
    fi
    stop_wm
fi

# X11 windows that die: what wlroots says of them is logged, not shown
if [ -x "$BUILD/x11-death" ]; then
    CONFIG=$WORK/rc.xml
    sed 's|^ *<keyboard>|&<keybind key="W-F12"><action name="ShowMenu">\
        <menu>none-such</menu></action></keybind>|' \
        "$ROOT/data/rc.xml" >"$CONFIG"
    start_wm 1
    if [ -n "$X11" ]; then
        export DISPLAY="$X11"
        run_test x11-death
        for log in "$WORK/wm.log" "$LOG"; do
            if grep -q 'xcb error' "$log"; then
                echo "# $(basename "$log") has wlroots' errors"
            else
                echo "# FAILED: $(basename "$log") lacks wlroots' errors"
                status=1
                bad=1
            fi
        done
        run_test x11-death dialog
        unset DISPLAY
    fi
    stop_wm
    CONFIG=$ROOT/data/rc.xml
fi

# monitors: a layout is set up, and found again by the next Lumen
saved=$STATE/lumen/outputs
rm -f "$saved"
start_wm 3
run_test outputs setup
stop_wm
cp "$saved" "$WORK/good" || status=1
start_wm 3
run_test outputs restored
if command -v wlr-randr >/dev/null; then
    echo "# wlr-randr"
    wlr-randr >"$WORK/randr"
    if [ "$(grep -c 'Transform: \(90\|normal\|270\)$' "$WORK/randr")" = 3 ] &&
       [ "$(sed -n 's/^ *Position: //p' "$WORK/randr" | sort -n |
            tr '\n' ' ')" = "0,0 900,0 4340,0 " ]; then
        echo "ok 1 - wlr-randr tells the same"
    else
        echo "not ok 1 - wlr-randr tells the same"
        sed 's/^/#   /' "$WORK/randr"
        status=1
    fi
    echo "1..1"
fi
stop_wm

# what it cannot use: rubbish, every monitor off, values out of this world
for change in rubbish 's/enabled=true/enabled=false/' \
              's/scale=.*/scale=nan/' 's/scale=.*/scale=0/' \
              's/mode=.*/mode=999999x999999@60000/' 's/mode=.*/mode=/' \
              's/position=.*/position=2147483647,-2147483648/' \
              's/transform=.*/transform=99/'; do
    echo "# remembered: $change"
    if [ "$change" = rubbish ]; then
        head -c 4096 /dev/urandom >"$saved"
    else
        sed "$change" "$WORK/good" >"$saved"
        if cmp -s "$saved" "$WORK/good"; then
            echo "Bail out! $change changes nothing in it"
            exit 2
        fi
    fi
    start_wm 3
    run_test outputs defaults
    stop_wm
done

# the same of a monitor that is off: only that one starts anew
for change in 's/^2-scale=.*/2-scale=nan/' 's/^2-scale=.*/2-scale=0/' \
              's/^2-mode=.*/2-mode=0x0@0/' \
              's/^2-transform=.*/2-transform=99/'; do
    echo "# remembered of a monitor that is off: $change"
    sed "s/^2-enabled=true/2-enabled=false/; $change" "$WORK/good" >"$saved"
    start_wm 3
    run_test outputs repaired
    stop_wm
done

rm -f "$saved"
start_wm 3 LD_PRELOAD="$BUILD/fake-monitors.so" \
    ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0"
run_test outputs hotplug
stop_wm

# a real seat: other consoles, and what it does when it loses the screen
fake_seat() {
    n=$1
    shift
    start_wm "$n" LD_PRELOAD="$BUILD/fake-seat.so" \
        ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0" "$@"
}
for layout in us es; do
    fake_seat 1 XKB_DEFAULT_LAYOUT=$layout
    run_test seat $layout
    stop_wm
done
# the layout of the machine, as X has it
printf '# KEYBOARD\nXKBMODEL="pc105"\nXKBLAYOUT="es"\nXKBVARIANT=""\n' \
    >"$WORK/keyboard"
unset XKB_DEFAULT_LAYOUT
fake_seat 1 LUMEN_KEYBOARD_FILE="$WORK/keyboard"
run_test seat es
stop_wm
printf 'XKBLAYOUT="none-such"\n' >"$WORK/keyboard"
fake_seat 1 LUMEN_KEYBOARD_FILE="$WORK/keyboard"
run_test seat us
stop_wm
export XKB_DEFAULT_LAYOUT=us
fake_seat 1 FAKE_SEAT=refuse
run_test seat refuse
stop_wm
fake_seat 1 FAKE_SEAT=nested
run_test seat nested
stop_wm
fake_seat 1
run_test seat held
stop_wm

# must_fail WHAT WHY: Lumen exits by itself, soon, with an error of its own,
# and WHY is in its log
must_fail() {
    i=0
    while kill -0 $wm 2>/dev/null && [ $i -lt 50 ]; do
        sleep 0.1; i=$((i + 1))
    done
    if [ $i -ge 50 ]; then
        kill -9 $wm
        wait $wm 2>/dev/null
        s="none: it stays"
    else
        wait $wm
        s=$?
    fi
    wm=
    # a crash found by a sanitizer is a 1 too
    if [ "$s" = 1 ] && ! grep -q Sanitizer "$WORK/wm.log"; then
        echo "ok 1 - Lumen exits with an error: $1"
    else
        echo "not ok 1 - Lumen exits with an error: $1 (status $s)"
        sed 's/^/#   /' "$WORK/wm.log"
        status=1
    fi
    if grep -q "$2" "$LOG"; then
        echo "ok 2 - and its log says why"
    else
        echo "not ok 2 - and its log says why"
        status=1
    fi
    if grep -q 'DISPLAY env\|entorno DISPLAY' "$LOG"; then
        echo "not ok 3 - and does not blame DISPLAY"
        status=1
    else
        echo "ok 3 - and does not blame DISPLAY"
    fi
    echo "1..3"
    bad=0
}
for what in backend screens session renderer; do
    fake_seat 1
    run_test seat lose $what
    must_fail "the $what is gone" "wlroots lost its"
done
fake_seat 1 FAKE_SEAT=broken
must_fail "the backend does not start" "could not start its backend"
exit $status
