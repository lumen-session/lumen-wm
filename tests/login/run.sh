#!/bin/sh
# lumen-swaylock and lumen-login, with a swaylock that only says how it was
# called: the look comes from the settings, and nothing wrong with them keeps
# the screen from being locked.
#
#   tests/login/run.sh PREFIX
set -u
PREFIX=${1:?usage: tests/login/run.sh PREFIX}
LOCK=$PREFIX/bin/lumen-swaylock
if [ ! -x "$LOCK" ]; then
    echo "1..0 # SKIP built without the Wayland backend"
    exit 0
fi
WORK=$(mktemp -d) || exit 1
trap 'rm -rf "$WORK"' EXIT
export HOME=$WORK/home
unset XDG_CONFIG_HOME XDG_STATE_HOME XDG_CACHE_HOME XDG_CONFIG_DIRS
C=$HOME/.config/lumen
mkdir -p "$C" "$HOME/.local/state/lumen" "$HOME/.themes/T/openbox-3" "$WORK/bin" "$WORK/shim"
printf '#!/bin/sh\nfor a; do echo "$a"; done >"%s/args"\n' "$WORK" >"$WORK/bin/swaylock"
chmod 755 "$WORK/bin/swaylock"
PATH=$WORK/bin:$PATH
n=0 bad=0
ok() { # STATUS WHAT
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"; else echo "not ok $n - $2"; bad=1; fi
}
lock() { rm -f "$WORK/args"; "$LOCK" "$@" 2>"$WORK/err"; [ -e "$WORK/args" ]; }
# the word after an option
after() { sed -n "/^$1\$/{n;p;q}" "$WORK/args"; }

lock -c 123456; ok $? "without any settings it locks"
[ "$(head -2 "$WORK/args" | tr '\n' ' ')" = "-c 123456 " ]; ok $? "with the options it was given"

# two monitors, one on its side, with a wallpaper each
png='iVBORw0KGgoAAAANSUhEUgAAAEAAAAAkCAIAAAC2bqvFAAAAN0lEQVR42u3PMQkAAAwDsPo33WnoOQjEQNL0tQgICAgICAgICAgICAgICAgICAgICAgICAgIbA4Zpu8AphfKLgAAAABJRU5ErkJggg=='
echo "$png" | base64 -d >"$WORK/a:b.png"
cat >"$HOME/.themes/T/openbox-3/themerc" <<'EOF'
menu.items.bg.color: #102030
menu.items.text.color: #aabbcc
menu.items.active.bg.color: #ff0088
EOF
rc() { cat >"$C/rc.xml"; }
good_rc() { rc <<'EOF'
<openbox_config xmlns="http://openbox.org/3.4/rc"><theme><name>T</name>
<font place="ActiveWindow"><name>No</name></font><font place="MenuItem"><name>My Font</name></font>
</theme></openbox_config>
EOF
}
good_rc
cat >"$C/wallpaper-wayland.json" <<EOF
{"A/B/1": {"name": "DP-1", "picture": "$WORK/a:b.png", "fit": 5},
 "A/B/2": {"name": "DP-2", "picture": "$WORK/a:b.png", "fit": 3},
 "A/B/3": {"name": "DP-3", "picture": "$WORK/gone.png", "fit": 5}}
EOF
cat >"$HOME/.local/state/lumen/outputs" <<'EOF'
[monitors-x]
0-monitor=A/B/1
0-mode=640x360@60000
0-transform=0
0-scale=1
1-monitor=A/B/2
1-mode=640x360@60000
1-transform=1
1-scale=2
EOF
lock; ok $? "with settings it locks"
[ "$(after --font)" = "My Font" ]; ok $? "in the font of the menus"
[ "$(grep -c '^--image$' "$WORK/args")" = 2 ]; ok $? "with the wallpapers there are"
if python3 -I -c 'import sys; sys.path[:0] = [sys.argv[1], "/usr/share/lumen-wm"]; import lumen_theme' \
    "$PREFIX/share/lumen-wm" 2>/dev/null; then
    [ "$(after --color) $(after --key-hl-color)" = "102030 ff0088" ]; ok $? "in the colours of the theme"
fi
picture() { sed -n "s/^$1://p" "$WORK/args"; }
size() { od -An -tu1 -j16 -N8 "$1" | awk '{print $3 * 256 + $4 "x" $7 * 256 + $8}'; }
[ "$(size "$(picture DP-1)") $(size "$(picture DP-2)")" = "640x360 180x320" ]; ok $? "each of its monitor's size"
before=$(picture DP-1)
[ "$("$LOCK" --pictures)" = "DP-1=$(picture DP-1):DP-2=$(picture DP-2)" ]; ok $? "the same as for the start"

sed 's/102030/203040/' "$HOME/.themes/T/openbox-3/themerc" >"$WORK/t" && cp "$WORK/t" "$HOME/.themes/T/openbox-3/themerc"
touch -d '2001-01-01' "$WORK/a:b.png"
lock; [ "$(picture DP-1)" != "$before" ] && [ ! -e "$before" ]; ok $? "a new wallpaper has a new picture, and the old one goes"

