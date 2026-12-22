# A calendar on the clock, with alarms

**Why.** A click on the clock did nothing, and the suite had no alarm.

**What it does**

- A click on the time or the date opens a panel like the others: the month, today
  marked, arrows and the wheel for other months, the title for today again.
- Under it the alarms: time, name, when, a switch. A click on one edits or deletes
  it. "New alarm" is for the day chosen in the calendar, when it isn't past.
- An alarm rings once on a day, or every week on some days.
- Ringing: a critical notification (so it shows in "do not disturb") with Snooze,
  10 minutes, and Stop. The sound repeats for 5 minutes at most. The panel can
  snooze and stop too, for when nothing shows notifications.
- One that couldn't ring (suspended, off, no session) is told of afterwards.
- They are kept in `$XDG_DATA_HOME/lumen/alarms.ini`.
- Days with an alarm for that day alone have a dot; those of weekly ones, a faint one.

**Not**: waking the computer, other calendars, a tone per alarm, 12-hour times.

**Approaches.** (1) In the window manager, as the other panels: always running, one
process, keeps the pointer rules of the panels. *Chosen.* (2) A program of its own:
survives the window manager, but is one more daemon for something that sleeps all day.
(3) systemd timers: no notice of what was missed, and not every system has it.

**Rules**

- An alarm is done when it is answered, not when it rings: a restart in the middle
  rings it again, and none is lost in silence.
- Times are of the wall clock: a change of time zone or of the hour moves nothing.
- The clock is looked at every 30 s at most while an alarm is on, since a timer
  doesn't count the time suspended. With none on there is no timer.
- A file that can't be read is put aside, never written over, and the panel says so.
- Two window managers of one person (a session on each screen) share the file. Each
  reads what the other wrote before it writes, and both know what rings. One holds a
  lock and rings; the one with no notifications of its own waits before it takes it.
- An hour that comes twice in a day is the first of them.
