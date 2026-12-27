#!/bin/bash
# Test <popupEffects> on X11: a compositor gives the menus and the shelf's
# cards their blur and shadow through a window right below each. Runs Lumen on
# Xvfb with a compositor, and then without it.
#
#   tests/shelf/popup-glass.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local); COMPOSITOR names
# another picom, OPTS its options, and KEEP a directory for the pictures. Needs
# Xvfb, picom, hsetroot, xdotool, xprop, xwininfo and ImageMagick.
set -u
# not the computer's own Bluetooth
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
PREFIX=${1:-/usr/local}
LUMEN=${LUMEN:-$PREFIX/bin/lumen-wm}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DISPLAY=${DISP:-:93}
WORK=$(mktemp -d) || exit 1
trap 'kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home"
export HOME=$WORK/home XDG_CONFIG_HOME=$WORK/home/.config
export XDG_RUNTIME_DIR=$WORK LUMEN_BACKEND=x11
unset WAYLAND_DISPLAY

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
shot() {
    sleep 0.4
    import -window root "$WORK/$1.png"
    [ -n "${KEEP:-}" ] && cp "$WORK/$1.png" "$KEEP/"
}
# one channel of a pixel of a picture, 0 to 255
px() { convert "$WORK/$1.png" -format "%[fx:int(255*p{$2,$3}.$4+.5)]" info:; }
# the windows that show, the top one first: "id width height x y name"
windows() {
    xwininfo -root -children | sed -n 's/^ *\(0x[0-9a-f]*\) .*: (\(.*\)) *\([0-9]*\)x\([0-9]*\)+[-0-9]*+[-0-9]*  +\([-0-9]*\)+\([-0-9]*\)$/\1 \3 \4 \5 \6 \2/p' |
        while read -r id rest; do
            xwininfo -id "$id" 2>/dev/null | grep -q IsViewable && echo "$id $rest"
        done
}
glass() { windows | grep '"lumen-popup" "lumen-backdrop"'; }
glasses() { [ "$(glass | wc -l)" = "$1" ]; }
# every one of them is right below a window 24 wider on each side
under() {
    windows | awk '
        /"lumen-popup"/ { n++
            if (w == $2 + 48 && h == $3 + 48 && x == $4 - 24 && y == $5 - 24)
                good++ }
        { w = $2; h = $3; x = $4; y = $5 }
        END { exit !(n && good == n) }'
}
at() { xdotool mousemove "$1" "$2"; }
esc() { xdotool key Escape; }
config() {
    sed "0,/<enabled>no</s//<enabled>yes</
         s|<material>theme<|<material>dark<|
         s|<opacity>100<|<opacity>50<|
         s|<popupEffects>yes<|<popupEffects>$1<|
         s|<!-- <menuRadius>12</menuRadius> -->|<menuRadius>$2</menuRadius>|
         s|<file>menu.xml</file>|<file>$WORK/menu.xml</file>|
         s|</shelf>|<lan>no</lan><battery>no</battery><tray>no</tray><weather><command>cat $WORK/weather</command><interval>1</interval></weather></shelf>|" \
        "$ROOT/data/rc.xml" >"$WORK/rc.xml"
}
item() { echo "<item label=\"$1\"><action name=\"Execute\"><command>true</command></action></item>"; }
cat >"$WORK/menu.xml" <<EOF
<?xml version="1.0"?>
<openbox_menu xmlns="http://openbox.org/3.4/menu">
<menu id="more" label="More">$(for i in 1 2 3 4 5; do item "Entry number $i"; done)</menu>
<menu id="root-menu" label="Menu">
<menu id="more"/>$(for i in 1 2 3 4 5 6; do item "Something $i"; done)</menu>
</openbox_menu>
EOF
DAYS='day|Thursday|sun|14°|29°|10%%\nday|Friday|sun|14°|29°|10%%\n'
weather() { printf "27°\nCloudy\nThu|29°|sun\n\nfact|Humidity|81%%\n$1" >"$WORK/weather"; }
weather "$DAYS"

