# The network on the shelf

Approved on 2026-12-22, the second delivery after Bluetooth.

## Why

The Wi-Fi menu showed a list read every 10 s with `nmcli`, said nothing when a
connection failed, and needed another program to ask for the password, which then
went on a command line. It should answer at once and be handled from the shelf.

## What it does

- One panel for the cable and the Wi-Fi, from either glyph:

      Wi-Fi                   [ o]
      Home   (lock)  Connected
      Neighbour (lock)
      ----------------------------
      Cable (enp6s0)     1000 Mb/s
      Address         192.168.1.20
      ----------------------------
      Network settings...

- The networks follow NetworkManager, and are looked for while the panel is open.
  They keep their place meanwhile: the new ones go last.
- A click connects or disconnects. A new network with a password asks for it in
  the panel. It says that it is connecting, and why it failed. A profile made for
  a password that was wrong is not kept.
- The glyph has as many waves as the signal, is crossed out when off, and zooms
  when it connects or disconnects.
- Without NetworkManager the panel only informs: it never touches the network.
- A `<network>` section in `rc.xml` keeps its commands and its menu.

## Limits

- Networks that need more than a password (enterprise) and hidden ones: with the
  network settings, when nm-connection-editor is there. Forgetting one, too.
- The Wi-Fi is tried against a NetworkManager of the tests' own, not a card.

## How

- `openbox/sysbus.[ch]`: a service of the system bus and its objects, followed.
  Common to BlueZ's client and this one.
- `openbox/network.[ch]`: NetworkManager's Wi-Fi, over that. The password goes in
  the message on the bus, never on a command line.
- `openbox/network-panel.[ch]`: rows and texts, without a window or a bus.
- The guard against clicks on what just moved becomes common to the panels.
- The cable: sysfs, as until now, but read when the kernel says that a link or an
  address changed (rtnetlink).

## Approaches

1. **NetworkManager over D-Bus (chosen).** What every distribution Lumen is
   packaged for uses; follows changes, and says why something fails.
2. `nmcli monitor`: text to parse, and the password on a command line.
3. libnm: a new dependency, and parts of it wait for the bus.
