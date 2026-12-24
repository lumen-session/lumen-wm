# Events in the calendar

**Why.** The clock's panel shows the month and has alarms, which ring until they are
answered. There was nowhere to note "Ana's birthday" or "dentist at 16:00" and see
what a day has.

**What it does**

- A click on a day shows its events under the month; today's when it opens.
- `+`, or a double click on the day, makes one: a name, all day or from an hour to
  another, repeated (never, every week, month or year), and a reminder.
- A click on an event changes or deletes it. One that repeats is one event: that is
  for all of its days.
- A day with events has a dot of its own colour, beside that of the alarms.
- The reminder is a normal notification and one sound: none, at the time, 10 minutes,
  1 hour or 1 day before. 10 minutes at first, none for one that is all day. Those of
  all day are told at 9:00.
- In "do not disturb" it is kept by the notifications, without a sound.
- One that couldn't be told in its time is told afterwards, the last one only.
- They are kept in `$XDG_DATA_HOME/lumen/events.ini`, on this computer.

**Not**: Google Calendar or any other, guests, an end for what is repeated, one day
of a repeated event changed by itself.

**Approaches.** (1) A module beside the alarms, with its own file. *Chosen.* (2) Events
as another kind of alarm: one file, but an alarm is what waits for an answer, and
every rule of its ringing would have an exception. (3) A calendar service (Evolution's):
syncs, but it is a heavy dependency, and accounts are another piece of work, which can
come after over this one.

**Rules**

- The list of a day always takes the same room, so the month doesn't move under the
  pointer when another day is chosen. It scrolls.
- The 31st of a month that has none is its last day; the 29th of February too.
- An end before the start is on the day after. The event is listed on the first.
- A reminder is done when the notification server took it. One lock is held
  meanwhile, for two window managers with the same file.
- One made when its reminder was past, and that is to come, is told of when it begins.
- What can't be read in the file is put aside, never written over.
