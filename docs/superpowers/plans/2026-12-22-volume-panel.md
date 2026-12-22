# Volume Panel Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The shelf's volume follows the sound server at once, shows whether it goes up or down, and opens a panel for output and microphone.

**Architecture:** `openbox/audio.c` is a libpulse client on GLib's main loop that keeps the devices and reports changes. `openbox/volume-panel.c` holds what needs no window: the panel's rows, hit test, slider and zoom, unit tested. `shelf.c` draws both and routes input; `event.c` already gives it every event first.

**Tech Stack:** C (GLib, cairo), libpulse + libpulse-mainloop-glib, meson, bash tests on Xvfb with a private PulseAudio.

**Spec:** docs/superpowers/specs/2026-12-22-volume-panel-design.md

## Global Constraints

- A `<volume>` section keeps its commands and its menu; no section means the built-in sound.
- meson feature `audio`, `auto`: without libpulse everything builds and behaves as before.
- Never block on the sound server; no Xlib in core files.
- Steps of 5 %, never set over 100 %. Zoom of 300 ms, restarted by a new change.
- New strings go through `_()` and into `po/es.po`.

## Review Focus

- The sound server restarts (or starts after the shelf): the level comes back by itself, the commands serve meanwhile.
- Fast wheel or a drag: steps add up from what was asked last, and an older answer never moves the slider back.
- A device over 100 % set elsewhere: shown as it is; a step up leaves it, a step down goes down.
- More devices than fit: the panel stays on the monitor and the default one is always listed.
- The chosen device disappears with the panel open: no crash, the panel shows what is left; no devices says so.

### Task 1: The panel's geometry and the zoom

**Files:** Create `openbox/volume-panel.h`, `openbox/volume-panel.c`, `tests/shelf/volume-panel.c`; modify `meson.build`.

**Produces:**
- `gint volume_step(gint now, gint by)`: 5 % steps; never raises over 100, never under 0.
- `gboolean volume_zoom(gint64 elapsed_us, gint dir, gdouble *scale, gdouble *alpha)`: FALSE once over (300 ms).
- `VolumeRow {type, kind, n, y, h}` with types title, slider, device, none, rule, settings; `gint volume_rows(VolumeRow *rows, const guint count[2], const gint chosen[2], gboolean settings, gint max_h, gint *height)`.
- `const VolumeRow *volume_row_at(rows, n, y)`; `gint volume_slider_value(gint x)`.

- [ ] Unit tests: steps (40,+5)=45, (98,+5)=100, (120,+5)=120, (120,-5)=115, (3,-5)=0; zoom grows when up, shrinks when down, alpha falls to 0, over at 300 ms; rows of 3+2 devices in order; 40 devices in 400 px fit and list the chosen one; slider ends give 0 and 100.
- [ ] Run `meson test -C build volume-panel`: fails to build, then passes. Commit.

### Task 2: The sound server's client

**Files:** Create `openbox/audio.h`, `openbox/audio.c`; modify `meson.build`, `meson_options.txt`.

**Produces:** `audio_startup(void (*changed)(void))`, `audio_shutdown()`, `audio_ready()`, `audio_count(kind)`, `audio_nth(kind, n)`, `audio_default(kind)`, `audio_set_volume(kind, pct)`, `audio_toggle_mute(kind)`, `audio_set_default(kind, n)`; kinds `OB_AUDIO_OUTPUT`, `OB_AUDIO_INPUT` (monitors are left out).

One request in flight a device: a newer level waits for the answer and replaces the one that waits. Reconnects every 2 s. Stubs when built without.

- [ ] Covered by the test of Task 3, which needs the shelf. Commit with it.

### Task 3: The shelf follows it, with the zoom

**Files:** Modify `openbox/shelf.c`, `openbox/config.[ch]` (`fallback`, as the network's); create `tests/shelf/volume.sh`; modify `tests/run.sh`.

- [ ] Test, on a private PulseAudio with null sinks: `pactl set-sink-volume` shows within 0.3 s; five notches from 40 give 65; middle click mutes and the glyph changes; frames during a change differ from the ones after; a restarted server is followed again; without one the commands still work.
- [ ] Draw the volume's column apart from the base while it zooms; repaint on `changed`. Commit.

### Task 4: The panel

**Files:** Modify `openbox/shelf.c`, `po/es.po`; test in `tests/shelf/volume.sh`.

- [ ] Test: left and right click open it; a drag sets the level and it stays open; the speaker and microphone mute; a device's row makes it the default; a removed device leaves; the wheel over the microphone steps it; a bound volume key works with it open; Escape and a click outside close it.
- [ ] Grab pointer and keyboard as the menus do; draw as the previews do. Commit.

### Task 5: Documentation, dependencies, whole suite

**Files:** `doc/shelf.md`, `data/rc.xml`; in `lumen-session`: `docs/configuration.md`, `tools/install-deps`, `debian/control`, `dist/`.

- [ ] Run `tests/run.sh PREFIX`, a build with `-Daudio=disabled`, and a review of the branch. Commit.
