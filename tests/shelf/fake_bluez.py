#!/usr/bin/env python3
"""A BlueZ for the tests, on the bus of DBUS_SYSTEM_BUS_ADDRESS.

It is told what to do on its standard input, a line at a time:

  add NAME [key=value...]      a device: paired, connected, battery, icon,
                               addr, noname, connect=ok|slow|link:<message>|<message>,
                               (link: it fails with the link up, as a profile does)
                               pair=ok|confirm:N|passkey:N|pin:S|show:N|
                               showpin:S|<error name>
  set NAME key=value...        change it
  del NAME                     remove it
  adapter off|on               remove the adapter, or bring it back
  power on|off                 as another program would
  power-error MESSAGE          what switching it says from now on
  ask NAME confirm:N|service   a device asks on its own
  slow-search MS               how long starting to look for devices takes
  adapter2 on|off              another adapter, that is off
  cancel                       take back what was asked
  typed NAME N                 N digits were typed on the device
  die                          leave the bus

What the clients ask is written to the file named as the argument.
"""
import os
import sys
from gi.repository import Gio, GLib

LOG = open(sys.argv[1], "a", buffering=1)
HCI = "/org/bluez/hci0"
XML = """<node>
<interface name="org.freedesktop.DBus.ObjectManager">
 <method name="GetManagedObjects"><arg direction="out" type="a{oa{sa{sv}}}"/></method>
 <signal name="InterfacesAdded"><arg type="o"/><arg type="a{sa{sv}}"/></signal>
 <signal name="InterfacesRemoved"><arg type="o"/><arg type="as"/></signal>
</interface>
<interface name="org.bluez.AgentManager1">
 <method name="RegisterAgent"><arg direction="in" type="o"/><arg direction="in" type="s"/></method>
 <method name="UnregisterAgent"><arg direction="in" type="o"/></method>
 <method name="RequestDefaultAgent"><arg direction="in" type="o"/></method>
</interface>
<interface name="org.bluez.Adapter1">
 <method name="StartDiscovery"/><method name="StopDiscovery"/>
 <method name="RemoveDevice"><arg direction="in" type="o"/></method>
</interface>
<interface name="org.bluez.Device1">
 <method name="Connect"/><method name="Disconnect"/>
 <method name="Pair"/><method name="CancelPairing"/>
</interface>
<interface name="org.freedesktop.DBus.Properties">
 <method name="Get"><arg direction="in" type="s"/><arg direction="in" type="s"/><arg direction="out" type="v"/></method>
 <method name="GetAll"><arg direction="in" type="s"/><arg direction="out" type="a{sv}"/></method>
 <method name="Set"><arg direction="in" type="s"/><arg direction="in" type="s"/><arg direction="in" type="v"/></method>
 <signal name="PropertiesChanged"><arg type="s"/><arg type="a{sv}"/><arg type="as"/></signal>
</interface>
</node>"""
IFACES = {i.name: i for i in Gio.DBusNodeInfo.new_for_xml(XML).interfaces}
loop = GLib.MainLoop()


class World:
    bus = None
    powered = True
    adapter = True
    power_error = None
    devices = {}        # name: dict
    agents = {}         # sender: path
    default = None
    asked = None        # what waits for an agent: (sender, path)
    registered = {}
    discovering = False
    added = 0
    search_ms = 0
    starting = False
    rest = b""


W = World()


def log(*what):
    print(*what, file=LOG)


def v(value):
    if isinstance(value, bool):
        return GLib.Variant("b", value)
    if isinstance(value, bytes):
        return GLib.Variant("y", value[0])
    return GLib.Variant("s", value)


def adapter_props():
    return {"Powered": v(W.powered), "Address": v("00:00:00:00:00:01"),
            "Discovering": v(W.discovering)}


