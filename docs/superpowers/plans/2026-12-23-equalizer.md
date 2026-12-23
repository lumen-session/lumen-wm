# Equalizer Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task.

**Goal:** An 8 band equalizer for the default output in the volume's panel.

**Architecture:** Pure numbers in `equalizer-curve.c`, process and storage in `equalizer.c`, rows in `volume-panel.c`, drawing and input in `shelf.c`.

**Tech Stack:** C, GLib, libpulse (already there), PipeWire's `pipewire` and `pw-cli` at run time.

**Spec:** `docs/superpowers/specs/2026-12-23-equalizer-design.md`

## Global Constraints

- Bands 60, 150, 400, 1000, 2400, 5000, 10000, 15000 Hz, peaking, Q 1; whole dB from -12 to 12.
- The filter's node is `lumen_eq`; nothing links libpipewire; nothing blocks the main loop.
- Texts in English in the code, with `po/es.po`.
- Tests never touch the user's sound server: their own runtime directory, and WirePlumber without hardware.
- Nothing is pushed or installed without the user's yes.

## Review Focus

- The default output changes or goes away while a band is held: the next one keeps its own.
- PipeWire restarts with the equalizer on: it comes back, once.
- Lumen crashes, restarts in place or is replaced: never two filters, never one left behind.
- The settings file is damaged or cannot be written: flat, and no crash.
- A screen so low that the bands do not fit: the switch still shows.

---

### Task 1: The curve

**Files:** Create `openbox/equalizer-curve.h`, `openbox/equalizer-curve.c`, `tests/shelf/equalizer-curve.c`; modify `meson.build`

**Produces:** `EQ_BANDS` 8, `EQ_MAX` 12, `eq_presets` (4) with `name` and `gains`; `gdouble eq_response(const gint *gains, gdouble hz)` in dB; `gdouble eq_headroom(const gint *gains)` >= 0, dB to lower; `gint eq_preset_of(const gint *gains)` or -1; `gchar *eq_config(const gint *gains)`; `gchar *eq_props(const gint *gains)`; `const gchar *eq_band_label(guint)`

- [ ] Failing tests: flat is 0 dB everywhere and headroom 0; one band at 12 gives 12 at its frequency; all at 12 gives 17.2 +- 0.1 at 150 Hz and 20.1 at 5000 (as measured); a cut only needs no headroom; response minus headroom is never over 0.01; presets are recognised, and one step away is not; the texts have a point as decimal mark in a locale with a comma.
- [ ] Implement; pass; commit `feat(equalizer): the curve of eight bands`

### Task 2: The filter and its memory

**Files:** Create `openbox/equalizer.h`, `openbox/equalizer.c`, `tests/shelf/eq-client.c`, `tests/shelf/equalizer-client.sh`, `tests/shelf/pipewire.sh`; modify `openbox/audio.h`, `openbox/audio.c`, `openbox/openbox.c` if needed, `meson.build`, `tests/run.sh`

**Produces:** `void equalizer_follow(void)`, `gboolean equalizer_available(void)`, `gboolean equalizer_on(void)`, `const gint *equalizer_gains(void)`, `void equalizer_set_on(gboolean)`, `void equalizer_set_gain(guint band, gint db)`, `void equalizer_set_gains(const gint *)`, `void equalizer_shutdown(void)`; `ObAudioDevice.channels`; `gboolean audio_filter(void)`; `gboolean audio_pipewire(void)`

- [ ] Failing tests on a server of its own with two outputs: off, no filter; on, sound at 60 Hz goes through it and a boost of the others or a cut shows in what the output plays; the list of outputs does not have it and the default is the same; another default brings its own; back brings back; full boost does not pass 1.0; killed, it comes back; the client killed with SIGKILL leaves none; a restart keeps the values; a damaged file is flat.
- [ ] Implement; pass; commit `feat(equalizer): a filter for the default output`

### Task 3: The panel

**Files:** Modify `openbox/volume-panel.h`, `openbox/volume-panel.c`, `openbox/shelf.c`, `po/es.po`, `tests/shelf/volume-panel.c`; create `tests/shelf/equalizer.sh`; modify `tests/run.sh`

**Consumes:** Task 1 and 2. **Produces:** `volume_rows(rows, count, chosen, eq, settings, max_h, height)` with eq `VOLUME_EQ_NONE/OFF/ON`; `gint volume_band_at(gint x)`, `gint volume_band_value(const VolumeRow *, gint y)`, `gint volume_preset_at(gint x)`

- [ ] Failing tests: rows with none are today's; off adds a rule and the switch; on, presets and bands too; too low for them, only the switch. On the screen: the switch turns it on and the panel grows; a drag, the wheel, a double click and a preset change what the file says; Escape closes; with PulseAudio alone there is no section.
- [ ] Implement; look at pictures; pass; commit `feat(shelf): the equalizer in the volume's panel`

### Task 4: Documentation and the whole

- [ ] `docs/configuration.md` of `lumen-session`, branch `feat/equalizer`; the whole of `tests/run.sh`; a fresh review; then the user decides about installing.
