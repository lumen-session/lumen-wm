#!/bin/bash
# Test dragging a window to the sides and corners of a monitor. Runs Lumen on
# Xvfb, on monitors faked as for tests/shelf/monitors.sh.
#
#   tests/snap/edges.sh [PREFIX]
#
# Needs what tests/snap/run.sh does.
DISP=${DISP:-:97}
. "$(dirname "$0")/lib.sh"
size() { frame | cut -d' ' -f3,4; }
at() { frame | cut -d' ' -f1,2; }
# where nothing composites, only the outline of where the window would go is
# drawn: whether it is at this point of it, clear of the window
shown() { [ "$(pixel "$1" "$2")" != "$bg" ]; }
hidden() { ! shown "$1" "$2"; }

ONE=1200x800+0+0
rc; start $ONE
window 300 300; small=$(size); bg=$(pixel 40 700)
hold 300 400 2 400
shown 9 700; ok $? "at the left edge it shows where the window would go"
move 300 400
hidden 9 700; ok $? "and no more, away from it"
move 0 400; release
within 8 8 588 784; ok $? "dropped there, it fills the left half (is $(frame))"
drag 300 400 500 400
[ "$(size)" = "$small" ]; ok $? "dragged away it gets its size back (is $(size), was $small)"
drag 700 400 1199 400
within 604 8 588 784; ok $? "the right half (is $(frame))"
drag 700 400 0 60; within 8 8 588 388; ok $? "the top left quarter (is $(frame))"
drag 700 400 0 760; within 8 404 588 388; ok $? "the bottom left one (is $(frame))"
drag 700 400 1199 60; within 604 8 588 388; ok $? "the top right one (is $(frame))"
drag 700 400 1199 760; within 604 404 588 388; ok $? "the bottom right one (is $(frame))"

window 300 300; before=$(frame)
hold 300 400 0 400; key Escape; release
check "Escape puts it back" $before
hidden 9 700; ok $? "and hides where it would have gone"
hold 0 5; shown 9 300 && hidden 400 40; ok $? "in the corner it is the quarter, not the bar of layouts"
move 600 20; hidden 9 300 && shown 400 40; ok $? "which comes at the top, away from it"
move 600 400; release
hold 300 400 0 400; "$PREFIX/bin/lumen-wm" --reconfigure; sleep 1
alive && hidden 9 700; ok $? "reconfiguring takes it away"
move 1 401; shown 9 700; ok $? "until the pointer moves"
move 300 400; release

# one that starts at the edge
window -50 300; read -r x y w h <<<"$(frame)";
move 5 $((y + 10)); xdotool mousedown 1; move 3 $((y + 40)); move 2 $((y + 60))
hidden 9 700; ok $? "a window taken at the edge is not snapped to it"
move 200 400; move 2 400
shown 9 700; ok $? "until it leaves and comes back"
release
gtk fixed; before=$(size); drag 300 400 0 400
[ "$(size)" = "$before" ]; ok $? "one of a fixed size keeps it"

# each can be off without the other
rc '/<snap>/,/<\/snap>/s/<edges>yes</<edges>no</'; start $ONE
window 300 300; before=$(size); drag 300 400 0 400
[ "$(size)" = "$before" ]; ok $? "it can be switched off"
rc '/<snap>/,/<\/snap>/s/<enabled>yes</<enabled>no</'; start $ONE
window 300 300; drag 300 400 0 400
within 8 8 588 784; ok $? "and left on without the bar (is $(frame))"

# ---- a monitor on the right: they share the edge at 1200
rc; start $ONE 1200x800+1200+0
window 300 300; before=$(size)
hold 1000 400; xdotool mousemove 1190 400 sleep 0.05 mousemove 1210 400 sleep 0.05 mousemove 1300 400
sleep 0.5; hidden 605 700 && hidden 1209 700; ok $? "crossing to another monitor shows nothing"
release
[ "$(size)" = "$before" ] && [ "$(at | cut -d' ' -f1)" -gt 1100 ]; ok $? "and the window goes there as it is ($(frame))"
window 300 300
hold 1000 400; xdotool mousemove 1190 400; sleep 0.1
hidden 605 700; ok $? "at the edge between them, nothing at first"
sleep 0.5; shown 605 700; ok $? "but once the pointer stops"
release; within 604 8 588 784; ok $? "and dropped, it fills this side's half (is $(frame))"
desktop() { xprop -root _NET_CURRENT_DESKTOP | grep -o '[0-9]*$'; }
window 300 300; hold 1000 400 1199 400; sleep 1.2; now=$(desktop); release
[ "$now" = 0 ] && within 604 8 588 784; ok $? "waiting on the last pixel changes no desktop (now $now)"
window 300 300; hold 1000 400 1210 400; sleep 0.5; release
within 1208 8 588 784; ok $? "just past it, the other monitor's (is $(frame))"
window 300 300; hold 1000 400 1190 400; sleep 0.05; release; sleep 0.6
hidden 605 700 && [ "$(size)" = "$before" ]; ok $? "dropped before that, it stays as it is"
window 300 300; hold 1000 400 1190 400; kill $APPS; wait $APPS 2>/dev/null; APPS=; sleep 0.6
alive && hidden 605 700; ok $? "a window that closes meanwhile leaves nothing"
release

# ---- a portrait one, on the other side of nothing
rc; start $ONE 900x1400+1200+0
window 300 300; drag 1650 500 2099 300
within 1208 8 884 688; ok $? "the side of a portrait monitor gives the upper half (is $(frame))"
drag 1650 500 2099 1100
within 1208 704 884 688; ok $? "or the lower one (is $(frame))"

echo "1..$n"
[ "$fails" = 0 ]