def device_ifaces(d):
    props = {"Address": v(d["addr"]), "Alias": v(d["name"] if not d.get("noname") else d["addr"].replace(":", "-")),
             "Paired": v(d["paired"]), "Connected": v(d["connected"]), "Trusted": v(d["trusted"]),
             "Adapter": GLib.Variant("o", HCI)}
    if not d.get("noname"):
        props["Name"] = v(d["name"])
    if d.get("icon"):
        props["Icon"] = v(d["icon"])
    ifaces = {"org.bluez.Device1": props}
    if d.get("battery") is not None:
        ifaces["org.bluez.Battery1"] = {"Percentage": v(bytes([d["battery"]]))}
    return ifaces


def emit(path, iface, name, args):
    W.bus.emit_signal(None, path, iface, name, args)


def changed(path, iface, props):
    emit(path, "org.freedesktop.DBus.Properties", "PropertiesChanged",
         GLib.Variant("(sa{sv}as)", (iface, props, [])))


def publish(path, ifaces):
    ids = []
    for i in ifaces:
        ids.append(W.bus.register_object(path, IFACES[i], call, None, None))
    W.registered[path] = ids


def withdraw(path):
    for i in W.registered.pop(path, []):
        W.bus.unregister_object(i)


def add_device(d):
    W.devices[d["name"]] = d
    publish(d["path"], ["org.bluez.Device1", "org.freedesktop.DBus.Properties"])
    emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
         GLib.Variant("(oa{sa{sv}})", (d["path"], device_ifaces(d))))


def remove_device(d):
    W.devices.pop(d["name"], None)
    withdraw(d["path"])
    emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved",
         GLib.Variant("(oas)", (d["path"], ["org.bluez.Device1", "org.bluez.Battery1"])))


def update(d, **props):
    names = {"paired": "Paired", "connected": "Connected", "trusted": "Trusted", "name": "Alias"}
    had = d.get("battery")
    d.update(props)
    out = {names[k]: v(d[k]) for k in props if k in names}
    if out:
        changed(d["path"], "org.bluez.Device1", out)
    if "battery" in props:
        if props["battery"] is None:
            emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved",
                 GLib.Variant("(oas)", (d["path"], ["org.bluez.Battery1"])))
        elif had is None:
            emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
                 GLib.Variant("(oa{sa{sv}})", (d["path"], {"org.bluez.Battery1": device_ifaces(d)["org.bluez.Battery1"]})))
        else:
            changed(d["path"], "org.bluez.Battery1", {"Percentage": v(bytes([d["battery"]]))})


def fail(inv, name, message=""):
    inv.return_dbus_error(name if "." in name else "org.bluez.Error." + name, message)


def ask_agent(owner, d, what, done):
    """Have the agent of owner (or the default one) answer; done(ok, value)."""
    who = owner if owner in W.agents else W.default
    if who is None:
        done(False, None)
        return
    kind, _, value = what.partition(":")
    method, args = {
        "confirm": ("RequestConfirmation", lambda: GLib.Variant("(ou)", (d["path"], int(value)))),
        "service": ("AuthorizeService", lambda: GLib.Variant("(os)", (d["path"], "0000110b-0000-1000-8000-00805f9b34fb"))),
        "authorize": ("RequestAuthorization", lambda: GLib.Variant("(o)", (d["path"],))),
        "passkey": ("RequestPasskey", lambda: GLib.Variant("(o)", (d["path"],))),
        "pin": ("RequestPinCode", lambda: GLib.Variant("(o)", (d["path"],))),
        "show": ("DisplayPasskey", lambda: GLib.Variant("(ouq)", (d["path"], int(value), 0))),
        "showpin": ("DisplayPinCode", lambda: GLib.Variant("(os)", (d["path"], value))),
    }[kind]
    W.asked = (who, W.agents[who])

    def answered(bus, res):
        try:
            r = bus.call_finish(res).unpack()
        except GLib.Error as e:
            log("agent", method, "error", Gio.DBusError.get_remote_error(e))
            W.asked = None
            done(False, None)
            return
        got = r[0] if r else None
        log("agent", method, "ok", "" if got is None else got)
        if kind in ("show", "showpin"):
            return          # the device's keyboard is what ends it
        W.asked = None
        want = int(value) if kind == "passkey" else value if kind == "pin" else got
        done(got == want, got)

    W.bus.call(who, W.agents[who], "org.bluez.Agent1", method, args(), None,
               Gio.DBusCallFlags.NONE, 120000, None, answered)


