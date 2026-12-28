# Glass Window Theme Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A "Glass" window theme that makes normal windows and dialogs translucent, with the compositor's blur, refraction and ripple behind them, on X11 and Wayland.

**Architecture:** The themerc carries `window.opacity`. `client_update_opacity` is the only place that decides a frame's opacity and whether it is "glass"; each backend applies both. On X11 the frame gets `_LUMEN_GLASS`, which one picom.conf rule blurs; on Wayland lumen-wm is the compositor and draws the glass itself.

**Tech Stack:** C (Openbox fork, Xlib, wlroots 0.18), Python/GTK 3 (Settings), meson.

**Spec:** `docs/superpowers/specs/2026-12-27-glass-theme-design.md`

## Where the code is

| Repository | Working copy | Base |
|---|---|---|
| lumen-wm | `/home/madkoding/src/lumen/worktrees/lumen-wm-glass` (branch `feat/glass-theme`) | `49c2d11a`: the Wayland effects are not in `main` yet |
| lumen-themes | new worktree `worktrees/lumen-themes-glass`, branch `feat/glass-theme` | `main` |
| lumen-compositor | new worktree, same branch name | `main` |
| lumen-common, lumen-settings | new worktrees, same branch name | **blocked**: see below |

The checkouts of lumen-common and lumen-settings under `lumen-session/components/` hold a lot of uncommitted work (Settings' tabs among it). Tasks 5 and 6 are written against that work. Do not start them until the user has said whether it gets committed first; never stash, commit or edit it.

## Global Constraints

- Theme name `Lumen-Glass`, shown as "Glass"; control label "Window opacity", 50-100 %, default 85 %.
- Only normal windows and dialogs. Menus, shelf and popups do not change.
- Fullscreen windows stay opaque.
- A window that sets its own opacity keeps it (and is not marked as glass).
- Any other theme: everything opaque, as today. Missing or out-of-range `window.opacity` means 100.
- New names: themerc key `window.opacity`, `RrTheme.window_opacity`, backend op `canvas_set_glass`, X11 property `_LUMEN_GLASS` (CARDINAL 1, on the frame), rule `{ match = "_LUMEN_GLASS"; blur-background = true; }`.
- Commits are semantic, ending `Co-Authored-By: Claude Sonnet 5.6 <noreply@anthropic.com>`.
- lumen-wm builds and tests with `. ~/.cache/lumen-wlroots-0.18/env.sh`, prefix under the scratchpad, never `/usr` or `/opt`. Graphical tests run outside the user's session (`systemd-run --user --scope` and their own D-Bus).

## Review Focus

1. A theme change or slider move with windows already open: they all follow (Task 2).
2. Leaving fullscreen: the window is glass again (Task 2).
3. A Wayland window that redraws, or has subsurfaces: it stays translucent (Task 3).
4. Turning "Window animations" off must not comment the glass rule out (Task 5).
5. A picom.conf with no `rules` list, or none at all: left untouched (Task 5).

---

### Task 1: The theme (lumen-themes)

**Files:** Create `themes/Lumen-Glass/openbox-3/themerc`; test `tests/themes.sh` (unchanged, covers it).

**Produces:** theme `Lumen-Glass` with `window.opacity: 85` and `border.width: 1`.

- [ ] Copy `themes/Lumen-Nord/openbox-3/themerc`; change the header comment; neutral dark glass colours (`#1d232c` title and menus, `#cfe3ff` accent and active border, `#eef4fb` text); add `window.opacity: 85` next to `border.width`.
- [ ] Run `meson setup build --prefix "$P" && meson install -C build && tests/run.sh "$P"` — passes; `$P/share/themes/Lumen-Glass/openbox-3/themerc` exists.
- [ ] Commit `feat(themes): add Glass, a translucent window theme`.

### Task 2: Deciding the opacity, and X11 (lumen-wm)

**Files:** Modify `obrender/theme.h`, `obrender/theme.c` (~:286), `openbox/client.c` (:1605, `client_fullscreen` :3034), `openbox/backend-events.c` (:153-169), `openbox/openbox.c` (:325-338), `openbox/backend.h` (~:697), `openbox/backend-x11.c` (:1644), `obt/prop.h`, `obt/prop.c`, `openbox/backend-wlr.c` / `backend-wlr-canvas.c` / `backend-wlr-int.h` (the op, storing the flag).
Test: `tests/contract/cases.c`, `driver.h`, `driver-x11.c`, `driver-wayland.c`; create `tests/contract/configs/glass.sed`, `tests/contract/themes/ContractGlass/openbox-3/themerc`; modify `tests/contract/run.sh` and `run-wayland.sh`.

Both cases are **X11 only**: the Wayland driver has no `CT_CAP_OPACITY`, so they SKIP there. Wayland is covered by `tests/wayland/glass.c` (Task 3).

**Produces:**
- `gint window_opacity;` in `RrTheme` (percent), `READ_INT("window.opacity", theme->window_opacity, 50, 100, 100)`.
- `void (*canvas_set_glass)(ObCanvasId frame, gboolean glass);`, stored on wlr as `gboolean glass_window;` in `WlrCanvas`.
- `int ct_window_marked_glass(ct_win *w);` (1 or 0; -1 in the Wayland driver).
- `void ct_reconfigure(void);` in both drivers (`cases.c` links with both); on X11 the `_OB_CONTROL` client message to the root, data 1, as `backend-x11.c:147` reads it. The runners export `CT_THEMES=$WORK/home/.themes`: the contract binary does not run with the test's HOME.

- [ ] **Write the failing cases**, registered with config `"glass"`. `glass.sed` is `s|<name>Clearlooks</name>|<name>ContractGlass</name>|`; the themerc is ContractCycle's with `window.opacity: 70`.

```c
#define NEAR(w, v) (ct_window_shown_opacity(w) > (v) - .01 && ct_window_shown_opacity(w) < (v) + .01)

/* A glass theme makes windows see-through, but for one that asks for its own
   and one that is fullscreen. */
static void glass_theme_windows(void)
{
    CT_REQUIRE(CT_CAP_OPACITY);
    ct_win *w = mapped(CT_WIN_NORMAL, "glass", SMALL);
    ct_win *d = mapped(CT_WIN_DIALOG, "glass dialog", SMALL);
    ct_win *dock = mapped(CT_WIN_DOCK, "glass dock", SMALL);

    CT_EVENTUALLY(NEAR(w, .70) && ct_window_marked_glass(w) == 1);
    CT_EVENTUALLY(NEAR(d, .70));
    ct_settle();
    CT_CHECK(ct_window_shown_opacity(dock) < 0);

    ct_window_set_opacity(w, 0.5);
    CT_EVENTUALLY(NEAR(w, .50) && ct_window_marked_glass(w) == 0);
    ct_window_set_opacity(w, -1);
    CT_EVENTUALLY(NEAR(w, .70));

    ct_request_state(w, CT_STATE_FULLSCREEN, true);
    CT_EVENTUALLY(ct_window_shown_opacity(w) < 0);
    ct_request_state(w, CT_STATE_FULLSCREEN, false);
    CT_EVENTUALLY(NEAR(w, .70) && ct_window_marked_glass(w) == 1);
    ct_window_destroy(dock);
    ct_window_destroy(d);
    ct_window_destroy(w);
}
```

  Add `glass_theme_reload`: with a window mapped under ContractGlass, rewrite `$CT_THEMES/ContractGlass/openbox-3/themerc` with `window.opacity: 60` (skip if unset, never touch `$HOME`), `ct_reconfigure()`, expect `NEAR(w, .60)`; restore the file. In the existing `opacity_follows_client`, nothing changes.
- [ ] `meson compile -C build && tests/contract/run.sh "$P" glass_theme_windows glass_theme_reload` — both FAIL.
- [ ] **Implement** `client_update_opacity`: glass when `!info.has_opacity && ob_rr_theme->window_opacity < 100 && (self->type == OB_CLIENT_TYPE_NORMAL || self->type == OB_CLIENT_TYPE_DIALOG) && !self->fullscreen`; opacity `window_opacity / 100.0 * 0xffffffffu`; then `canvas_set_opacity` and `canvas_set_glass`. Return early if `!self->frame`. Call it also at the end of `client_fullscreen`, after the two type re-reads in backend-events.c, and for every client in the reconfigure loop.
- [ ] Run the two cases and `tests/contract/run.sh "$P"` — all pass.
- [ ] Commit `feat(theme): window.opacity makes windows of a glass theme see-through`.

### Task 3: Translucency that lasts on Wayland (lumen-wm)

wlroots 0.18 sets a surface buffer's opacity back to 1 on each commit, `wlr_scene_rect`s ignore buffer opacity, and decoration painted later starts opaque. Today's `lw_canvas_set_opacity` also dims effect nodes it should not.

**Files:** Modify `openbox/backend-wlr-canvas.c` (:400-465, :531), `backend-wlr-surface.c` (`surface_commit` :316), `backend-wlr-xwayland.c` (:700), `backend-wlr-effects.c` (`lw_effects_before` :3605); create `tests/wayland/glass.c`; modify `backend-wlr-outputs.c` (:991), `tests/wayland/run.sh`, `meson.build`.

**Consumes:** `canvas_set_opacity`, `glass_window`.
**Produces:** `void lw_frame_apply_opacity(WlrCanvas *frame);` — idempotent; applies the frame's opacity to client surface buffers (not popup trees) and to decoration pictures; never to dim, shadow, glass or corner nodes. It recurses through the child canvases. `WlrCanvas` keeps each fill's unscaled argb; `lw_canvas_fill`, `place_border` and this function all compute rect colours from it. `lw_canvas_present` takes the opacity from the root canvas (walk `c->parent`) when it creates a picture, since frames are painted after the opacity is set.

A frame's target of 1 leaves buffers at 1 **or** `SOLID` (0.9999, the rounded-corner trick, effects.c:83 and :1935) alone; writing 1 over `SOLID` repaints every output for ever.

- [ ] **Write the failing test** `tests/wayland/glass.c` (uses `client.h`: an opaque red window, a blue one over it, pixels read by screencopy). `run.sh` has no theme or picom.conf today: for this test it copies `tests/contract/themes` to `$WORK/home/.themes`, builds an rc.xml with `configs/glass.sed` as `CONFIG`, writes `$WORK/home/.config/picom/picom.conf` with `blur-method = "none";`, and restores all after. Checks, each with `ok()`:
  - a pixel inside the blue window has red > 40 and blue > 100 ("seen through");
  - still so after three more commits of the blue window;
  - still so for a pixel of a subsurface of it, after that subsurface commits;
  - fullscreen: red == 0; back: red > 40;
  - an `xdg_popup` of it: red == 0;
  - a pixel of its title bar is seen through too, for a window that never redraws;
  - after the themerc goes to `window.opacity: 60` and `SIGUSR2` reconfigures, red rises (the open window follows);
  - with `configs/glass.sed` off and rounded corners on, an idle opaque window stops producing frames.
- [ ] Register it in `run.sh`; `tests/wayland/run.sh "$P"` — the commit checks FAIL.
- [ ] **Implement** `lw_frame_apply_opacity`, called from `lw_canvas_set_opacity`, both commit handlers and, for subsurfaces, `output_frame` before `lw_effects_before` (which is an empty stub without GLES2). Call `wlr_scene_buffer_set_opacity` only when the value differs, or it repaints for ever. Keep it outside the GLES2 guard.
- [ ] `tests/wayland/run.sh "$P"` and `tests/contract/run-wayland.sh "$P"` — pass (`glass_theme_*` SKIP on Wayland).
- [ ] Commit `fix(wayland): a frame's opacity outlasts its commits`.

### Task 4: Glass behind marked windows on Wayland (lumen-wm)

**Files:** Modify `openbox/backend-wlr-effects.c` (`glass_client` :1568, frame branch of `lw_dress` :2282, `glass_of` :3104), `backend-wlr-canvas.c` (the flag dresses the canvas again); test `tests/wayland/glass.c`.

**Consumes:** `glass_window`.

- [ ] **Add the failing check:** with `blur-method = "dual_kawase"`, `WLR_RENDERER=gles2` (skip where unavailable, as the effects tests do), red/green one-pixel stripes behind: inside the blue window adjacent pixels differ by less than 20 ("blurred"), also in the title bar.
- [ ] Run — FAILS (stripes sharp).
- [ ] **Implement:** when the frame is marked, not fullscreen and `has_glass()`, `c->glass` covers the whole frame, at the bottom of `c->tree`, with the corner radius, and `glass_client` puts none of its own. Windows that draw their own shadow (`draws_own`) keep glass on their visible box only. `glass_of` returns the frame's glass too, so silk and dust pictures keep the blur.
- [ ] Run all of `tests/wayland/run.sh "$P"` — passes. Screenshot a session with a dragged and a closing window to check silk and dust by eye.
- [ ] Commit `feat(wayland): glass behind the windows of a glass theme`.

### Task 4b: No blur around client-side shadows on X11 (lumen-compositor)

GTK header-bar windows have transparent margins for their shadow. The compositor blurs a translucent window's whole bounding shape (`command_for_blur`, `src/renderer/command_builder.c`), so glass would show as a blurred rectangle around them.

**Files:** Modify `src/renderer/command_builder.c` (and `src/wm/win.c` if the client's extents are not already kept); test in the repository's own suite (`tests/`).

**Consumes:** `_LUMEN_GLASS` on the frame, `_GTK_FRAME_EXTENTS` on the client.

- [ ] Failing test: in Xvfb, a marked window with `_GTK_FRAME_EXTENTS` of 20 px and transparent margins over one-pixel stripes: the stripes in the margin stay sharp, inside they blur.
- [ ] Implement: for windows with `_LUMEN_GLASS`, intersect the blur mask with the window's box minus those extents. Other windows are untouched.
- [ ] Repository tests pass; commit `fix(glass): no blur in the shadow margins of glass windows`.

### Task 5: The picom rule (lumen-common) — blocked, see above

**Files:** Modify `src/lumen_system.py.in` (class `Picom`), `tests/settings/system_test.py`.

**Produces:** `Picom.add_glass_rule() -> None`; `themerc_opacity(dirs, name) -> int | None`; `set_themerc_opacity(dirs, name, percent) -> None` (rewrites an existing `window.opacity:` line of that theme only).

- [ ] **Write the failing tests:**

```python
RULE = '{ match = "_LUMEN_GLASS"; blur-background = true; }'

def test_glass_rule(self):
    path = self.file("picom.conf", PICOM)
    ls.Picom(path).add_glass_rule()
    ls.Picom(path).add_glass_rule()
    text = self.read(path)
    self.assertEqual(text.count(RULE), 1)
    self.assertLess(text.index(RULE), text.index("# ---- Animations"))
    ls.Picom(path).set_animations(False)
    self.assertNotIn("lumen-off", self.read(path).split(RULE)[0])

def test_glass_rule_needs_a_list(self):
    path = self.file("plain.conf", "corner-radius = 10;\n")
    ls.Picom(path).add_glass_rule()
    self.assertEqual(self.read(path), "corner-radius = 10;\n")
    ls.Picom(path + ".none").add_glass_rule()
    self.assertFalse(os.path.exists(path + ".none"))

def test_themerc_opacity(self):
    self.file("t/Lumen-G/openbox-3/themerc", "window.opacity: 85\n")
    dirs = [self.dir + "/t"]
    self.assertEqual(ls.themerc_opacity(dirs, "Lumen-G"), 85)
    ls.set_themerc_opacity(dirs, "Lumen-G", 60)
    self.assertEqual(ls.themerc_opacity(dirs, "Lumen-G"), 60)
    self.assertIsNone(ls.themerc_opacity(dirs, "Missing"))
```

- [ ] `python3 -B tests/settings/system_test.py` — FAIL (no attribute).
- [ ] **Implement.** The rule goes after every `blur-background = false` rule (last match wins): before `  # ---- Animations`, else before the closing `);` of `rules`, with the list's commas kept valid. Check the result with `lumen-compositor --config FILE --diagnostics`.
- [ ] Tests pass; commit `feat(picom): a rule that blurs behind glass windows`.

### Task 6: Settings (lumen-settings) — blocked, see above

**Files:** Modify `src/lumen_pages_look.py.in` (`theme_tab`, `choose`), `po/es.po`, `tests/settings/ui_test.py`, `tests/settings/wayland_test.py`.

**Consumes:** Task 5's three functions; `Compositor.noting` for undo.
**Produces:** widget `look:glass-opacity` (not `look:window-opacity`, which is taken).

- [ ] **Failing UI test:** choosing `theme:Lumen-Glass` sets `theme/name`, reveals `look:glass-opacity` at 85 and adds the rule to picom.conf; moving it to 60 writes `window.opacity: 60` to `~/.themes/Lumen-Glass/openbox-3/themerc`; choosing `theme:Lumen-Nord` hides it; Undo restores themerc and picom.conf, and schedules a reconfigure also when only the slider was moved with Glass already chosen.
- [ ] `tests/settings/run.sh "$P"` — FAIL.
- [ ] **Implement:** a `Group` under the theme swatches, revealed when `themerc_opacity(...)` is not None; slider "Window opacity" 50-100; in the slider's callback, first copy the theme to `~/.themes` (as `set_border` does), then `before = sysm._read(path)`, `set_themerc_opacity(THEME_DIRS[:2], name, v)`, `app.wrote(path, before, sysm._read(path))`, `app.others["glass-opacity"] = app.changed` (Undo restores files but does not reconfigure by itself), `app.changed()`. `choose()` calls `add_glass_rule` through `noting` before the reconfigure. Spanish: "Opacidad de las ventanas".
- [ ] Tests pass on X11 and `run-wayland.sh`; commit `feat(settings): the Glass theme and its window opacity`.

### Task 7: See it work

- [ ] Install all five into one prefix; in an Xvfb session with lumen-compositor and in a headless gles2 Wayland one, choose Glass over a detailed wallpaper and screenshot: a window, a header-bar (GTK) app, a dialog, a fullscreen window, a menu. Show the user the pictures.
- [ ] Add a line about Glass to lumen-wm's `CHANGELOG.md`/docs; commit `docs: the Glass theme`.