compose() {
    # shellcheck disable=SC2086
    "${COMPOSITOR:-picom}" --config "$WORK/picom.conf" ${OPTS:-} >"$WORK/picom.log" 2>&1 &
    PICOM=$!
    sleep 1
}
# as Lumen's own: blur behind that class alone, and it rounds and shadows it
cat >"$WORK/picom.conf" <<'EOF'
backend = "xrender";
shadow = true;
shadow-radius = 20;
shadow-opacity = 0.5;
shadow-offset-x = -20;
shadow-offset-y = -13;
corner-radius = 10;
blur-method = "box";
blur-size = 15;
use-damage = false;
rules = (
  { match = "!(class_g = 'lumen-backdrop')"; blur-background = false; },
  { match = "window_type = 'dock' || window_type = 'popup_menu'"; shadow = false; corner-radius = 0; },
  { match = "class_g = 'lumen-backdrop'"; corner-radius = 16; }
);
EOF
[ -n "${PICOM_CONF:-}" ] && cp "$PICOM_CONF" "$WORK/picom.conf"

Xvfb "$DISPLAY" -screen 0 1200x800x24 +extension GLX -nolisten tcp >/dev/null 2>&1 &
until_ xdotool getdisplaygeometry >/dev/null 2>&1
# stripes of 4 pixels: a blur makes one grey of them
convert -size 8x8 xc:white -fill black -draw 'rectangle 0,0 3,7' "$WORK/tile.png"
convert -size 1200x800 "tile:$WORK/tile.png" "$WORK/wall.png"
hsetroot -tile "$WORK/wall.png" >/dev/null
compose
config yes 12
at 600 300
"$LUMEN" --sm-disable --config-file "$WORK/rc.xml" 2>"$WORK/err" &
WM=$!
until_ sh -c 'xprop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id"'
sleep 2.2

# ---- a menu and its submenu
menu() { at "$1" "$2"; xdotool click 3; }
# the most that two pixels next to each other differ, in the glass and clear of
# what is written on it
stripes() {
    local a b i most=0
    for i in 0 1 2 3 4 5 6 7; do
        a=$(px "$1" $(($2 + i)) "$3" r); b=$(px "$1" $(($2 + i + 1)) "$3" r)
        a=$((a > b ? a - b : b - a)); [ $a -gt $most ] && most=$a
    done
    echo $most
}
menu 300 200
until_ glasses 1; ok $? "a menu has a window below it for the compositor"
under; ok $? "right below, where its body is"
read -r id w h x y _ <<<"$(glass)"; id=${id:-0x1} w=${w:-9} h=${h:-9} x=${x:-0} y=${y:-0} mw=$((${w:-9} + 48))
[ -z "$(xprop -id "$id" _COMPTON_SHADOW _NET_WM_WINDOW_TYPE 2>/dev/null | grep =)" ]
ok $? "that asks for a shadow"
xwininfo -id "$id" 2>/dev/null | grep -q 'Redirect State: yes'
ok $? "that no window manager handles"
shot menu
s=$(stripes menu $((x + w / 2)) $((y + 2))); [ "$s" -lt 12 ]
ok $? "what is behind the menu is blurred (stripes of $s)"
# below the box, near and far; white stripes only
bright() { local i m=0 v; for i in 0 1 2 3 4 5 6 7; do v=$(px "$1" $(($2 + i)) "$3" r); [ "$v" -gt $m ] && m=$v; done; echo $m; }
near=$(bright menu $((x + w / 2)) $((y + h + 2))) far=$(bright menu $((x + w / 2)) $((y + h + 60)))
[ "$near" -lt 245 ] && [ "$near" -gt 180 ] && [ "$far" -gt 250 ]
ok $? "with one shadow around it ($near, and $far away from it)"
at $((x + 40)) $((y + 16)); until_ glasses 2; ok $? "its submenu has another"
under; ok $? "both right below their own"
shot submenu
# the input: the pointer is over the menu, and the glass takes no click
[ "$(xdotool getmouselocation --shell | sed -n 's/^WINDOW=//p')" != "$((id))" ]
ok $? "the pointer never is on it"
esc; until_ glasses 0; ok $? "gone with the menus"

