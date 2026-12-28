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

WORK=$(mktemp -d) || exit 1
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
run_test late
run_test pointer
if [ -x "$BUILD/pointer-x11" ] && [ -n "$X11" ]; then
    export DISPLAY="$X11"
    run_test backdrop-x11
    run_test pointer-x11
    run_test menu-x11
    unset DISPLAY
fi
# last, as it leaves other monitors than there were
run_test lock
stop_wm

# X11 windows whose first picture comes before wlroots knows them
if [ -x "$BUILD/shown-x11" ]; then
    start_wm 1 LD_PRELOAD="$BUILD/late-x11.so" \
        ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0"
    if [ -n "$X11" ]; then
        export DISPLAY="$X11"
        run_test shown-x11
        unset DISPLAY
    fi
    stop_wm
fi

start_wm 2
run_test popups monitor
stop_wm
start_wm 1
run_test activated
stop_wm

# keys that are held
CONFIG=$WORK/repeat.xml
sed 's|^ *<keyboard>|&\
        <keybind key="W-F7" repeat="yes"><action name="Execute"><command>sh -c "echo \&gt;\&gt;'"$WORK"'/again"</command></action></keybind>\
        <keybind key="W-F8"><action name="Execute"><command>sh -c "echo \&gt;\&gt;'"$WORK"'/once"</command></action></keybind>|' \
    "$ROOT/data/rc.xml" >"$CONFIG"
start_wm 1
run_test repeat "$WORK/again" "$WORK/once"
stop_wm
start_wm 1 LD_PRELOAD="$BUILD/fake-seat.so" \
    ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0"
run_test seat repeat "$WORK/again"
stop_wm
CONFIG=$ROOT/data/rc.xml

if [ -x "$BUILD/primary" ]; then
    start_wm 1
    if [ -n "$X11" ]; then
        export DISPLAY="$X11"
        run_test primary
        unset DISPLAY
    fi
    stop_wm
fi

# an Xwayland that says which process it is
real=${WLR_XWAYLAND:-$(command -v Xwayland)}
printf '#!/bin/sh\necho $$ >"%s"\nexec "%s" "$@"\n' \
    "$WORK/xwayland.pid" "$real" >"$WORK/Xwayland"
chmod 755 "$WORK/Xwayland"

# icons of one colour, found by their name and by their path
share=$WORK/share
mkdir -p "$share/applications" "$share/icons/hicolor/scalable/apps"
icon() {
    printf '<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64">
<rect width="64" height="64" fill="%s"/></svg>\n' "$1"
}
icon '#ff00ff' >"$share/icons/hicolor/scalable/apps/lumen-test.svg"
icon '#00ff00' >"$share/other.svg"
echo rubbish >"$share/broken.png"
mkdir "$share/pixmaps"
icon '#00ff00' >"$share/pixmaps/lumen-old.svg"
for entry in test=lumen-test "other=$share/other.svg" \
             "broken=$share/broken.png" pixmap=lumen-old named=lumen-test; do
    printf '[Desktop Entry]\nType=Application\nName=x\nExec=x\nIcon=%s\n' \
        "${entry#*=}" >"$share/applications/lumen-${entry%%=*}.desktop"
done
echo 'StartupWMClass=lumen main window' >>"$share/applications/lumen-named.desktop"
CONFIG=$WORK/icons.xml
sed '/<shelf>/,/<\/shelf>/s|<enabled>no<|<enabled>yes<|' \
    "$ROOT/data/rc.xml" >"$CONFIG"
for kind in icons icons-x11; do
    [ -x "$BUILD/$kind" ] || continue
    start_wm 1 XDG_DATA_HOME="$share" \
        DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent \
        DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent \
        ${real:+WLR_XWAYLAND="$WORK/Xwayland"}
    [ $kind = icons-x11 ] && export DISPLAY="$X11"
    run_test $kind "$WORK/xwayland.pid"
    unset DISPLAY
    stop_wm
done
CONFIG=$ROOT/data/rc.xml