def call(bus, sender, path, iface, method, params, inv, *_):
    args = params.unpack()
    if method == "GetManagedObjects":
        objs = {"/org/bluez": {"org.bluez.AgentManager1": {}}}
        if W.adapter:
            objs[HCI] = {"org.bluez.Adapter1": adapter_props()}
            objs.update({d["path"]: device_ifaces(d) for d in W.devices.values()})
        inv.return_value(GLib.Variant("(a{oa{sa{sv}}})", (objs,)))
        return
    d = next((x for x in W.devices.values() if x["path"] == path), None)
    log(method, d["name"] if d else path, *[str(a) for a in args])
    if method == "RegisterAgent":
        W.agents[sender] = args[0]
        W.default = W.default or sender
    elif method == "UnregisterAgent":
        W.agents.pop(sender, None)
    elif method == "StartDiscovery":
        if W.discovering or W.starting:
            fail(inv, "InProgress")
            return
        if W.search_ms:
            W.starting = True

            def started():
                W.starting, W.discovering = False, True
                inv.return_value(None)
            GLib.timeout_add(W.search_ms, started)
            return
        W.discovering = True
        changed(HCI, "org.bluez.Adapter1", {"Discovering": v(True)})
    elif method == "StopDiscovery":
        if W.starting:      # as BlueZ does
            fail(inv, "InProgress")
            return
        W.discovering = False
        changed(HCI, "org.bluez.Adapter1", {"Discovering": v(False)})
    elif method == "Set" and args[1] == "Powered":
        if W.power_error:
            fail(inv, "Failed", W.power_error)
            return
        W.powered = args[2]
        changed(HCI, "org.bluez.Adapter1", {"Powered": v(W.powered)})
    elif method == "Set" and args[1] == "Trusted":
        update(d, trusted=args[2])
    elif method == "Connect":
        how = d.get("connect", "ok")
        if how == "slow":
            d["waiting"] = inv
            return
        if how.startswith("link:"):
            update(d, connected=True)
            fail(inv, "Failed", how[5:])
            GLib.timeout_add(150, lambda: update(d, connected=False))
            return
        if how != "ok":
            fail(inv, "Failed", how)
            return
        update(d, connected=True)
    elif method == "Disconnect":
        if d.get("waiting"):
            fail(d.pop("waiting"), "Failed", "le-connection-abort-by-local")
        update(d, connected=False)
    elif method == "CancelPairing":
        if d.get("waiting"):
            fail(d.pop("waiting"), "AuthenticationCanceled")
    elif method == "Pair":
        how = d.get("pair", "ok")
        if how == "slow":
            d["waiting"] = inv
            return
        if how != "ok" and how.split(":")[0] not in ("confirm", "authorize", "passkey", "pin", "show", "showpin"):
            fail(inv, how)
            return

        def done(ok, _value):
            if ok:
                update(d, paired=True)
                inv.return_value(None)
            else:
                fail(inv, "AuthenticationFailed")
        if how == "ok":
            done(True, None)
        else:
            d["finish"] = done
            if how.startswith("show"):
                d["waiting"] = inv      # for CancelPairing
            ask_agent(sender, d, how, done)
        return
    inv.return_value(None)


def parse(words):
    out = {}
    for w in words:
        k, _, x = w.partition("=")
        x = x.replace("+", " ")
        if k in ("paired", "connected", "trusted", "noname"):
            out[k] = x in ("", "1", "yes")
        elif k == "battery":
            out[k] = int(x) if x != "none" else None
        else:
            out[k] = x
    return out