# ---- a card, which grows and shrinks while it shows
Y=756 WX=
for x in $(seq 60 40 1150); do
    at "$x" $Y; sleep 0.55
    glasses 1 && [ "$(glass | cut -d' ' -f2)" = 320 ] && { WX=$x; break; }
done
[ -n "$WX" ] && under; ok $? "the weather's card has one (at ${WX:-nowhere})"
shot card
h1=$(glass | cut -d' ' -f3); weather "$DAYS$DAYS$DAYS"
taller() { [ "$(glass | cut -d' ' -f3)" -gt "${h1:-9999}" ] 2>/dev/null; }
until_ taller && until_ under; ok $? "it grows with it ($(glass | cut -d' ' -f3), was $h1)"
shot tall
was=$(glass); sleep 1.5; [ "$was" = "$(glass)" ]; ok $? "the same window all the time"
weather "$DAYS"; until_ eval '[ "$(glass | cut -d" " -f3)" = "$h1" ]' && until_ under; ok $? "and shrinks"

at 600 300; until_ glasses 0; ok $? "gone with the card"

# ---- the compositor goes with a menu open, and another comes
menu 300 200; until_ glasses 1
kill $PICOM; wait $PICOM 2>/dev/null
until_ glasses 0; ok $? "without the compositor there is none"
windows | grep -q "^0x[0-9a-f]* ${mw:-0} "; ok $? "though the menu is still there"
compose; at 340 270; until_ glasses 1 && until_ under
ok $? "with the next one it has it again, once it is drawn"
# it dies while something waits to be drawn, before Lumen hears of it: both go
read -r _ _ _ x y _ <<<"$(glass)"
at $((${x:-0} + 40)) $((${y:-0} + 16)); until_ glasses 2
read -r _ _ _ sx sy _ <<<"$(glass | head -1)"
at $((${sx:-0} + 20)) $((${sy:-0} + 20)); sleep 0.4
kill -STOP $WM; at $((${sx:-0} + 20)) $((${sy:-0} + 80))
kill $PICOM; wait $PICOM 2>/dev/null; kill -CONT $WM
until_ glasses 0; ok $? "nor any below another menu, whichever is drawn first"
compose; esc; until_ glasses 0

# ---- as it is set
config yes 30; "$LUMEN" --reconfigure; sleep 2.5
menu 300 200; until_ glasses 1; ok $? "read again: a menu with rounder corners"
shot round
under; ok $? "it fits it too"
read -r id w h x y _ <<<"$(glass)"
s=$(stripes round $((x + 1)) $((y + 3))); [ "$s" -gt 60 ]
ok $? "and leaves the corner out (stripes of $s)"
esc; until_ glasses 0
config no 12; "$LUMEN" --reconfigure; sleep 2.5
menu 300 200; until_ eval 'windows | grep -q .'; sleep 0.5
glasses 0; ok $? "<popupEffects>no</popupEffects> has none"
shot plain; esc; sleep 0.3
at "${WX:-0}" $Y; sleep 1; glasses 0; ok $? "nor the cards"
at 600 300; sleep 0.5

# ---- no compositor at all: solid, as ever
config yes 12; kill $PICOM; wait $PICOM 2>/dev/null
"$LUMEN" --reconfigure; sleep 2.5
menu 300 200; sleep 0.6; glasses 0; ok $? "none without a compositor"
shot solid; esc
kill -0 $WM && ! grep -vE '^$' "$WORK/err" | grep -q .; ok $? "nothing to complain about $(head -c 300 "$WORK/err")"

echo "1..$n"
[ "$fails" = 0 ]