# applications that start: a pin, and those that others say they started, on a
# session bus of their own
if command -v dbus-daemon >/dev/null; then
    dbus-daemon --session --nofork --nopidfile --print-address \
        >"$WORK/bus" 2>/dev/null &
    bus=$!
    i=0
    until [ -s "$WORK/bus" ] || [ $i -ge 50 ]; do sleep 0.1; i=$((i + 1)); done
    CONFIG=$WORK/starting.xml
    sed "/<shelf>/,/<\/shelf>/{
             s|<enabled>no<|<enabled>yes<|
             s|<launcher></launcher>|<launcher>sleep 1</launcher>|
             s|^ *<pins>|&<pin><name>Pin</name><icon>$share/other.svg</icon><command>echo x >>$WORK/pin; sleep 5</command><class>lumen-pin</class></pin>|
             s|</shelf>|<lan>no</lan><pinsFile></pinsFile></shelf>|
         }
         s|^ *<keyboard>|&\\
             <keybind key=\"W-F7\"><action name=\"Execute\"><command>sleep 60</command></action></keybind>|" \
        "$ROOT/data/rc.xml" >"$CONFIG"
    printf '[Desktop Entry]\nType=Application\nName=x\nExec=sleep 60\nIcon=lumen-test\n' \
        >"$share/applications/lumen-key.desktop"
    start_wm 1 XDG_DATA_HOME="$share" \
        DBUS_SESSION_BUS_ADDRESS="$(cat "$WORK/bus")" \
        DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
    DBUS_SESSION_BUS_ADDRESS=$(cat "$WORK/bus") \
        run_test starting "$share/applications" "$WORK/pin"
    stop_wm
    kill $bus
    wait $bus 2>/dev/null
    rm "$share/applications/lumen-key.desktop"
    CONFIG=$ROOT/data/rc.xml
fi

# windows and popups that come and go; only with OpenGL, and as the last rule
# for them says; in any encoding, and with the settings of a rule in any order
mkdir -p "$WORK/home/.config/picom"
printf '# atenuaci\363n\n' >"$WORK/home/.config/picom/picom.conf"
cat >>"$WORK/home/.config/picom/picom.conf" <<'EOF'
rules = (
  { match = "!focused && !override_redirect && (window_type = 'normal' || window_type = 'dialog') && !(class_g ^= 'vr')"; dim = 1e-1; },
  { match = "!override_redirect && (window_type = 'normal' || window_type = 'dialog') && !(class_g ^= 'vr')";
    animations = (
      { triggers = [ "open" ]; opacity = { duration = 0.2; start = 0; end = 1; }; },
      { triggers = [ "close" ]; dust = { duration = 1.6; start = 0; end = 1; }; }
    ); },
  { match = "window_type = 'popup_menu' || window_type = 'utility' || (override_redirect && window_type = 'normal')";
    animations = ( { triggers = [ "open", "show" ]; opacity = 0; },
                   { triggers = [ "close", "hide" ]; opacity = 0; } ); },
  { match = "class_g = 'Lumen-start'";
    animations = ( { triggers = [ "open", "show" ]; opacity = 0; },
                   { triggers = [ "close", "hide" ]; opacity = 0; } ); },
  { dim = 0.9; match = "class_g = \"mpv\" /* } */"; }
);
other = { dim = 0.9; };
EOF
start_wm 1
if [ "${WLR_RENDERER:-pixman}" = gles2 ]; then
    run_test fades
    stop_wm
    # rules of others, or none
    sed -i "s/window_type = 'normal'/window_type = 'splash'/g
            s/window_type = 'popup_menu'/fullscreen/; s/Lumen-start/other/
            s/^  { match = \"!focused/  # &/" "$WORK/home/.config/picom/picom.conf"
    start_wm 1
    run_test fades other
else
    run_test fades still
fi
stop_wm

# round corners, with the frame's line around them; without OpenGL, square
printf 'corner-radius = 20;\nshadow = false;\nrules = (\n  { match = "!focused && window_type = '"'normal'"'"; dim = 0.0; }\n);\n' \
    >"$WORK/home/.config/picom/picom.conf"
mkdir -p "$WORK/home/.themes/Line/openbox-3"
cat >"$WORK/home/.themes/Line/openbox-3/themerc" <<'EOF'
border.width: 6
padding.width: 4
window.handle.width: 0
window.client.padding.width: 0
window.*.title.bg: flat solid
window.*.title.bg.color: #303030
window.*.label.bg: parentrelative
window.*.title.separator.color: #303030
window.active.border.color: #00ff00
window.inactive.border.color: #008000
EOF
CONFIG=$WORK/line.xml
sed -e 's|<name>Clearlooks</name>|<name>Line</name>|' -e 's|<gap>8</gap>|<gap>0</gap>|' \
    -e 's|<keyboard>|&<keybind key="W-t"><action name="Maximize"><direction>vertical</direction></action></keybind>|' \
    "$ROOT/data/rc.xml" >"$CONFIG"
start_wm 1
if [ "${WLR_RENDERER:-pixman}" = gles2 ]; then
    run_test corners
else
    run_test corners square
fi
stop_wm
CONFIG=$ROOT/data/rc.xml
rm -r "$WORK/home/.config/picom/picom.conf" "$WORK/home/.themes"

# a glass theme's windows stay see-through, whatever draws them again; its
# title bar and dialogs are blue, to tell that the red behind shows through them
cp -R "$ROOT/tests/contract/themes" "$WORK/home/.themes"
printf 'window.*.title.bg: flat solid\nwindow.*.title.bg.color: #0000ff\nwindow.*.label.bg: parentrelative\nwindow.handle.width: 6\nwindow.*.handle.bg: flat solid\nwindow.*.handle.bg.color: #0000ff\nwindow.*.grip.bg: flat solid\nwindow.*.grip.bg.color: #0000ff\nosd.bg: flat solid\nosd.bg.color: #0000ff\n' \
    >>"$WORK/home/.themes/ContractGlass/openbox-3/themerc"
mkdir -p "$WORK/home/.config/picom"
printf 'blur-method = "none";\n' >"$WORK/home/.config/picom/picom.conf"
CONFIG=$WORK/glass.xml
sed -f "$ROOT/tests/contract/configs/glass.sed" "$ROOT/data/rc.xml" |
    sed 's|^ *<keyboard>|&<keybind key="W-F12"><action name="ShowMenu">\
        <menu>none-such</menu></action></keybind>|' |
    sed '/<shelf>/,/<\/shelf>/{
             s|<textOutline>no<|<textOutline>yes<|
             s|<textOutlineColor>#000000<|<textOutlineColor>#00ff00<|
             s|<textOutlineWidth>1<|<textOutlineWidth>2<|
             s|<textOutlineStrength>90<|<textOutlineStrength>100<|
         }' >"$CONFIG"
