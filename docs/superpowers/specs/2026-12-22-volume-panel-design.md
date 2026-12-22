# The shelf's volume: instant, animated, with a panel

Approved on 2026-12-22.

## Why

The volume on the shelf is slow and coarse: it is read every 3 s, so a change made elsewhere shows late; the wheel
runs a command a notch and reads the level 0.2 s after; muting shows nothing. Its menu only steps the volume and
closes after each step. The sound should be adjusted at a glance, without opening the settings.

## What it does

- The number and the glyph follow the volume at once, whoever changed it (wheel, keyboard, another program).
- **Zoom.** When the volume goes up, a copy of the glyph and the number grows and fades; when it goes down, it shrinks
  and fades. About 0.3 s; a new change starts it again, they do not pile up. Muting counts as down, unmuting as up.
  Another default device, or the first level read, is not a change of volume: no zoom.
- The glyph has more or fewer waves with the level, and is crossed out when muted.
- **Panel.** Left or right click on the glyph opens it over the shelf. For the output, then for the microphone: a
  button that mutes, a slider with its number, and the devices, the default one marked; choosing one makes it the
  default. Last, "Sound settings..." (when `lumen-settings` is installed). It stays open while adjusting, follows
  changes made elsewhere and devices that come and go, and closes with Escape or a click outside.
- The wheel steps 5 %, up to 100 %; middle click mutes. On the panel the wheel steps what it is over.
- The microphone is in the panel only: no glyph of its own on the shelf.

## Not in it

Volume of each program, volumes over 100 % (shown, never set), a large indicator in the middle of the screen.

## Constraints

- A `<volume>` section in `rc.xml` keeps its commands and its menu, as documented.
- Without the sound library at build time, or without a sound server, the shelf works as before.
- The window manager never waits for the sound server.
- No Xlib in the core: the panel is a canvas, as the windows' previews.
- The branch starts from `fix/audit-medium`, which changes the same menu.

## Approaches

1. **The window manager talks to the sound server (libpulse, async, in its main loop) and draws the panel** - chosen.
   Changes arrive as events; one protocol for PipeWire and PulseAudio; the panel opens at once and matches the shelf.
   Costs a build dependency, optional.
2. A GTK program for the panel, `pactl subscribe` for the level. Nothing new to link, but a process a notch stays, and
   the panel takes as long as Python and GTK to start, unless one more daemon runs.
3. Polling faster. Little code; still late, and it runs processes all day.

Where the zoom shows: on the shelf (chosen) rather than large on the screen, which would cover the work.
