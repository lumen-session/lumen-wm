#!/bin/bash
# Test the events in the clock's panel, as they are set with the pointer and the
# keyboard, by what is written of them. What openbox/agenda.c does by itself is
# in agenda-client.sh, the days in agenda-plan.c, and the alarms in calendar.sh.
#
#   tests/shelf/calendar-events.sh [PREFIX]
#
# As calendar.sh, which says what it needs.
. "$(dirname "$0")/calendar-common.sh"

# events: of the day that was clicked, today's at first
EFILE=$WORK/data/lumen/events.ini
ehas() { grep -qx -- "$1" "$EFILE" 2>/dev/null; }
until_ehas() { until_ ehas "$1"; }
# with so many alarms: the day's line, and the nth event under it from 0
head_y() { echo $((BOTTOM - 87 - 44 * $1 - 84 - 16)); }
event() { settle; click $((PX + 150)) $(($(head_y "$1") + 16 + 28 * $2 + 14)); sleep 0.4; }
# the form of one, from under: the buttons, the reminder, the repetition, the times, all day, the day, the name
EB=$((BOTTOM - 35)) ER=$((BOTTOM - 76)) EP=$((ER - 36)) ET=$((EP - 64)) EA=$((ET - 64)) ED=$((EA - 36))
away; shot closed; toggle; is_open; ok $? "the panel opens"
away; shot none
settle; click $((PX + 240)) "$(head_y 0)"; sleep 0.4; [ ! -e "$EFILE" ]; ok $? "a new event isn't written before it is saved"
typed "Dentist"; key Tab; typed 1630; typed 18:15; key Return
until_ehas "name=Dentist"; ok $? "an event, typed"
ehas "date=$(date +%F)" && ehas "start=16:30" && ehas "end=18:15" && ehas "remind=10"; ok $? "it is for today, with its times and a reminder"
away; shot some; differ none some "290x30+$((PX + 10))+$(($(head_y 0) + 16))" 100; ok $? "and shows under the month"
event 0 0; click $((PX + 280)) $EA; click $((PX + 285)) $EP; click $((PX + 285)) $EP; click $((PX + 285)) $EP; click $((PX + 285)) $ED; away; shot form; button 3 2
until_ehas "repeat=year"; ok $? "a click on it changes it"
! grep -q "start=" "$EFILE" && ehas "remind=0" && ehas "date=$(date -d tomorrow +%F)"; ok $? "to all of the day after, with its reminder in the morning"
away; shot tomorrow; differ none tomorrow "290x30+$((PX + 10))+$(($(head_y 0) + 16))" 100; ok $? "which is the day that shows then"
click $((PX + 158)) $((BOTTOM - 322 - EV)); away; shot today; ! differ none today "290x84+$((PX + 10))+$(($(head_y 0) + 16))" 60; ok $? "and today has none"
# a double click on a day of the next month that this one shows, which takes it there
key Home; key Right; first=$(date -d "$(date +%Y-%m-01) +1 month" +%F); day=$(date -d "$first +$((14 + 3 - $(date -d "$first" +%w))) days" +%F); settle; at $(day_at 0 3 2); xdotool click --repeat 2 --delay 80 1; sleep 0.5; typed "Trip"; key Return
until_ehas "date=$day"; ok $? "a double click on a day is for a new one"
[ "$(grep -c "^date=" "$EFILE")" = 2 ]; ok $? "and only one"
event 0 0; click $((PX + 158)) $EA; button 3 1; sleep 0.3; [ "$(grep -c "start=09:00" "$EFILE")" = 1 ]; ok $? "given up, it is as it was"
event 0 0; button 3 0; until_ eval '! ehas "name=Trip"'; ehas "name=Dentist"; ok $? "one is deleted, and not the other"
# more than what there is room for
for i in 1 2 3 4 5; do printf '[event %s]\ndate=%s\nstart=0%s:00\nname=E%s\n' $i "$(date +%F)" $i $i; done >"$EFILE"; key Home; click $((PX + 158)) $((BOTTOM - 322 - EV)); sleep 0.6; away; shot five
at $((PX + 150)) $(($(head_y 0) + 40)); xdotool click 5; xdotool click 5; away; shot under; differ five under "290x84+$((PX + 10))+$(($(head_y 0) + 16))" 100; ok $? "the wheel gets to the others"
event 0 2; typed z; key Return; until_ehas "name=E5z"; ok $? "to the last one"
# they go from the file with the form open
event 0 0; : >"$EFILE"; sleep 0.4; typed z; key Return; sleep 0.4; kill -0 $WM && is_open; ok $? "one that goes while it is changed does no harm"
key Escape; until_ is_closed
printf '[event 1]\ndate=%s\nstart=%s\nname=Soon\nremind=0\n' "$(date -d '1 minute' +%F)" "$(date -d '1 minute' +%H:%M)" >"$EFILE"; : >"$WORK/notes"; sleep $((61 - 10#$(date +%S))); until_ grep -q "\[Soon\]" "$WORK/notes"; ok $? "it is told of at its time"
[ "$(grep -c "\[Soon\]" "$WORK/notes")" = 1 ]; ok $? "once"
kill $WM; wait $WM; ok $? "it ends well"
! grep -iE "critical|assert" "$WORK/wm.log"; ok $? "nothing to complain about"
echo "1..$n"
exit $((fails > 0))