start_wm 1
run_test glass "$WORK/home/.themes/ContractGlass/openbox-3/themerc"
stop_wm
# and with blur, which only OpenGL draws: what is behind them is blurred
if [ "${WLR_RENDERER:-pixman}" = gles2 ]; then
    printf 'blur-method = "dual_kawase";\nshadow = false;\nrules = (\n  { match = "window_type = '"'normal'"'"; animations = (\n    { triggers = [ "close" ]; dust = { duration = 1.6; start = 0; end = 1; }; } ); }\n);\n' \
        >"$WORK/home/.config/picom/picom.conf"
    sed -i 's|^<applications>|&<application title="csd"><decor>no</decor></application>|' "$CONFIG"
    start_wm 1
    run_test glass blur
    stop_wm
else
    echo "# glass blur # SKIP without OpenGL nothing is blurred"
fi
# an opaque theme with round corners: it does not repaint for ever
CONFIG=$ROOT/data/rc.xml
printf 'corner-radius = 20;\nshadow = false;\n' >"$WORK/home/.config/picom/picom.conf"
if [ "${WLR_RENDERER:-pixman}" = gles2 ]; then
    start_wm 1 LD_PRELOAD="$BUILD/opacities.so" \
        ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0"
    run_test glass idle "$WORK/wm.log"
    stop_wm
else
    echo "# glass idle # SKIP without OpenGL nothing is rounded"
fi
rm -r "$WORK/home/.config/picom/picom.conf" "$WORK/home/.themes"

# the shelf hears the pointer, solid and translucent
for opacity in 100 65; do
    CONFIG=$WORK/shelf.xml
    sed "/<shelf>/,/<\/shelf>/{
             s|<enabled>no<|<enabled>yes<|
             s|<opacity>[0-9]*<|<opacity>$opacity<|
         }" "$ROOT/data/rc.xml" >"$CONFIG"
    start_wm 1 DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent \
        DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
    run_test shelf
    stop_wm
done
CONFIG=$ROOT/data/rc.xml

# whether somebody is there, and monitors that sleep; not as those of the lock
# test, which are remembered
rm -f "$STATE/lumen/outputs"
start_wm 2
run_test idle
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

    # what X11 windows ask for, a popup that types with nothing focused, and
    # a key tapped alone
    sed 's|^ *<keyboard>|&<tap key="Super_L">C-A-F9</tap>\
        <keybind key="C-A-F9"><action name="Execute"><command>touch '"$WORK"'/tapped</command></action></keybind>\
        <keybind key="W-F9"><action name="Execute"><command>touch '"$WORK"'/chord</command></action></keybind>|' \
        "$ROOT/data/rc.xml" >"$CONFIG"
    start_wm 1
    if [ -n "$X11" ]; then
        export DISPLAY="$X11"
        run_test asks-x11 "$WORK/tapped" "$WORK/chord"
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

