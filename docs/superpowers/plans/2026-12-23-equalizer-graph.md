# Equalizer Graph and Effects Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task.

**Goal:** A live graph, five effects, a comparison and a level that is kept, in the equalizer of the volume's panel.

**Architecture:** One `EqSettings` for each output, turned into a stereo filter graph with a limiter by `equalizer-curve.c`. The graph records the filter's monitor through `audio.c`; `equalizer-spectrum.c` makes it columns, and computes those after the filter.

**Tech Stack:** C, GLib, libpulse, cairo; PipeWire's `pipewire` and `pw-cli` at run time.

**Spec:** `docs/superpowers/specs/2026-12-23-equalizer-graph-design.md`

## Global Constraints

- No new dependency; nothing blocks the main loop; nothing is over full scale.
- Existing `equalizer.ini` files are read as they are; new keys are written only when they are not the default.
- Texts in English in the code, with `po/es.po`. Tests never touch the user's sound server.
- Nothing is pushed or installed without the user's yes.

## Review Focus

- A PipeWire without `max` or `sqrt`: the filter still starts, without the limiter and with the level of before.
- The panel closes, or the output changes, while Compare is held: the equalizer comes back.
- The server goes while it is recorded: no crash, and the graph comes back with it.
- Damaged or out of range new keys: their defaults.
- The panel is closed: nothing is being recorded.

### Task 1: The settings, their response, loudness and texts

**Files:** `openbox/equalizer-curve.{h,c}`, `tests/shelf/equalizer-curve.c`

**Produces:** `EqSettings { gint gains[EQ_BANDS]; gboolean high, low; gint high_hz, low_hz; EqSpace space; }`, `EqSpace { EQ_SPACE_NONE, EQ_SPACE_WIDE, EQ_SPACE_MONO, EQ_SPACE_PHONES }`; `void eq_defaults(EqSettings*)`; `gint eq_pass_step(gboolean high, gint hz, gint dir)`; `gdouble eq_response(const EqSettings*, gdouble hz)`; `eq_headroom`, `eq_loudness`, `eq_lowered` in dB; `eq_side(const EqSettings*, gdouble hz, gdouble *own, gdouble other[2])`; `gchar *eq_config(const EqSettings*, const gchar *output, gboolean limiter)`; `gchar *eq_props(const EqSettings*, gboolean compare, gboolean limiter)`

- [ ] Failing tests: an 80 Hz high pass is -3 dB there, under -20 at 20 Hz; loudness of flat 0, of all at the same gain that gain +- 0.1 with the passes off; `eq_lowered` never negative, 0 with only cuts, less than the headroom with one band at 12, at least headroom - 9; without the limiter it is the headroom.
- [ ] Implement; pass; commit

### Task 2: The filter

**Files:** `openbox/equalizer.{h,c}`, `tests/shelf/eq-client.c`, `tests/shelf/equalizer-client.sh`

**Produces:** `const EqSettings *equalizer_settings(void)`, `void equalizer_set(const EqSettings*)`, `void equalizer_compare(gboolean)`

- [ ] Failing tests, on a server of its own: 5 kHz stays within 6 % when 60 Hz is raised by 12; all at 12 and a full tone: never over 0.985; each pass, Mono and Stereo+ change what the output plays; Compare plays the original; kept after a restart; damaged keys; a `pipewire` that refuses `sqrt` still gets a filter.
- [ ] Implement; pass; commit

### Task 3: The graph's numbers and its recording

**Files:** create `openbox/equalizer-spectrum.{h,c}`, `tests/shelf/equalizer-spectrum.c`; `openbox/audio.{h,c}`, `meson.build`

**Produces:** `void spectrum_feed(const gfloat *stereo, guint frames)`, `gboolean spectrum_update(const EqSettings*, gdouble lowered)`, `const gdouble *spectrum_before(void)`, `spectrum_after(void)` (0 to 1, `SPECTRUM_COLUMNS`), `gdouble spectrum_hz(gdouble x)` (x in bands), `void spectrum_reset(void)`; `void audio_listen(void (*heard)(const gfloat*, guint))`, NULL to stop

- [ ] Failing tests: a tone peaks in its own band's column; a raised band raises only near it; Mono of opposite sides is silence after; silence falls to 0
- [ ] Implement; pass; commit

### Task 4: The panel

**Files:** `openbox/volume-panel.{h,c}`, `openbox/shelf.c`, `po/es.po`, `tests/shelf/volume-panel.c`, `tests/shelf/equalizer.sh`

**Produces:** rows `VOLUME_ROW_GRAPH`, `VOLUME_ROW_EFFECTS` (n 0 and 1); `gint volume_effect_at(const VolumeRow*, gint x)`, 0 to 5 or -1

- [ ] Failing tests: the order in which rows go on a low screen; each button; the wheel on a pass; Compare held and let go; no recording with the panel closed
- [ ] Implement; look at pictures; pass; commit
- [ ] The whole of the audio and panel tests, a review by fresh eyes; then the user decides about installing
