#!/usr/bin/env python3
"""A NetworkManager for the tests, on the bus of DBUS_SYSTEM_BUS_ADDRESS.

It has one Wi-Fi card, and is told what to do on its standard input, a line at
a time (a + in a name is a space):

  ap NAME [key=value...]   an access point: id=another name for it here,
                           sec=open|psk|sae|wep|eap|owe, strength=N,
                           password=the right one, hex=the bytes of its name,
                           connect=ok|slow|<reason of the failure>
                           twin=ID, the one it ends connected to
  set ID key=value...      change it
  del ID                   it goes away
  save NAME [key=value...] a saved connection: sec, password, used=N, mode
  forget NAME              it is removed
  other ID                 another program connects to it
  perm yes|auth            who may save a connection for everybody
  stuck on|off             the switch does nothing, and nobody says so
  roam                     the card is between two access points
  hw on|off                a switch of the computer
  power on|off             as another program would
  card on|off              the Wi-Fi card is there
  answer MS                how long it takes to answer a connection
  deny on|off              nothing may be changed
  die                      leave the bus

What the clients ask is written to the file named as the argument.
"""
import os
import sys
from gi.repository import Gio, GLib

LOG = open(sys.argv[1], "a", buffering=1)
NM = "org.freedesktop.NetworkManager"
ROOT = "/org/freedesktop/NetworkManager"
DEV = ROOT + "/Devices/3"
OM = "org.freedesktop.DBus.ObjectManager"
PROPS = "org.freedesktop.DBus.Properties"
XML = """<node>
<interface name="org.freedesktop.DBus.ObjectManager">
 <method name="GetManagedObjects"><arg direction="out" type="a{oa{sa{sv}}}"/></method>
 <signal name="InterfacesAdded"><arg type="o"/><arg type="a{sa{sv}}"/></signal>
 <signal name="InterfacesRemoved"><arg type="o"/><arg type="as"/></signal>
</interface>
<interface name="NM">
 <method name="ActivateConnection"><arg direction="in" type="o"/><arg direction="in" type="o"/><arg direction="in" type="o"/><arg direction="out" type="o"/></method>
 <method name="AddAndActivateConnection"><arg direction="in" type="a{sa{sv}}"/><arg direction="in" type="o"/><arg direction="in" type="o"/><arg direction="out" type="o"/><arg direction="out" type="o"/></method>
 <method name="DeactivateConnection"><arg direction="in" type="o"/></method>
 <method name="GetPermissions"><arg direction="out" type="a{ss}"/></method>
 <signal name="CheckPermissions"/>
</interface>
<interface name="NM.Device">
 <method name="Disconnect"/>
 <signal name="StateChanged"><arg type="u"/><arg type="u"/><arg type="u"/></signal>
</interface>
<interface name="NM.Device.Wireless">
 <method name="RequestScan"><arg direction="in" type="a{sv}"/></method>
</interface>
<interface name="NM.Connection.Active">
 <signal name="StateChanged"><arg type="u"/><arg type="u"/></signal>
</interface>
<interface name="NM.Settings.Connection">
 <method name="GetSettings"><arg direction="out" type="a{sa{sv}}"/></method>
 <method name="GetSecrets"><arg direction="in" type="s"/><arg direction="out" type="a{sa{sv}}"/></method>
 <method name="Update"><arg direction="in" type="a{sa{sv}}"/></method>
 <method name="Delete"/>
 <signal name="Updated"/>
</interface>
<interface name="org.freedesktop.DBus.Properties">
 <method name="Set"><arg direction="in" type="s"/><arg direction="in" type="s"/><arg direction="in" type="v"/></method>
 <signal name="PropertiesChanged"><arg type="s"/><arg type="a{sv}"/><arg type="as"/></signal>
</interface>
</node>""".replace('"NM', '"' + NM)
IFACES = {i.name: i for i in Gio.DBusNodeInfo.new_for_xml(XML).interfaces}
FLAGS = {"open": (0, 0, 0), "wep": (1, 0, 0), "psk": (1, 0, 0x188), "sae": (1, 0, 0x488),
         "eap": (1, 0, 0x288), "owe": (0, 0, 0x888)}
MGMT = {"wep": "none", "psk": "wpa-psk", "sae": "sae", "eap": "wpa-eap", "owe": "owe"}
loop = GLib.MainLoop()
V = GLib.Variant


class World:
    bus = None
    card = True
    powered = True
    hardware = True
    deny = False
    perm = "yes"
    stuck = False
    answer_ms = 0
    aps = {}            # id: dict
    saved = {}          # path: dict(name, ssid, sec, settings, secret)
    registered = {}
    state = 30
    active = None       # (path, saved, ap)
    at = None           # the access point's path, or None
    scans = 0
    n = 0
    timer = 0
    rest = b""


