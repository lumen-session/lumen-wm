# Calendar Panel Implementation Plan

**Goal:** the panel of the clock, with alarms.
**Spec:** `docs/superpowers/specs/2026-12-22-calendar-panel-design.md`

- [x] `openbox/calendar-panel.[ch]`: when an alarm rings, what it says of it, the
  month's grid, the rows and what is typed. No clock, no screen: unit tests.
- [x] `openbox/alarms.[ch]`: the file, the timer, the notification and the sound.
  `tests/shelf/alarms-client.sh`, with a clock and a notification server of its own.
- [x] `openbox/shelf.c`: the panel. `tests/shelf/calendar.sh`.
- [x] Spanish, `doc/shelf.md`, `data/rc.xml`; the manual, in lumen-session.
