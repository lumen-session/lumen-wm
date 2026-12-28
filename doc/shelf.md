# Shelf

An optional bar drawn by Lumen itself: two rounded islands held 16 px off
the bottom edge, centred on the primary monitor. Its look follows
[LumaUI](https://hub.simplyluma.com/developer/agents/design-with-lumaui.md): content in islands, colours from a few tokens
(body, text, hover, accent) with one accent, and text kept at 4.5:1 contrast or
better.

- **Dock island**: an applications tile (opens `root-menu`), a rule, then one
  40 px tile per window. Left click activates or minimises, right click opens
  the client menu. A bar under the tile marks the focused window.
- **Status island**: time, date, and wifi, Bluetooth, volume and power glyphs. Wifi, volume
  and battery show a percentage by default (NetworkManager, the sound server,
  sysfs). Without a wireless card the wifi glyph is left out, unless `<network>`
  has a `<list>`.
  Before them, the applications' status icons (StatusNotifierItem).
  With a network cable connected, its download and upload rates.

  A click on the time or the date opens the month, with the events of a day and the
  alarms under it. The
  arrows, the wheel and the arrow keys go to other months, the title comes back to
  today. *New alarm* is for the day that was clicked, or for the next time that it is
  that hour: once, or every week on the days that are chosen. The hour is typed, or
  set with the arrows and the wheel. A click on an alarm changes or deletes it. The
  days with an alarm of their own have a dot, and those of weekly ones a faint one.

  An alarm rings with a notification that waits for an answer, also in *do not
  disturb*, and a sound that is repeated for five minutes. *Snooze* is for ten
  minutes. The panel can answer too, if nothing shows notifications. It needs
  the computer to be on and the session open: those that were missed are told of
  afterwards. The sound is `alarm-clock-elapsed` of the `freedesktop` sound theme,
  played with `paplay`, `pw-play` or `canberra-gtk-play`: one's own goes in
  `~/.local/share/sounds/freedesktop/stereo/alarm-clock-elapsed.oga`. The alarms are
  in `~/.local/share/lumen/alarms.ini`. A second Lumen of the same person, on another
  screen, has the same ones: one of the two rings, and either answers.

  A click on a day shows its events, and a dot marks the days that have any. *New
  event*, or a double click on the day, makes one: all day or from an hour to another,
  for once or every week, month or year, with a reminder or none. A click on an event
  changes or deletes it, on all of its days when it repeats. The 31st of a month that
  has none is its last day. The reminder is a notification and one sound
  (`complete`, played as that of the alarms), without the sound in *do not disturb*;
  one that couldn't be shown in its time is shown afterwards. The events are in
  `~/.local/share/lumen/events.ini`, and aren't shared with any other calendar:

  ```ini
  [event 1]
  date=2026-12-24
  start=16:00
  end=17:00
  repeat=year
  remind=10
  name=Dentist
  ```

  Without `start` it is all day; `repeat` is `week`, `month` or `year`; `remind` is in
  minutes before, or before 9:00 for one that is all day. What can't be read there,
  and comments, are kept in `events.ini.bad` when Lumen writes the file.


  The volume comes from the sound server (PipeWire or PulseAudio, through
  libpulse) and follows it at once: a copy of the glyph grows out of it when the
  volume goes up, and falls into it when it goes down. The wheel steps 5 %, the
  middle button mutes, and a click opens a panel with the level, the mute and
  the default device of the output and of the microphone. A `<volume>` section
  in `rc.xml` replaces all that with its commands and a plain menu; they also
  serve, with `wpctl` or `pactl`, while no server answers or when Lumen is
  built with `-Daudio=disabled`.

  Bluetooth shows on a machine with an adapter, straight from BlueZ: no other
  program is needed. The glyph is crossed out when it is off, has a dot while a
  device is connected, and zooms when one comes or goes. A click opens a panel
  with the switch and the devices: a click on one connects or disconnects it, and
  *Look for devices* lists the new ones, to pair them. The codes are confirmed or
  typed right there; closing the panel refuses them. When a device asks to pair on
  its own the glyph beats, and a click shows what it asks. Forgetting a device is
  in `lumen-settings bluetooth`; sending files is not done.
  `<bluetooth>no</bluetooth>` hides it all.

  The network comes from NetworkManager, over the system bus. The wifi glyph has
  as many waves as the signal, is crossed out when it is off, and zooms when it
  connects or disconnects. A click on it, or on the cable's, opens a panel with
  the switch, the networks around, and the speed and the address of what is
  connected. A click on a network connects or disconnects it; the password of a
  new one is typed right there, and goes to NetworkManager without passing by a
  command line. While it connects, another click gives up; when it fails the row
  says why, and nothing of a new network is kept. A saved one that failed asks for
  its password, and with nothing typed tries the one it has; a new one replaces it
  only if it connects. Those that need more than a
  password, hidden ones, and forgetting one are for `nm-connection-editor`, which
  the panel opens when it is installed. Without NetworkManager the panel only
  informs, and touches nothing. A `<network>` section in `rc.xml` replaces all of
  the wifi with its commands and a plain menu.

Enable it in `rc.xml`:

```xml
<shelf>
  <enabled>yes</enabled>
  <material>theme</material>  <!-- theme (the window theme's colours) | dark | light -->
  <font></font>  <!-- empty = the system sans (fontconfig); or a family -->
  <colors><!-- optional #rrggbb overrides: body, text, hover, accent --></colors>
</shelf>
```

### Pinned applications

`<pins>` lists applications that stay in the dock whether or not they are
running, in order, before the windows nobody pinned:

```xml
<shelf>
  <iconTheme>Lucide</iconTheme>
  <pins>
    <pin>
      <name>Files</name>
      <icon>system-file-manager</icon>  <!-- a bare name, or a file path -->
      <command>pcmanfm</command>
      <class>Pcmanfm</class>            <!-- WM_CLASS or name; default: the command's first word -->
    </pin>
  </pins>
</shelf>
```

A bare icon name is searched in `$XDG_DATA_DIRS/icons/<iconTheme>/{scalable,
48x48, 64x64, 32x32, small}/*/<name>.{svg,png}`. A click on a pin that is not
running starts its command; on a running one it focuses its window (or
minimises it when it has the focus). The running mark is drawn only while a
window of the pin's class is open.

### Applications that start

An application that was started and has no window yet hops: its pin does, or
else the tile of a window that it has open, or else a tile of its own with its
icon, after the others (three of those at most). It ends when a new window of
it shows, when its command fails, or after about ten seconds (half a minute for
a pin). A click on a pin that hops doesn't start it again, unless its command
ended three seconds ago or more. The shelf knows of:

- a click on a pin, "New window" in a tile's menu and the settings that its
  panels open;
- the `Execute` action, of a key or of a menu, when its command is a pin's or
  begins as the `Exec` of an installed desktop file does. Commands without a
  window (rofi, lumen-shot...) are left out;
- what other programs start, as the start menu and the file manager do: GIO
  says so on the session bus (the signal `Launched` of
  `org.gtk.gio.DesktopAppInfo`). Not in the first ten seconds of the session,
  until the user starts something, nor the desktop files of an `autostart`
  folder or those with `NoDisplay`.

A new window is of the application when its class or name is the desktop file's
`StartupWMClass` or its name, when it has the startup id, or when it is of the
process that was started. The first tile looks pressed from the click until the
`<launcher>` shows its window, a second and a half at most.

### Media and weather islands

`<media>` and `<weather>` add two islands between the dock and the clock, each
filled by a command and hidden while it prints nothing.

```xml
<media>
  <command>kitty-shelf-media</command>
  <previous>playerctl previous</previous>
  <toggle>playerctl play-pause</toggle>
  <next>playerctl next</next>
  <interval>3</interval>   <!-- seconds; default 3 -->
</media>
<weather>
  <command>kitty-shelf-weather</command>
  <interval>900</interval> <!-- seconds; default 900 -->
</weather>
```

The media command prints four lines: `Playing` or `Paused`, the title, the
artist and a path to the cover (a file; empty for none). The island shows the
cover, the title over the artist and three round buttons that run `<previous>`,
`<toggle>` and `<next>` (and refresh the island right after).

The weather command prints the temperature, the sky, then up to three lines
`day|temperature|glyph` with glyph one of `sun`, `cloud`, `cloud-sun`, `rain`,
`snow`, `storm`, `fog`:

```
59°
Light rain
Fri|74°|cloud-sun
Sat|69°|sun
Sun|67°|cloud
```

Commands run asynchronously (a slow one never stalls the window manager) and
only one run of each is in flight at a time.

### Usage island

`<usage><enabled>yes</enabled></usage>` adds an island with a ring for each limit of the Claude plan (5 hours and 7
days), which closes as it is used, and the time until it starts again. The numbers are Claude Code's own, told by
`lumen-claude-usage` as its status line. With the island on, the shelf runs `lumen-claude-usage --setup` when it reads
its configuration, so each user's Claude Code is connected without doing anything: only if they have it
(`$CLAUDE_CONFIG_DIR`, else `~/.claude`) and have no status line of their own, and nothing else in its `settings.json`
changes. A `claude` run as root inside a user's desktop is root's, not the user's.

They only change while Claude Code runs (their card says how old they are), and are there with a Pro, Max or Ultra plan. A
`<command>` of your own, run every `<interval>` seconds (10), replaces the file: it prints when it was told, in seconds
since 1970, then up to three lines `label|percent|when it starts again`. Test: `tests/shelf/usage.sh $PREFIX`.

### Kitty's island

`<kitty><enabled>yes</enabled></kitty>` adds an island with Kitty's face between the dock and the clock. Unlike the
media and weather islands it is not filled by a command: the shelf watches the name `org.lumen.Kitty` on the
session bus and reads its `State` and `Face` properties (source in `openbox/shelf_kitty.c`). Every call is
asynchronous and gives up after two seconds, so a Kitty that hangs never stalls the window manager. A click calls
`ToggleBubble(x, y, w, h)` with the island's rectangle on the screen; a right click opens a menu whose entries run
`gdbus call` for `Stop` and `Quit`. The island is as wide as the longest face, so it does not jump while she
changes it. Test: `tests/shelf/kitty.sh $PREFIX`, with a stand-in for Kitty (`tests/shelf/fake_kitty.py`).

The shelf takes its height from the work area (a bottom strut), is hidden
while a fullscreen window has focus, and needs cairo and pangocairo to build.

## Without a compositor

Rounded corners and the soft shadow need alpha. When a compositing manager owns
`_NET_WM_CM_S<n>` the shelf uses a 32-bit window. Otherwise it reads the
wallpaper under itself once at start-up (and whenever the row changes width)
and paints the islands over that picture, so it looks the same on a plain X
server. A wallpaper that changes afterwards shows through only after the next
restart or reconfigure.

## Measurements

40 px tiles, 8 px apart, 8 px island padding (56 px high), 16 px radius,
material `#21252b` (dark) or `#eceef1` (light), or the theme's menu colours (`theme`), 1 px stroke, shadows
`0 3px 8px` and `0 22px 52px -15px`, 18x3 running mark, text in the font of
your fontconfig default unless `<font>` names a family (21 px time, 11 px date).
