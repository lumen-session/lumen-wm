# Easier Windows Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Bigger title bar buttons, an invisible margin to resize by, and halves and quarters by dragging to the sides, all set from Settings.

**Architecture:** Three options in rc.xml, read by `openbox/config.c`. Button size goes through `RrThemeNew`; the margin is an input-only canvas stacked below each frame; the sides extend `openbox/snap.c`. Settings gets one control for each.

**Tech Stack:** C (GLib, Xlib, cairo), meson, bash tests on Xvfb; Python/GTK 3 for Settings.

**Spec:** `docs/superpowers/specs/2026-12-23-easier-windows-design.md`

## Global Constraints

- `<theme><buttonSize>`: default 0, clamped to 0..64. `<resize><margin>`: default 8, 0..32. `<snap><edges>`: default yes.
- With the defaults, title bar and buttons are pixel-identical to today.
- No new Xlib calls in core files: only through `openbox/backend.h`. Every backend change is made for X11 and wlroots.
- wlroots 0.17 is not installed here: the Wayland half is compiled and tested by CI, and is reported as untested until then.
- Each option is in `data/rc.xml` (commented), `data/rc.xsd` and `docs/configuration.md` of `lumen-session`.
- Work in the worktrees `lumen-wm-easier-windows` and `lumen-settings-easier-windows`, branch `feat/easier-windows`. Nothing is pushed or installed without the user's yes.
- `$P` is a scratch prefix. Run independent test scripts side by side, each with its own `DISP`.

## Review Focus

- Crossing quickly from one monitor to another with a window: no snap (Task 3).
- Two windows side by side with gap 0: a click on the lower one's edge, under the margin, resizes the upper one; with the default gap of 8 it never happens (Task 2 tests the default).
- A window closed, minimised or made fullscreen: its margin goes with it and clicks there reach what is below (Task 2).
- A very narrow window with 24 px buttons: no crash, the buttons that do not fit are left out as today (Task 1).
- Reconfiguring in the middle of a drag to the side: the preview and its timer go away (Task 3).

---

### Task 1: Button size

**Files:**
- Modify: `obrender/theme.h`, `obrender/theme.c`, `obrender/mask.h`, `obrender/mask.c`, `openbox/config.h`, `openbox/config.c`, `openbox/openbox.c`, `openbox/frame.c`, `openbox/event.c`, `data/rc.xml`, `data/rc.xsd`, `meson.build`
- Test: `tests/buttons/glyph.c`, `tests/buttons/run.sh`; add the script to `tests/run.sh`

**Interfaces:**
- Produces: `RrThemeNew(..., RrFont *inactive_osd_font, gint button_size)`; `gint config_theme_button_size`
- Produces: `RrPixmapMask *RrGlyphNew(const RrInstance *inst, RrGlyph glyph, gint size)` with `RR_GLYPH_CLOSE`, `_MAX`, `_MAX_TOGGLED`, `_ICONIFY`, `_SHADE`, `_SHADE_TOGGLED`, `_DESK`, `_DESK_TOGGLED`

- [ ] **Step 1: Failing unit test** `glyph.c`: for sizes 6, 9 and 12, each glyph is `size` wide and high; close equals its own mirror both ways; max has its four edges set and its centre clear; size 6 equals today's bitmaps byte for byte.
- [ ] **Step 2: Failing test** `run.sh` (Xvfb, one xterm, theme Lumen-Mocha), reading `_NET_FRAME_EXTENTS` and the screen: absent and 0 give the same picture of the title bar; 24 makes the top extent 12 px larger than 0; a click in the space between two buttons does what the nearest one does; a click 5 px above the bottom of the bar under Close closes; a 60 px wide window with 24 leaves the window manager alive; `--reconfigure` from 0 to 24 changes an open window.
- [ ] **Step 3: Run both; they fail** (no `RrGlyphNew`; extents unchanged).
- [ ] **Step 4: Implement.** In `RrThemeNew`, `label_height = MAX(label_height, button_size + 2)`; the rest already follows from it. Drawing size is `button_size / 2`, or 6 when the size is 0; line width `MAX(1, (size + 3) / 6)`, except at 6, which returns today's bitmaps. A theme's own `.xbm` is scaled by the whole number of times it fits.
- [ ] **Step 5: Implement the space around the buttons** in `frame_context()`: over `self->title`, below the resize strip, and within half the spacing of a button, return that button's context. In `event.c`, moving from one button to another clears the first one's hover.
- [ ] **Step 6: Run** `meson test`, `tests/buttons/run.sh $P`, `tests/contract/run.sh $P`. Expected: no `not ok`.
- [ ] **Step 7: Commit** `feat(theme): choose the size of the title bar buttons`

### Task 2: Resize margin

**Files:**
- Modify: `openbox/backend.h`, `openbox/backend-x11-canvas.c`, `openbox/backend-wlr-canvas.c`, `openbox/frame.h`, `openbox/frame.c`, `openbox/stacking.c`, `openbox/config.h`, `openbox/config.c`, `data/rc.xml`, `data/rc.xsd`
- Test: `tests/margin/run.sh`; a contract case `margin_resizes` in `tests/contract/cases.c`

**Interfaces:**
- Produces: canvas layer `OB_CANVAS_GRIP`: a top-level canvas that shows nothing and takes input, in the windows' layer (X11: override-redirect InputOnly; wlroots: a fully transparent rect, so hit testing finds it)
- Produces: `ObFrame.grip` and its eight parts; `gint config_resize_margin`