def adapter(on):
    W.adapter = on
    if on:
        publish(HCI, ["org.bluez.Adapter1", "org.freedesktop.DBus.Properties"])
        emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
             GLib.Variant("(oa{sa{sv}})", (HCI, {"org.bluez.Adapter1": adapter_props()})))
    else:
        for d in list(W.devices.values()):
            remove_device(d)
        withdraw(HCI)
        emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved",
             GLib.Variant("(oas)", (HCI, ["org.bluez.Adapter1"])))


def readable(_chan, _cond):
    # not readline(): what it keeps for later wakes nobody
    got = os.read(0, 65536)
    if not got:
        loop.quit()
        return False
    *lines, W.rest = (W.rest + got).split(b"\n")
    for text in lines:
        line(text.decode())
    return True


def line(text):
    w = text.split()
    if not w:
        return
    name = w[1].replace("+", " ") if len(w) > 1 else ""
    if w[0] == "add":
        W.added += 1
        addr = "AA:BB:CC:DD:EE:%02X" % W.added
        d = {"name": name, "addr": addr, "paired": False, "connected": False, "trusted": False}
        d.update(parse(w[2:]))
        d["path"] = HCI + "/dev_" + d["addr"].replace(":", "_")
        add_device(d)
    elif w[0] == "set":
        d = W.devices[name]
        p = parse(w[2:])
        if p.pop("typed", None):
            d.pop("waiting", None)
            d["finish"](True, None)
        update(d, **p)
    elif w[0] == "del":
        remove_device(W.devices[name])
    elif w[0] == "adapter":
        adapter(w[1] == "on")
    elif w[0] == "slow-search":
        W.search_ms = int(w[1])
    elif w[0] == "adapter2":
        if w[1] == "on":
            emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
                 GLib.Variant("(oa{sa{sv}})", (HCI[:-1] + "1", {"org.bluez.Adapter1": {"Powered": v(False)}})))
        else:
            emit("/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved",
                 GLib.Variant("(oas)", (HCI[:-1] + "1", ["org.bluez.Adapter1"])))
    elif w[0] == "power":
        W.discovering = W.discovering and w[1] == "on"
        W.powered = w[1] == "on"
        changed(HCI, "org.bluez.Adapter1", {"Powered": v(W.powered)})
    elif w[0] == "power-error":
        W.power_error = " ".join(w[1:]) or None
    elif w[0] == "ask":
        ask_agent(None, W.devices[name], w[2], lambda ok, x: log("asked", name, ok))
    elif w[0] == "cancel" and W.asked:
        W.bus.call(W.asked[0], W.asked[1], "org.bluez.Agent1", "Cancel", None, None,
                   Gio.DBusCallFlags.NONE, 2000, None, None)
    elif w[0] == "typed":
        d = W.devices[name]
        W.bus.call(W.asked[0], W.asked[1], "org.bluez.Agent1", "DisplayPasskey",
                   GLib.Variant("(ouq)", (d["path"], int(d["pair"].split(":")[1]), int(w[2]))), None,
                   Gio.DBusCallFlags.NONE, 2000, None, None)
    elif w[0] == "die":
        os._exit(0)
    log("told", *w)


def acquired(bus, _name):
    W.bus = bus
    publish("/", ["org.freedesktop.DBus.ObjectManager"])
    publish("/org/bluez", ["org.bluez.AgentManager1"])
    adapter(True)
    GLib.io_add_watch(GLib.IOChannel.unix_new(0), GLib.PRIORITY_DEFAULT, GLib.IOCondition.IN | GLib.IOCondition.HUP, readable)


Gio.bus_own_name(Gio.BusType.SYSTEM, "org.bluez", Gio.BusNameOwnerFlags.NONE,
                 acquired, lambda *_: log("ready"), lambda *_: loop.quit())
loop.run()
