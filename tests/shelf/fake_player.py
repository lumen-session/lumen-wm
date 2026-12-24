#!/usr/bin/env python3
"""A player for the tests, on the session bus, with the name of its argument.

  fake_player.py NAME [list] <commands >what it was asked

Its commands, a line at a time (a + is a space):
  track N          the Nth of TRACKS plays
  status Playing|Paused|Stopped
  seek SECONDS     somebody took it there
  tracks A B C...  its list is another
  hang on|off      it answers nothing
  die
"""
import os
import sys
from gi.repository import Gio, GLib

NAME, HAS_LIST = sys.argv[1], "list" in sys.argv[2:]
PATH = "/org/mpris/MediaPlayer2"
PLAYER, LIST = "org.mpris.MediaPlayer2.Player", "org.mpris.MediaPlayer2.TrackList"
XML = """<node><interface name="org.mpris.MediaPlayer2.Player">
<method name="Next"/><method name="Previous"/><method name="PlayPause"/>
<signal name="Seeked"><arg type="x"/></signal>
<property name="PlaybackStatus" type="s" access="read"/>
<property name="Metadata" type="a{sv}" access="read"/>
<property name="Position" type="x" access="read"/>
<property name="Shuffle" type="b" access="read"/>
</interface>%s</node>""" % ("""<interface name="org.mpris.MediaPlayer2.TrackList">
<method name="GetTracksMetadata"><arg type="ao" direction="in"/><arg type="aa{sv}" direction="out"/></method>
<method name="GoTo"><arg type="o" direction="in"/></method>
<signal name="TrackListReplaced"><arg type="ao"/><arg type="o"/></signal>
<property name="Tracks" type="ao" access="read"/>
</interface>""" if HAS_LIST else "")

loop = GLib.MainLoop()
bus = Gio.bus_get_sync(Gio.BusType.SESSION)
S = {"tracks": ["One", "Two", "Three", "Four"], "at": 0, "status": "Playing", "pos": 65, "hang": False}
held = []


def log(*a):
    print(*a, flush=True)


def ident(i):
    return "/t/%d" % i


def meta(i):
    title = S["tracks"][i]
    m = {"mpris:trackid": GLib.Variant("o", ident(i)), "mpris:length": GLib.Variant("x", 225 * 10**6),
         "xesam:url": GLib.Variant("s", "file:///m/%s" % title.lower().replace(" ", "%20") + ".ogg")}
    if not title.startswith("-"):
        m["xesam:title"] = GLib.Variant("s", title)
        m["xesam:artist"] = GLib.Variant("as", ["Band", "Friend"])
        m["xesam:album"] = GLib.Variant("s", "Record")
    return m


def value(iface, prop):
    return {"PlaybackStatus": lambda: GLib.Variant("s", S["status"]),
            "Metadata": lambda: GLib.Variant("a{sv}", meta(S["at"])),
            "Position": lambda: GLib.Variant("x", S["pos"] * 10**6),
            "Shuffle": lambda: GLib.Variant("b", False),
            "Tracks": lambda: GLib.Variant("ao", [ident(i) for i in range(len(S["tracks"]))])}[prop]()


def props_filter(c, msg, incoming):
    if S["hang"] and incoming and msg.get_message_type() == Gio.DBusMessageType.METHOD_CALL:
        held.append(msg)
        return None
    return msg


def changed(*names):
    bus.emit_signal(None, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                    GLib.Variant("(sa{sv}as)", (PLAYER, {n: value(PLAYER, n) for n in names}, [])))


def method(c, sender, path, iface, name, args, inv):
    log(name, *([str(a) for a in args.unpack()] if name == "GoTo" else []))
    if name == "GetTracksMetadata":
        ids = args.unpack()[0]
        inv.return_value(GLib.Variant("(aa{sv})", ([meta(int(i.split("/")[-1])) for i in ids],)))
        return
    if name == "GoTo":
        go(int(args.unpack()[0].split("/")[-1]))
    elif name in ("Next", "Previous"):
        go(S["at"] + (1 if name == "Next" else -1))
    else:
        S["status"] = "Paused" if S["status"] == "Playing" else "Playing"
        changed("PlaybackStatus")
    inv.return_value(None)


def go(i):
    S["at"], S["pos"] = i % len(S["tracks"]), 0
    changed("Metadata")


def told(ch, cond):
    got = os.read(0, 4096).decode()
    if not got:
        loop.quit()
        return False
    for line in got.splitlines():
        do(line)
    return True


def do(line):
    w = [x.replace("+", " ") for x in line.split()]
    if w[0] == "track":
        go(int(w[1]))
    elif w[0] == "status":
        S["status"] = w[1]
        changed("PlaybackStatus")
    elif w[0] == "seek":
        S["pos"] = int(w[1])
        bus.emit_signal(None, PATH, PLAYER, "Seeked", GLib.Variant("(x)", (S["pos"] * 10**6,)))
    elif w[0] == "tracks":
        S["tracks"] = w[1:]
        bus.emit_signal(None, PATH, LIST, "TrackListReplaced",
                        GLib.Variant("(aoo)", ([ident(i) for i in range(len(w) - 1)], ident(S["at"]))))
    elif w[0] == "hang":
        S["hang"] = w[1] == "on"
    elif w[0] == "die":
        loop.quit()
    log("did", *w)


bus.add_filter(props_filter)
for i in Gio.DBusNodeInfo.new_for_xml(XML).interfaces:
    bus.register_object(PATH, i, method, lambda c, s, p, i, n: value(i, n), None)
Gio.bus_own_name_on_connection(bus, NAME, Gio.BusNameOwnerFlags.NONE, lambda *a: log("ready"), None)
GLib.io_add_watch(GLib.IOChannel.unix_new(0), GLib.PRIORITY_DEFAULT, GLib.IOCondition.IN | GLib.IOCondition.HUP, told)
loop.run()
