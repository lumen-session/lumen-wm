# Bluetooth on the shelf

Approved on 2026-12-22, as the first of two deliveries. The second, the network
and Wi-Fi panel, gets its own design.

## Why

The volume answers at once and is handled from its panel. Bluetooth has nothing
on the shelf: its icon is Blueman's, which also answers the pairing codes. The
aim is to need no other program for Bluetooth.

## What it does

- A glyph of its own, before the volume: off (crossed out, faint), on, or
  connected (accent dot). Without an adapter there is no glyph. It zooms, as the
  volume does, outwards when a device connects and inwards when one goes.
- Left or right click opens the panel:

      Bluetooth               [ o]
      Headphones   80%   Connected
      Gamepad              Connect
      ----------------------------
      Look for devices...
      Bluetooth settings...

- A click on a paired device connects or disconnects it. While it is under way
  it says so; when it fails the row says why, in words.
- Looking for devices lasts 30 s, or until the panel closes. New ones with a
  name show under the paired ones; a click pairs, trusts and connects.
- Codes are answered in the panel: confirm a number, type a code, or read the
  one to type on the device. Escape, or closing the panel, rejects.
- A device that asks on its own does not open the panel, which would take the
  keyboard from who is typing: the glyph beats, and a click on it shows what is
  asked. No key accepts it, only a click.

## Limits

- Forgetting a device stays in lumen-settings.
- No file transfer. Blueman does that; removing Blueman loses it.
- Blueman is not uninstalled or stopped by any of this.

## How

- `openbox/bluetooth.[ch]`: a GDBus client of BlueZ on the system bus, through
  ObjectManager. Everything is asynchronous: the window manager never waits.
- The agent is registered with `KeyboardDisplay`. BlueZ uses the agent of whoever
  starts the pairing, so ours answers what the panel starts, next to Blueman's.
  It also offers itself as the default one: without Blueman nobody else would
  answer the devices that ask on their own. Blueman, started later, comes first
  while it is there.
- `openbox/bluetooth-panel.[ch]`: rows and texts, without a window or a bus.
- The window, the grabs and the closing of the volume's panel become common to
  both, in `shelf.c`.
- `<bluetooth>` in `<shelf>`, yes when the shelf is on, as `<lan>`.

## Approaches

1. **BlueZ over D-Bus (chosen).** Follows changes at once and answers codes.
2. `bluetoothctl` commands, as lumen-settings does: polling, and no codes.
3. libbluetooth or Blueman's own service: another dependency, for no gain.

## Safety

Names come from strangers' devices: they are plain text, valid UTF-8, one line,
shortened. A pairing is only accepted by a click or a typed code; requests for a
device other than the one being paired are rejected unless the user is asked. A
click counts only for what has been in its place for 0.6 s: rows move while
devices are found, and a question may take another's place. A paired device that
isn't trusted asks before it uses the computer, unless it was connected from
here.