W = World()


def log(*what):
    print(*what, file=LOG)


def emit(path, iface, name, args):
    W.bus.emit_signal(None, path, iface, name, args)


def changed(path, iface, props):
    emit(path, PROPS, "PropertiesChanged", V("(sa{sv}as)", (iface, props, [])))


def publish(path, ifaces):
    W.registered[path] = [W.bus.register_object(path, IFACES[i], call, None, None) for i in ifaces]


def appear(path, objs):
    publish(path, [i for i in list(objs) + [PROPS] if i in IFACES])
    emit("/org/freedesktop", OM, "InterfacesAdded", V("(oa{sa{sv}})", (path, objs)))


def vanish(path, ifaces):
    for i in W.registered.pop(path, []):
        W.bus.unregister_object(i)
    emit("/org/freedesktop", OM, "InterfacesRemoved", V("(oas)", (path, ifaces)))


def available():
    return V("ao", [p for p, c in W.saved.items()
                    if any(a["ssid"] == c["ssid"] for a in W.aps.values())])


def ap_ifaces(a):
    f = FLAGS[a["sec"]]
    return {NM + ".AccessPoint": {"Ssid": V("ay", a["ssid"]), "Strength": V("y", a["strength"]),
                                  "Flags": V("u", f[0]), "WpaFlags": V("u", f[1]), "RsnFlags": V("u", f[2])}}


def dev_ifaces():
    return {NM + ".Device": {"DeviceType": V("u", 2), "State": V("u", W.state), "Managed": V("b", True),
                             "Interface": V("s", "wlan9"), "AvailableConnections": available(),
                             "ActiveConnection": V("o", W.active[0] if W.active else "/")},
            NM + ".Device.Wireless": {"AccessPoints": V("ao", [a["path"] for a in W.aps.values()]),
                                      "ActiveAccessPoint": V("o", W.at or "/"), "LastScan": V("x", W.scans)}}


def manager():
    return {NM: {"WirelessEnabled": V("b", W.powered), "WirelessHardwareEnabled": V("b", W.hardware)}}


def tell_aps():
    if W.card:
        changed(DEV, NM + ".Device.Wireless", {"AccessPoints": V("ao", [a["path"] for a in W.aps.values()])})
        changed(DEV, NM + ".Device", {"AvailableConnections": available()})


def state(new, reason=0):
    old, W.state = W.state, new
    changed(DEV, NM + ".Device", {"State": V("u", new)})
    emit(DEV, NM + ".Device", "StateChanged", V("(uuu)", (new, old, reason)))


def set_at(path):
    W.at = path
    changed(DEV, NM + ".Device.Wireless", {"ActiveAccessPoint": V("o", path or "/")})


def after(ms, what):
    def run():
        W.timer = 0
        what()
        return False
    W.timer = GLib.timeout_add(ms, run)


def end_active(reason, device_reason=None):
    """The active connection ends: 2 by the user, 3 with its device."""
    path = W.active[0]
    W.active = None
    if W.timer:
        GLib.source_remove(W.timer)
        W.timer = 0
    # it tells this before why the device failed
    emit(path, NM + ".Connection.Active", "StateChanged", V("(uu)", (4, reason)))
    if device_reason is not None:
        state(120, device_reason)
    vanish(path, [NM + ".Connection.Active"])
    set_at(None)
    changed(DEV, NM + ".Device", {"ActiveConnection": V("o", "/")})
    state(30, 39 if reason == 2 else 0)


def activate(cpath, ap):
    if W.active:
        state(110, 60)
        end_active(3)
    W.n += 1
    c = W.saved[cpath]
    path = ROOT + "/ActiveConnection/%d" % W.n
    W.active = (path, cpath, ap)
    appear(path, {NM + ".Connection.Active": {"Connection": V("o", cpath), "State": V("u", 1)}})
    changed(DEV, NM + ".Device", {"ActiveConnection": V("o", path)})
    state(40)
    set_at(ap["path"])

    def check():
        state(50)
        how = ap.get("connect", "ok")
        if how == "slow":
            return
        if ap.get("password") and c["secret"] != ap["password"]:
            if ap["sec"] == "wep":
                after(60, lambda: end_active(3, 17))
                return
            state(60, 8)
            after(60, lambda: end_active(3, 7))
        elif how != "ok":
            after(60, lambda: end_active(3, int(how)))
        else:
            state(70)
            after(40, up)

    def up():
        if ap.get("twin"):
            set_at(W.aps[ap["twin"]]["path"])
        emit(path, NM + ".Connection.Active", "StateChanged", V("(uu)", (2, 1)))
        state(100)
        log("up", c["name"])
    after(60, check)
    return path