# the one with Lumen's look
mkdir "$WORK/run" "$WORK/ours"
cat >"$WORK/ours/swaylock" <<EOF
#!/bin/sh
[ "\$1" = --version ] && exit \$(cat "$WORK/ours/broken" 2>/dev/null || echo 0)
echo ours >"$WORK/args"
[ -e "$WORK/ours/dies" ] || rm -f "\$LUMEN_LOCK_TRY"
EOF
chmod 755 "$WORK/ours/swaylock"
ours() { XDG_RUNTIME_DIR=$WORK/run LUMEN_LOCKSCREEN=$WORK/ours/swaylock lock; }
ours; ours; [ "$(cat "$WORK/args")" = ours ]; ok $? "the one with Lumen's look comes first"
touch "$WORK/ours/dies"; ours; ours; [ "$(head -1 "$WORK/args")" = --color ]; ok $? "the other one, after it died"
ours; [ "$(cat "$WORK/args")" = ours ]; ok $? "and then it has another try"
rm "$WORK/ours/dies" "$WORK/run/lumen-lock-try"
echo 1 >"$WORK/ours/broken"; ours; [ "$(head -1 "$WORK/args")" = --color ]; ok $? "or if it doesn't start"

# called swaylock, it finds the other one and not itself
ln -s "$LOCK" "$WORK/shim/swaylock"
rm -f "$WORK/args"; PATH=$WORK/shim:$PATH timeout 10 swaylock; [ -s "$WORK/args" ]; ok $? "it can have swaylock's name"
PATH=$WORK/shim:/none "$PREFIX/bin/lumen-swaylock" 2>/dev/null; [ $? = 1 ]; ok $? "without a swaylock it fails"

mkdir -p "$HOME/.config/swaylock"; touch "$HOME/.config/swaylock/config"
lock; ok $? "with a configuration of swaylock's it locks"
[ ! -s "$WORK/args" ]; ok $? "and leaves the look to that"
lock --config /dev/null; [ -n "$(after --font)" ]; ok $? "but not to another that it is told"
rm -r "$HOME/.config/swaylock"

for what in '{' '[]' '{"A": 1, "B": {"name": 3, "picture": [], "fit": {}}}' '{"A": {"name": "DP-1", "picture": "/etc/passwd"}}' \
            '{"A": {"name": "DP-1:/x", "picture": "/etc/passwd"}}'; do
    echo "$what" >"$C/wallpaper-wayland.json"
    lock; ok $? "it locks with a wallpaper that is $what"
done
head -c 3000 /dev/urandom >"$C/rc.xml"; cp "$C/rc.xml" "$C/settings.json"
cp "$C/rc.xml" "$C/wallpaper-wayland.json"; cp "$C/rc.xml" "$HOME/.local/state/lumen/outputs"
lock; ok $? "it locks with rubbish for settings"
rm -rf "$HOME/.cache"; touch "$HOME/.cache"; good_rc
echo "{\"A/B/1\": {\"name\": \"DP-1\", \"picture\": \"$WORK/a:b.png\"}}" >"$C/wallpaper-wayland.json"
lock; ok $? "it locks where no picture can be kept"
rm "$HOME/.cache"
mkfifo "$WORK/fifo"
echo "{\"A/B/1\": {\"name\": \"DP-1\", \"picture\": \"$WORK/fifo\"}}" >"$C/wallpaper-wayland.json"
s=$(date +%s); lock; r=$?; [ $r = 0 ] && [ $(($(date +%s) - s)) -le 4 ]; ok $? "it doesn't wait for a picture that takes forever"

echo "<" >"$C/rc.xml"
rm -f "$WORK/args"; "$LOCK" 2>/dev/full; [ -e "$WORK/args" ]; ok $? "it locks when it can't say what is wrong"
good_rc
s=$(date +%s); LUMEN_LOCKER=$LOCK timeout 20 "$PREFIX/bin/lumen-login" true x; r=$?
[ $r = 0 ] && [ $(($(date +%s) - s)) -le 14 ]; ok $? "nor does the session"

# what starts the session
printf '#!/bin/sh\n[ "${1:-}" = --pictures ] && echo DP-1=/p.png\n' >"$WORK/bin/locker"; chmod 755 "$WORK/bin/locker"
LUMEN_LOCKER=$WORK/bin/locker timeout 20 "$PREFIX/bin/lumen-login" sh -c \
    'echo "$LUMEN_BACKEND $LUMEN_START_LOCKED $LUMEN_LOGIN_PICTURE $1"' x y >"$WORK/out"
[ "$(cat "$WORK/out")" = "wayland $WORK/bin/locker --config /dev/null DP-1=/p.png y" ]; ok $? "a session starts locked, with its picture"
printf '#!/bin/sh\necho "through $LUMEN_START_LOCKED $1"\n' >"$WORK/bin/xsession"; chmod 755 "$WORK/bin/xsession"
LUMEN_LOCKER=$WORK/bin/locker LUMEN_XSESSION=$WORK/bin/xsession timeout 20 "$PREFIX/bin/lumen-login" /session >"$WORK/out"
[ "$(cat "$WORK/out")" = "through $WORK/bin/locker --config /dev/null /session" ]; ok $? "through Xsession, where there is one"
echo "1..$n"
exit $bad
