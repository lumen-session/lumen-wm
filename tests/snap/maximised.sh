#!/bin/bash
# Test dragging a maximised window away: it is its own size again, under the
# pointer. Runs Lumen on Xvfb, on monitors faked as for tests/shelf/monitors.sh.
#
#   tests/snap/maximised.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). Needs what run.sh
# does, but for GTK.
. "$(dirname "$0")/lib.sh"

# under X: the pointer at X, 30 below where the title bar was taken
under() {
    local x y w h
    read -r x y w h <<<"$(frame)"
    [ "$1" -ge "$x" ] && [ "$1" -lt $((x + w)) ] && [ "$2" -ge "$y" ] && [ "$2" -lt $((y + 24)) ]
}
# take X DX DY: press the title bar of W at X, and go that far from there
take() {
    local x y w h
    read -r x y w h <<<"$(frame)"
    move "$1" $((y + 10)); xdotool mousedown 1; move $(($1 + $2 / 2)) $((y + 10 + $3 / 2)); move $(($1 + $2)) $((y + 10 + $3))
}
# on a 1200x800 monitor, as in run.sh: near the top, and two of the bar's cells
TOP="600 20"
LEFT="428 50"
WHOLE="750 50"
ONE=1200x800+0+0
size() { frame | cut -d' ' -f3,4; }
WIDE="8 8 1184 784"
rc; start $ONE
for x in 60 600 1080; do
    window 300 300; before=$(frame); small=$(size); key super+m; until_ framed $WIDE
    take $x 40 300; until_ sh -c '! xprop -id '"$W"' _NET_WM_STATE | grep -q MAXIMIZED'
    [ "$(size)" = "$small" ] && under $((x + 40)) 318
    ok $? "taken at $x, a maximised window is its size again under the pointer ($(frame), was $before)"
    release; ! maximised && [ "$(size)" = "$small" ] && under $((x + 40)) 318; ok $? "and so it stays when let go"
done
key super+m; until_ framed $WIDE; key super+m
[ "$(size)" = "$small" ]; ok $? "maximised again, it has that same size to go back to"

window 300 300; before=$(frame); key super+m; until_ framed $WIDE
take 600 40 300; key Escape; release
maximised && framed $WIDE; ok $? "Escape leaves it maximised"
key super+m; check "with the place it had" $before

key super+m; until_ framed $WIDE
take 600 4 4; release; maximised && framed $WIDE; ok $? "a hand that shakes does not take it out"
take 600 200 0; release; ! maximised; ok $? "sideways does"

window 300 300; before=$(frame); key super+m; until_ framed $WIDE
take 600 0 300; move $TOP; move $WHOLE; release; maximised && framed $WIDE; ok $? "taken away and back to the top, it maximises"
key super+m; check "and still restores to where it was" $before
key super+m; until_ framed $WIDE
take 600 0 300; move $TOP; move $LEFT; release; within 8 8 588 784; ok $? "or it goes to a half ($(frame))"
drag 700 400; [ "$(size)" = "$small" ]; ok $? "with its first size kept ($(size))"
window 300 300; drag $TOP $LEFT; key super+m; until_ framed $WIDE
take 600 0 300; release; [ "$(size)" = "$small" ]; ok $? "maximised from a half, it is not that half again ($(size))"

window 300 300; key super+m; until_ framed $WIDE; key super+f; until_ framed 0 0 1200 800
move 600 400; xdotool keydown alt mousedown 1; move 600 500; move 600 600; xdotool mouseup 1 keyup alt; sleep 0.3
framed 0 0 1200 800; ok $? "a fullscreen one stays"
key super+f; until_ framed $WIDE; ok $? "and is as large after it as before"

# taken by its middle, with Alt
for y in 200 700; do
    window 300 300; key super+m; until_ framed $WIDE
    move 600 $y; xdotool keydown alt mousedown 1; move 620 $((y - 20)); move 640 $((y - 40)); xdotool mouseup 1 keyup alt; sleep 0.3
    read -r fx fy fw fh <<<"$(frame)"
    ! maximised && [ 640 -ge "$fx" ] && [ 640 -lt $((fx + fw)) ] && [ $((y - 40)) -ge "$fy" ] && [ $((y - 40)) -lt $((fy + fh)) ]
    ok $? "taken with Alt at $y down, it is under the pointer too ($(frame))"
done

# to another monitor
rc; start $ONE 900x1400+1200+0
window 300 300; small=$(size); key super+m; until_ framed $WIDE
take 600 1000 500; release
[ "$(size)" = "$small" ] && under 1600 518; ok $? "it can be taken to another monitor ($(frame))"
rc "s|<gap>8<|<gap>0<|"; start $ONE
window 300 300; small=$(size); key super+m; until_ framed 0 0 1200 800
take 600 40 300; release; [ "$(size)" = "$small" ] && under 640 310; ok $? "without a gap too ($(frame))"

echo "1..$n"
[ "$fails" = 0 ]
