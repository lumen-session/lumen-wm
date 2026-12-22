# Network panel: implementation plan

> For agentic workers: superpowers:executing-plans, task by task.

**Goal:** the cable and the Wi-Fi in one panel of the shelf.
**Spec:** docs/superpowers/specs/2026-12-22-network-panel-design.md

## Constraints

- Nothing waits for the bus. No new dependency. No password on a command line,
  in a log or kept in memory after it is used.
- The tests never reach the computer's NetworkManager nor change its network.
- `bluetooth*.sh` and `volume.sh` pass as they are.

## Review focus

- NetworkManager goes with the panel open, or while connecting.
- An SSID that isn't UTF-8, has control characters, or is empty (hidden).
- Two access points of the same name with other security.
- A saved network whose password changed; a new one with a wrong password.
- Another program connects or disconnects at the same time.

## Tasks

1. `sysbus.[ch]` out of `bluetooth.c`; the click guard out of its panel.
2. `network-panel.[ch]` and its unit tests.
3. `network.[ch]`, `fake_nm.py`, `network-client.sh`.
4. The glyph and the panel in `shelf.c`; `network.sh`; rtnetlink.
5. Translations, documentation, sanitizers, a real NetworkManager in a network
   namespace, and a review.