def settings(c):
    out = {"connection": {"id": V("s", c["name"]), "type": V("s", "802-11-wireless"), "timestamp": V("t", c["used"])},
           "802-11-wireless": {"ssid": V("ay", c["ssid"]), "mode": V("s", c["mode"])},
           "ipv4": {"method": V("s", "manual"), "dns": V("au", [16843009])}}
    if c["sec"] in MGMT:
        out["802-11-wireless-security"] = {"key-mgmt": V("s", MGMT[c["sec"]]), "psk-flags": V("u", 0 if c["secret"] else 1)}
    return out


def save(name, ssid, sec, secret, used=0, mode="infrastructure"):
    W.n += 1
    path = ROOT + "/Settings/%d" % W.n
    W.saved[path] = {"name": name, "ssid": ssid, "sec": sec, "secret": secret, "used": used, "mode": mode}
    appear(path, {NM + ".Settings.Connection": {"Unsaved": V("b", False)}})
    tell_aps()
    return path


def forget(path):
    if W.active and W.active[1] == path:
        end_active(3)
    del W.saved[path]
    vanish(path, [NM + ".Settings.Connection"])
    tell_aps()


def fail(inv, name, message=""):
    inv.return_dbus_error(NM + "." + name, message)


def secret_of(sent, sec):
    s = sent.get("802-11-wireless-security", {})
    if s.get("wep-key-flags" if sec == "wep" else "psk-flags", 0) != 0:
        return None         # there is no program to ask for it
    return s.get("wep-key0" if sec == "wep" else "psk")


def later(what):
    if W.answer_ms:
        GLib.timeout_add(W.answer_ms, lambda: what() and False)
    else:
        what()


def call(bus, sender, path, iface, method, params, inv, *_):
    args = params.unpack()
    if method == "GetManagedObjects":
        objs = {ROOT: manager()}
        for p, _c in W.saved.items():
            objs[p] = {NM + ".Settings.Connection": {"Unsaved": V("b", False)}}
        if W.card:
            objs[DEV] = dev_ifaces()
            objs.update({a["path"]: ap_ifaces(a) for a in W.aps.values()})
        if W.active:
            objs[W.active[0]] = {NM + ".Connection.Active": {"Connection": V("o", W.active[1]), "State": V("u", 2)}}
        inv.return_value(V("(a{oa{sa{sv}}})", (objs,)))
        return
    if method == "GetSettings":
        inv.return_value(V("(a{sa{sv}})", (settings(W.saved[path]),)))
        return
    if method == "GetSecrets":
        c = W.saved[path]
        log("Secrets", c["name"])
        if not c["secret"]:
            fail(inv, "AgentManager.NoSecrets")
            return
        key = "wep-key0" if c["sec"] == "wep" else "psk"
        inv.return_value(V("(a{sa{sv}})", ({args[0]: {key: V("s", c["secret"])}},)))
        return
    if method == "GetPermissions":
        inv.return_value(V("(a{ss})", ({NM + ".settings.modify.system": W.perm, NM + ".settings.modify.own": "yes"},)))
        return
    ap = None
    if method in ("ActivateConnection", "AddAndActivateConnection"):
        ap = next((a for a in W.aps.values() if a["path"] == args[2]), None)
    if W.deny and method != "RequestScan":
        log("denied", method)
        fail(inv, "PermissionDenied", "Not authorized")
        return
    if method == "ActivateConnection":
        if args[0] not in W.saved or not ap:
            fail(inv, "UnknownConnection")
            return
        log("Activate", W.saved[args[0]]["name"], ap["id"])

        def answer():
            inv.return_value(V("(o)", (activate(args[0], ap),)))
        later(answer)
        return
    if method == "AddAndActivateConnection":
        if not ap:
            fail(inv, "UnknownDevice")
            return
        secret = secret_of(args[0], ap["sec"])
        who = args[0].pop("connection", {}).get("permissions")
        log("Add", ap["id"], *(["with", secret] if secret else []), *(["for", *who] if who else []))
        if args[0] and ap["sec"] == "open":
            fail(inv, "Settings.Connection.InvalidSetting", "unencrypted but setting specifies security")
            return
        if secret and secret.startswith("invalid"):
            fail(inv, "Settings.Connection.InvalidProperty", "802-11-wireless-security.psk: property is invalid")
            return

        def answer():
            c = save(ap["name"], ap["ssid"], ap["sec"], secret)
            a = activate(c, ap)
            if W.answer_ms:     # it may be up before this is read
                GLib.timeout_add(400, lambda: inv.return_value(V("(oo)", (c, a))) and False)
            else:
                inv.return_value(V("(oo)", (c, a)))
        later(answer)
        return
    if method == "Set":
        log("Set", args[1], args[2])
        if args[2] and not W.hardware:
            fail(inv, "PermissionDenied")
            return
        if not W.stuck:
            power(args[2])
    elif method == "Disconnect":
        log("Disconnect")
        if not W.active:
            fail(inv, "Device.NotActive")
            return
        end_active(2)
    elif method == "DeactivateConnection":
        log("Deactivate")
        if W.active and W.active[0] == args[0]:
            end_active(2)
    elif method == "RequestScan":
        log("Scan")
        GLib.timeout_add(150, scanned)
    elif method == "Update":
        c = W.saved[path]
        c["secret"] = secret_of(args[0], c["sec"])
        log("Update", c["name"], c["secret"], "keeps" if args[0].get("ipv4", {}).get("dns") == [16843009] and
            args[0]["802-11-wireless"]["ssid"] == list(c["ssid"]) and
            args[0]["802-11-wireless-security"]["key-mgmt"] == MGMT[c["sec"]] else "LOST")
        emit(path, NM + ".Settings.Connection", "Updated", None)
    elif method == "Delete":
        log("Delete", W.saved[path]["name"])
        forget(path)
    inv.return_value(None)