- [ ] **Step 1: Failing tests** `run.sh`: dragging from 5 px outside each side and corner resizes by the distance dragged; 12 px outside does not; with margin 0, 5 px outside does not; a click 5 px outside a maximised, fullscreen, shaded, minimised, closed or fixed-size window reaches the window below; a window on top covers another's margin; two windows 8 px apart both keep their own edge clicks; `_NET_FRAME_EXTENTS` and `_NET_CLIENT_LIST_STACKING` do not change.
- [ ] **Step 2: Run; the resizes fail.**
- [ ] **Step 3: Implement the canvas** in both backends.
- [ ] **Step 4: Implement the frame part.** Shown only while the frame is visible, has `OB_FRAME_DECOR_GRIPS`, and is not maximised either way, fullscreen, shaded or being animated. `frame_context()` maps the parts to the LEFT, RIGHT, TOP, BOTTOM and corner contexts, so the existing mouse bindings apply. Corners reach `grip_width` along each side.
- [ ] **Step 5: Implement stacking.** Every place in `stacking.c` that hands windows to `ob_backend->restack` puts a client's grip right after its frame.
- [ ] **Step 6: Run** `tests/margin/run.sh $P`, `tests/contract/run.sh $P`, `tests/snap/run.sh $P`, `tests/shelf/run.sh $P`. Expected: no `not ok`.
- [ ] **Step 7: Commit** `feat(frame): resize by an invisible margin around the window`

### Task 3: Drag to the sides

**Files:**
- Modify: `openbox/snap-geometry.h`, `openbox/snap-geometry.c`, `openbox/snap.h`, `openbox/snap.c`, `openbox/moveresize.c`, `openbox/config.h`, `openbox/config.c`, `data/rc.xml`, `data/rc.xsd`
- Test: `tests/snap/geometry.c`, `tests/snap/edges.sh`; add the script to `tests/run.sh`

**Interfaces:**
- Produces: `const SnapCell *snap_edge_cell(const Rect *monitor, gint x, gint y, gint reach)`: the cell for a pointer there, or NULL
- Produces: `gboolean snap_drag_showing(void)`, true for the bar or a side preview; replaces `snap_bar_shown()` in `moveresize.c`; `gboolean config_snap_edges`

- [ ] **Step 1: Failing unit tests** on 1200x800: (0, 400) gives the left half, (1199, 400) the right half, (0, 100) and (0, 700) the left quarters, (600, 400) NULL; on 900x1400, (0, 300) gives the upper half and (899, 1000) the lower.
- [ ] **Step 2: Failing tests** `edges.sh`: dropped at the left edge, the frame is `8 8 588 784` within a cell of the terminal, as in `run.sh`; the four corners give quarters; Escape puts it back; dragged away it has its size again; `<edges>no` moves it plainly; a fixed-size window does not snap; a window that starts at the edge does not snap until the pointer has left it. With two monitors: crossing without stopping shows nothing and the window lands on the other one; resting 500 ms at the shared edge shows the preview, and dropping snaps to the monitor the pointer is on; reconfiguring while it shows leaves no preview.
- [ ] **Step 3: Run; they fail.**
- [ ] **Step 4: Implement.** Reach is 8 px on an outer edge and 24 px on a shared one (another monitor contains the point just past the edge at that height). Shared edges wait 300 ms with a GLib timeout, restarted when the pointer leaves the reach and removed in `snap_drag_end()`. A side wins over the bar where both apply. While a preview shows, the edge warp is cancelled, as it is for the bar.
- [ ] **Step 5: Run** `meson test`, `tests/snap/edges.sh $P`, `tests/snap/run.sh $P`, `tests/contract/run.sh $P`. Expected: no `not ok`.
- [ ] **Step 6: Commit** `feat(snap): halves and quarters by dragging to the sides`

### Task 4: Settings

**Files (`lumen-settings`):**
- Modify: `src/lumen_pages_look.py.in`, `src/lumen_pages_wm.py.in`, `src/lumen_previews.py.in`, `po/es.po`
- Test: `tests/settings/ui_test.py`

**Interfaces:**
- Consumes: `theme/buttonSize`, `resize/margin`, `snap/edges`

- [ ] **Step 1: Failing tests:** choosing Large writes `theme/buttonSize` 24, and Small 0; the slider writes `resize/margin`; the switch writes `snap/edges` no; a configuration without them shows Small, 8 and on.
- [ ] **Step 2: Run; they fail.**
- [ ] **Step 3: Implement.** Appearance, Window frames, above "Title bar buttons": "Button size" (Small, Medium, Large; «Tamaño de los botones»: Pequeño, Mediano, Grande), and the theme preview draws them at that size. Windows: "Fill half the monitor when a window is dragged to a side" («Ocupar media pantalla al arrastrar una ventana a un lado») under Snap layouts, and "Invisible margin to resize by (pixels)" («Margen invisible para redimensionar (píxeles)»), a slider from 0 to 32, under Moving and resizing.
- [ ] **Step 4: Run** `tests/settings/run.sh $P`. Expected: OK.
- [ ] **Step 5: Commit** `feat(settings): button size, resize margin and snapping to the sides`

### Task 5: Documentation, whole check and the user's desktop

**Files:** `docs/configuration.md` in a `feat/easier-windows` worktree of `lumen-session`

- [ ] **Step 1:** Document the three options where the snap layouts and fonts are.
- [ ] **Step 2:** Run all of `tests/run.sh` in both repositories, split into parallel parts. Expected: no failures beyond those of `origin/main`.
- [ ] **Step 3:** Take pictures of a window at the three sizes and look at them.
- [ ] **Step 4:** Compare the installed Lumen with `origin/main`, and tell the user what else installing would bring.
- [ ] **Step 5:** With the user's yes: back up the installed files and `rc.xml`, install, set `buttonSize` to 24, restart Lumen in place, and check that the open windows are still there.
- [ ] **Step 6:** With the user's yes: push the branches and open the pull requests, so CI builds the Wayland half.
