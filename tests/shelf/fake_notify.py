"""A notification server for the tests: fake_notify.py LOG. It writes what is
asked of it and takes commands on its input, on the last one shown:

  click ACTION     one of its buttons
  close REASON     1 it went from sight, 2 by hand
  slow on|off      answers a second later
  dnd on|off       what is shown goes from sight at once, as when it isn't to disturb
"""
import sys

from gi.repository import Gio, GLib

NAME, PATH = "org.freedesktop.Notifications", "/org/freedesktop/Notifications"
XML = """<node><interface name="org.freedesktop.Notifications">
<method name="Notify"><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/>
 <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/>
 <arg type="a{sv}" direction="in"/><arg type="i" direction="in"/><arg type="u" direction="out"/></method>
<method name="CloseNotification"><arg type="u" direction="in"/></method>
<signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
<signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
</interface></node>"""
bus = Gio.bus_get_sync(Gio.BusType.SESSION)
loop = GLib.MainLoop()
last, slow, dnd = 0, False, False


def log(*words):
    with open(sys.argv[1], "a") as f:
        print(*words, file=f)


def call(conn, sender, path, iface, method, args, inv):
    global last
    a = args.unpack()
    if method == "CloseNotification":
        log("close", a[0])
        inv.return_value(None)
        bus.emit_signal(None, PATH, NAME, "NotificationClosed", GLib.Variant("(uu)", (a[0], 3)))
        return
    if a[1]:
        nid = a[1]
    else:
        last += 1
        nid = last
    log("show", nid, "[%s]" % a[3], "[%s]" % a[4].replace("\n", "|"), "urgency=%d" % a[6]["urgency"],
        "for=%d" % a[7], ",".join(a[5][::2]) or "-")
    answer = GLib.Variant("(u)", (nid,))
    if slow:
        GLib.timeout_add(1000, lambda: inv.return_value(answer) and False)
    else:
        inv.return_value(answer)
    if dnd:
        GLib.idle_add(lambda: bus.emit_signal(None, PATH, NAME, "NotificationClosed",
                                              GLib.Variant("(uu)", (nid, 1))) and False)


def command(chan, cond):
    global slow, dnd
    line = sys.stdin.readline().split()
    if not line:
        loop.quit()
        return False
    if line[0] == "click":
        bus.emit_signal(None, PATH, NAME, "ActionInvoked", GLib.Variant("(us)", (last, line[1])))
        bus.emit_signal(None, PATH, NAME, "NotificationClosed", GLib.Variant("(uu)", (last, 2)))
    elif line[0] == "close":
        bus.emit_signal(None, PATH, NAME, "NotificationClosed", GLib.Variant("(uu)", (last, int(line[1]))))
    elif line[0] == "slow":
        slow = line[1] == "on"
    elif line[0] == "dnd":
        dnd = line[1] == "on"
    return True


bus.register_object(PATH, Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], call, None, None)
Gio.bus_own_name_on_connection(bus, NAME, 0, lambda *a: log("ready"), None)
GLib.io_add_watch(0, GLib.IO_IN | GLib.IO_HUP, command)
loop.run()