def scanned():
    W.scans += 1
    if W.card:
        changed(DEV, NM + ".Device.Wireless", {"LastScan": V("x", W.scans)})
    return False


def power(on):
    if not on and W.active:
        end_active(3)
    W.powered = on
    changed(ROOT, NM, {"WirelessEnabled": V("b", on)})
    if W.card:
        state(30 if on else 20)


def parse(words):
    out = {}
    for w in words:
        k, _, x = w.partition("=")
        if k in ("strength", "used"):
            out[k] = int(x)
        elif k == "hex":
            out["ssid"] = bytes.fromhex(x)
        else:
            out[k] = x.replace("+", " ")
    return out


def line(text):
    w = text.split()
    if not w:
        return
    name = w[1].replace("+", " ") if len(w) > 1 else ""
    if w[0] == "ap":
        W.n += 1
        a = {"name": name, "id": name, "ssid": name.encode(), "sec": "open", "strength": 50}
        a.update(parse(w[2:]))
        a["path"] = ROOT + "/AccessPoint/%d" % W.n
        W.aps[a["id"]] = a
        appear(a["path"], ap_ifaces(a))
        tell_aps()
    elif w[0] == "set":
        a = W.aps[name]
        a.update(parse(w[2:]))
        changed(a["path"], NM + ".AccessPoint", ap_ifaces(a)[NM + ".AccessPoint"])
    elif w[0] == "del":
        a = W.aps.pop(name)
        tell_aps()
        vanish(a["path"], [NM + ".AccessPoint"])
    elif w[0] == "save":
        p = {"sec": "open", "password": None}
        p.update(parse(w[2:]))
        save(name, p.get("ssid", name.encode()), p["sec"], p["password"], p.get("used", 0), p.get("mode", "infrastructure"))
    elif w[0] == "forget":
        forget(next(p for p, c in W.saved.items() if c["name"] == name))
    elif w[0] == "other":
        a = W.aps[name]
        activate(next(p for p, c in W.saved.items() if c["ssid"] == a["ssid"]), a)
    elif w[0] == "roam":
        set_at(None)
    elif w[0] == "hw":
        W.hardware = w[1] == "on"
        changed(ROOT, NM, {"WirelessHardwareEnabled": V("b", W.hardware)})
        power(W.hardware)
    elif w[0] == "power":
        power(w[1] == "on")
    elif w[0] == "card":
        if w[1] == "on":
            W.card = True
            appear(DEV, dev_ifaces())
        else:
            if W.active:
                end_active(3, 36)
            W.card = False
            vanish(DEV, [NM + ".Device", NM + ".Device.Wireless"])
    elif w[0] == "answer":
        W.answer_ms = int(w[1])
    elif w[0] == "perm":
        W.perm = w[1]
        emit(ROOT, NM, "CheckPermissions", None)
    elif w[0] == "stuck":
        W.stuck = w[1] == "on"
    elif w[0] == "deny":
        W.deny = w[1] == "on"
    elif w[0] == "die":
        os._exit(0)
    log("told", *w)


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


def acquired(bus, _name):
    W.bus = bus
    publish("/org/freedesktop", [OM])
    publish(ROOT, [NM, PROPS])
    publish(DEV, [NM + ".Device", NM + ".Device.Wireless"])
    GLib.io_add_watch(GLib.IOChannel.unix_new(0), GLib.PRIORITY_DEFAULT, GLib.IOCondition.IN | GLib.IOCondition.HUP, readable)


Gio.bus_own_name(Gio.BusType.SYSTEM, NM, Gio.BusNameOwnerFlags.NONE,
                 acquired, lambda *_: log("ready"), lambda *_: loop.quit())
loop.run()
