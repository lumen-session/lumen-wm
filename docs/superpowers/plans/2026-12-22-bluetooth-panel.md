# Bluetooth panel: implementation plan

> For agentic workers: superpowers:executing-plans, task by task.

**Goal:** Bluetooth on the shelf, with its panel and pairing, without Blueman.
**Spec:** docs/superpowers/specs/2026-12-22-bluetooth-panel-design.md
**Stack:** C, GLib/GIO (GDBus), cairo; tests in bash, C and python3-gi.

## Constraints

- No synchronous call to the bus. No Xlib in the core files.
- Without BlueZ, an adapter or a system bus the shelf is as before.
- Tests use a bus of their own (`DBUS_SYSTEM_BUS_ADDRESS`), never the real one.
- `tests/shelf/volume.sh` stays at 44 of 44.

## Review focus

- BlueZ goes and comes back with the panel open: it closes, nothing stale stays.
- A device disappears while it is connecting or being paired.
- A name with newlines, markup, bad UTF-8 or 248 bytes: one plain, short line.
- The panel closes with a code pending: the request is rejected, not left.
- Two requests at once: the second one is rejected.

## Tasks

1. **A panel common to both.** `shelf.c`: `PanelKind { available, anchor,
   layout, draw, press, motion, release, key, closed }`; the volume is the first
   one. Test: `volume.sh` 44/44, unchanged.
2. **Rows and texts.** `bluetooth-panel.[ch]`, `tests/shelf/bluetooth-panel.c`:
   `bt_rows()` (paired first, then connected, then by name; never taller than
   max_h), `bt_row_at()`, `bt_label()`, `bt_error_text()`, `bt_code_key()`.
3. **The client.** `bluetooth.[ch]`: `bluetooth_startup(changed)`, `_shutdown`,
   `_present`, `_powered`, `_count`, `_nth`, `_set_powered`, `_toggle(path)`,
   `_pair(path)`, `_discover(on)`; `tests/shelf/fake_bluez.py`.
4. **The glyph.** `shelf.c`, `config.[ch]`, `data/rc.xml`: column, hit, zoom.
5. **The panel.** `shelf.c`; `tests/shelf/bluetooth.sh`.
6. **The agent.** Confirm, type and show codes; reject on close; tests for each.
7. **Around it.** `po/es.po`, `doc/shelf.md`, `meson.build`, `tests/run.sh`,
   sanitizers, the whole suite, and an independent review.