# the login screen's picture stays until every monitor has its wallpaper, each
# with the one of its shape; the monitors are those of "outputs setup"
printf %s 'iVBORw0KGgoAAAANSUhEUgAAAEAAAAAkCAIAAAC2bqvFAAAAN0lEQVR42u3PMQkAAAwDsPo33WnoOQjEQNL0tQgICAgICAgICAgICAgICAgICAgICAgICAgIbA4Zpu8AphfKLgAAAABJRU5ErkJggg==' |
    base64 -d >"$WORK/wide.png"
printf %s 'iVBORw0KGgoAAAANSUhEUgAAACQAAABACAIAAAD9B0KDAAAAM0lEQVR42u3NMQ0AAAjAsPk3DS4IR5P+remOTCaTyWQymUwmk8lkMplMJpPJZDKZTPY7W6PU93mxBQeqAAAAAElFTkSuQmCC' |
    base64 -d >"$WORK/tall.png"
login=$WORK/wide.png:$WORK/none.png:$WORK/tall.png
start_wm 3 LUMEN_LOGIN_PICTURE="$login"
run_test welcome wallpaper
stop_wm
start_wm 1 LUMEN_LOGIN_PICTURE="$login" LD_PRELOAD="$BUILD/opacities.so" \
    ASAN_OPTIONS="${ASAN_OPTIONS:-}:verify_asan_link_order=0"
run_test welcome quiet
steps=$(grep '^opacity' "$WORK/wm.log" | sort -u | wc -l)
check "it goes step by step by itself ($steps)" test "$steps" -ge 5
stop_wm
start_wm 3 LUMEN_LOGIN_PICTURE="$login"
run_test welcome alone
stop_wm
start_wm 3 LUMEN_LOGIN_PICTURE="$login"
run_test welcome lock
stop_wm
# it ends while the picture shows
start_wm 3 LUMEN_LOGIN_PICTURE="$login"
# the socket is there a moment before it listens to signals
sleep 1.5
stop_wm
start_wm 3 LUMEN_LOGIN_PICTURE="$WORK/none.png:$ROOT/meson.build:"
run_test welcome none
stop_wm

# a session that starts locked
mkdir "$WORK/locker"
start_wm 3 LUMEN_LOGIN_PICTURE="$login" \
    LUMEN_START_LOCKED="'$BUILD/locker' '$WORK/locker'"
run_test welcome locked "$WORK/locker"
stop_wm
# unlocked long after it started, it doesn't wait for wallpapers that aren't there
rm -f "$WORK/locker"/*
start_wm 3 LUMEN_LOGIN_PICTURE="$login" \
    LUMEN_START_LOCKED="'$BUILD/locker' '$WORK/locker'"
run_test welcome bare "$WORK/locker"
stop_wm
# restarting is no way around it
rm -f "$WORK/locker"/*
start_wm 3 LUMEN_START_LOCKED="'$BUILD/locker' '$WORK/locker'"
i=0
until [ -s "$WORK/locker/ran" ] || [ $i -ge 50 ]; do sleep 0.1; i=$((i + 1)); done
sleep 1
kill -USR1 $wm
sleep 1
run_test welcome covered
check "one that restarts while it is locked keeps its locker" \
    test "$(grep -c . "$WORK/locker/ran")" = 1
env=/proc/$(tail -1 "$WORK/locker/ran")/environ
check "which runs" grep -qz '^WAYLAND_DISPLAY=' "$env"
check "and isn't told to lock too" ! grep -qz '^LUMEN_START_LOCKED=' "$env"
check "nor how NVIDIA's driver is to wait" ! grep -qz '^__GL_YIELD=' "$env"
stop_wm
# unless that was set for the whole session
rm -f "$WORK/locker"/*
start_wm 1 __GL_YIELD=NOTHING LUMEN_START_LOCKED="'$BUILD/locker' '$WORK/locker'"
i=0
until [ -s "$WORK/locker/ran" ] || [ $i -ge 50 ]; do sleep 0.1; i=$((i + 1)); done
env=/proc/$(tail -1 "$WORK/locker/ran")/environ
check "but one set outside stays" grep -qz '^__GL_YIELD=NOTHING$' "$env"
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
fake_seat 2
run_test idle seat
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
# never uncovered for want of a locker; it ends, and another login screen may come
for locker in false /none/such; do
    start_wm 1 LUMEN_START_LOCKED=$locker
    must_fail "nothing can unlock it" "Nothing can unlock the session"
done
fake_seat 1 FAKE_SEAT=broken
must_fail "the backend does not start" "could not start its backend"
exit $status
