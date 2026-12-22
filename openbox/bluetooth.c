/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   bluetooth.c for the Openbox window manager

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   See the COPYING file for a copy of the GNU General Public License.
*/

#include "bluetooth.h"
#include "bluetooth-panel.h"
#include <gio/gio.h>
#include <string.h>

#define BLUEZ     "org.bluez"
#define ADAPTER   "org.bluez.Adapter1"
#define DEVICE    "org.bluez.Device1"
#define BATTERY   "org.bluez.Battery1"
#define AGENT     "org.bluez.Agent1"
#define AGENTS    "org.bluez.AgentManager1"
#define AGENT_PATH "/org/lumen/wm/bluetooth"
#define PROPS     "org.freedesktop.DBus.Properties"
#define OBJECTS   "org.freedesktop.DBus.ObjectManager"

#define SEARCH_SECS     30
#ifndef RECONNECT_SECS
#define RECONNECT_SECS  5
#endif
#ifndef QUESTION_SECS
#define QUESTION_SECS   60      /* as long as BlueZ waits */
#endif
#define CALL_MS         10000
#define CONNECT_MS      60000
#define PAIR_MS         180000  /* somebody may be typing a code */

typedef struct {
    gboolean powered;
} Adapter;

typedef struct {
    ObBtDevice d;           /* first: what is handed out */
    gchar     *address;
    gchar     *alias;
    gboolean   named;       /* the device said its name */
    gboolean   gave_up;     /* how what is under way ends is no error */
    gboolean   welcome;     /* it was let in, until it disconnects */
} Device;

static struct {
    void          (*changed)(void);
    GDBusConnection *conn;
    GCancellable    *cancel;
    guint            watch, subs[3];
    gulong           closed;
    guint            retry, idle, search_timer;
    GHashTable      *adapters;  /* path: Adapter */
    GHashTable      *devices;   /* path: Device */
    GPtrArray       *shown;     /* of Device, in order */
    gboolean         switching;
    gboolean         searching;
    gchar           *search_on; /* the adapter that was asked to */
    gboolean         starting;  /* and did not answer yet */
    gboolean         listing;   /* the new devices show */
    const gchar     *error;
    guint            agent;     /* the object BlueZ asks */
    gchar           *owner;     /* BlueZ's name on the bus */
    gboolean         asking;
    ObBtQuestion     question;
    gchar           *asker;     /* the device's path */
    guint            serial, question_timer;
    GDBusMethodInvocation *waiting;     /* NULL when nothing is to be said */
} B;

static void bus_connect(void);
static void agent_start(void);
static void question_end(void);
static void question_end_of(const gchar *path);
static void search_stopped(void);

/* ---- what is known -------------------------------------------------------- */

static void device_free(gpointer p)
{
    Device *d = p;

    g_free(d->d.path);
    g_free(d->d.label);
    g_free(d->d.icon);
    g_free(d->address);
    g_free(d->alias);
    g_slice_free(Device, d);
}

static void adapter_free(gpointer p)
{
    g_slice_free(Adapter, p);
}

/* The one that is used: the first that is on, or the first */
static const gchar *adapter_path(void)
{
    GHashTableIter it;
    const gchar *path, *best = NULL;
    Adapter *a, *b = NULL;

    if (!B.adapters) return NULL;
    g_hash_table_iter_init(&it, B.adapters);
    while (g_hash_table_iter_next(&it, (gpointer*)&path, (gpointer*)&a))
        if (!best || a->powered > b->powered ||
            (a->powered == b->powered && strcmp(path, best) < 0)) {
            best = path;
            b = a;
        }
    return best;
}

static gint in_order(gconstpointer a, gconstpointer b)
{
    const Device *x = *(Device *const *)a, *y = *(Device *const *)b;
    const gint r = bt_order(x->d.paired, x->d.label, y->d.paired, y->d.label);

    return r ? r : strcmp(x->d.path, y->d.path);
}

static gboolean announce(gpointer data)
{
    const gchar *adapter = adapter_path();
    GHashTableIter it;
    Device *d;

    B.idle = 0;
    g_ptr_array_set_size(B.shown, 0);
    g_hash_table_iter_init(&it, B.devices);
    while (adapter && g_hash_table_iter_next(&it, NULL, (gpointer*)&d)) {
        const gsize n = strlen(adapter);
        if (strncmp(d->d.path, adapter, n) || d->d.path[n] != '/') continue;
        if (d->d.paired || d->d.connected || d->d.busy ||
            (B.listing && d->named))
            g_ptr_array_add(B.shown, d);
    }
    g_ptr_array_sort(B.shown, in_order);
    B.changed();
    return FALSE;
}

/* The list that is handed out may hold a device that is about to go */
static void changed(void)
{
    if (!B.idle) B.idle = g_idle_add_full(G_PRIORITY_DEFAULT, announce, NULL,
                                          NULL);
}

static gboolean take_string(gchar **to, GVariant *v)
{
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) ||
        !g_strcmp0(*to, g_variant_get_string(v, NULL))) return FALSE;
    g_free(*to);
    *to = g_variant_dup_string(v, NULL);
    return TRUE;
}

static gboolean take_bool(gboolean *to, GVariant *v)
{
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) ||
        *to == g_variant_get_boolean(v)) return FALSE;
    *to = g_variant_get_boolean(v);
    return TRUE;
}

/* What an interface of an object says. TRUE when it matters. */
static gboolean take(const gchar *path, const gchar *iface, GVariant *props)
{
    gboolean news = FALSE;
    GVariantIter it;
    const gchar *key;
    GVariant *v;

    if (!strcmp(iface, ADAPTER)) {
        Adapter *a = g_hash_table_lookup(B.adapters, path);
        if (!a) {
            a = g_slice_new0(Adapter);
            g_hash_table_insert(B.adapters, g_strdup(path), a);
            news = TRUE;
        }
        g_variant_iter_init(&it, props);
        while (g_variant_iter_next(&it, "{&sv}", &key, &v)) {
            if (!strcmp(key, "Powered") && take_bool(&a->powered, v)) {
                news = TRUE;
                B.error = NULL;
                /* BlueZ stops by itself, whoever switched it off */
                if (!a->powered && !g_strcmp0(path, B.search_on))
                    search_stopped();
            }
            g_variant_unref(v);
        }
    } else if (!strcmp(iface, DEVICE)) {
        Device *d = g_hash_table_lookup(B.devices, path);
        gboolean label = FALSE;
        if (!d) {
            d = g_slice_new0(Device);
            d->d.path = g_strdup(path);
            d->d.battery = -1;
            g_hash_table_insert(B.devices, d->d.path, d);
            news = label = TRUE;
        }
        g_variant_iter_init(&it, props);
        while (g_variant_iter_next(&it, "{&sv}", &key, &v)) {
            /* and not how near it is, which is told all the time */
            if (!strcmp(key, "Alias")) label |= take_string(&d->alias, v);
            else if (!strcmp(key, "Address"))
                label |= take_string(&d->address, v);
            else if (!strcmp(key, "Icon")) news |= take_string(&d->d.icon, v);
            else if (!strcmp(key, "Name")) {
                news |= !d->named;
                d->named = TRUE;
            } else if (!strcmp(key, "Paired")) {
                if (take_bool(&d->d.paired, v)) {
                    news = TRUE;
                    if (!B.waiting) question_end_of(path);
                }
            } else if (!strcmp(key, "Connected") &&
                     take_bool(&d->d.connected, v)) {
                news = TRUE;
                if (d->d.connected) d->d.error = NULL;
                else d->welcome = FALSE;
            }
            g_variant_unref(v);
        }
        if (label) {
            g_free(d->d.label);
            d->d.label = bt_label(d->alias, d->address ? d->address : "?");
            news = TRUE;
        }
    } else if (!strcmp(iface, BATTERY)) {
        /* always after its device: BlueZ adds it when it connects */
        Device *d = g_hash_table_lookup(B.devices, path);
        guchar level;
        if (d && g_variant_lookup(props, "Percentage", "y", &level) &&
            d->d.battery != level) {
            d->d.battery = MIN(level, 100);
            news = TRUE;
        }
    }
    return news;
}

static void take_object(const gchar *path, GVariant *ifaces)
{
    static const gchar *const order[] = { ADAPTER, DEVICE, BATTERY };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(order); ++i) {
        GVariant *props = g_variant_lookup_value(ifaces, order[i],
                                                 G_VARIANT_TYPE_VARDICT);
        if (!props) continue;
        if (take(path, order[i], props)) changed();
        g_variant_unref(props);
    }
}

static void drop_device(const gchar *path)
{
    Device *d = g_hash_table_lookup(B.devices, path);

    if (!d) return;
    question_end_of(path);
    /* before announce() makes the list anew */
    g_ptr_array_remove(B.shown, d);
    g_hash_table_remove(B.devices, path);
    changed();
}

static void search_stopped(void)
{
    if (B.search_timer) g_source_remove(B.search_timer);
    B.search_timer = 0;
    B.searching = FALSE;
}

static void forget(void)
{
    question_end();
    search_stopped();
    B.starting = FALSE;
    g_clear_pointer(&B.search_on, g_free);
    g_ptr_array_set_size(B.shown, 0);
    g_hash_table_remove_all(B.devices);
    g_hash_table_remove_all(B.adapters);
    B.switching = B.listing = FALSE;
    B.error = NULL;
    changed();
}

/* ---- the bus -------------------------------------------------------------- */

static void interfaces_added(GDBusConnection *c, const gchar *sender,
                             const gchar *path, const gchar *iface,
                             const gchar *name, GVariant *params, gpointer data)
{
    const gchar *object;
    GVariant *ifaces;

    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(oa{sa{sv}})"))) return;
    g_variant_get(params, "(&o@a{sa{sv}})", &object, &ifaces);
    take_object(object, ifaces);
    g_variant_unref(ifaces);
}

static void interfaces_removed(GDBusConnection *c, const gchar *sender,
                               const gchar *path, const gchar *iface,
                               const gchar *name, GVariant *params,
                               gpointer data)
{
    const gchar *object, **gone;
    guint i;

    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(oas)"))) return;
    g_variant_get(params, "(&o^a&s)", &object, &gone);
    for (i = 0; gone[i]; ++i) {
        if (!strcmp(gone[i], DEVICE)) drop_device(object);
        else if (!strcmp(gone[i], BATTERY)) {
            Device *d = g_hash_table_lookup(B.devices, object);
            if (d) { d->d.battery = -1; changed(); }
        } else if (!strcmp(gone[i], ADAPTER)) {
            const gboolean used = !g_strcmp0(adapter_path(), object);
            if (!g_hash_table_remove(B.adapters, object)) continue;
            if (!g_strcmp0(B.search_on, object)) {
                search_stopped();
                B.starting = FALSE;
            }
            if (used) {
                B.switching = B.listing = FALSE;
                B.error = NULL;
            }
            changed();
        }
    }
    g_free(gone);
}

static void properties_changed(GDBusConnection *c, const gchar *sender,
                               const gchar *path, const gchar *iface,
                               const gchar *name, GVariant *params,
                               gpointer data)
{
    const gchar *which;
    GVariant *props;

    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(sa{sv}as)"))) return;
    g_variant_get(params, "(&s@a{sv}@as)", &which, &props, NULL);
    /* of those that were announced only */
    if ((!strcmp(which, ADAPTER) ? g_hash_table_contains(B.adapters, path) :
         g_hash_table_contains(B.devices, path)) && take(path, which, props))
        changed();
    g_variant_unref(props);
}

static void got_objects(GObject *src, GAsyncResult *res, gpointer data)
{
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res,
                                                NULL);
    GVariant *ifaces;
    GVariantIter *it;
    const gchar *path;

    /* cancelled too: B may be another one by now */
    if (!r) return;
    if (g_cancellable_is_cancelled(data)) { g_variant_unref(r); return; }
    g_variant_get(r, "(a{oa{sa{sv}}})", &it);
    while (g_variant_iter_next(it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        take_object(path, ifaces);
        g_variant_unref(ifaces);
    }
    g_variant_iter_free(it);
    g_variant_unref(r);
}

static void appeared(GDBusConnection *c, const gchar *name, const gchar *owner,
                     gpointer data)
{
    g_free(B.owner);
    B.owner = g_strdup(owner);
    agent_start();
    g_dbus_connection_call(c, BLUEZ, "/", OBJECTS, "GetManagedObjects", NULL,
                           G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_MS, B.cancel,
                           got_objects, B.cancel);
}

static void vanished(GDBusConnection *c, const gchar *name, gpointer data)
{
    g_free(B.owner);
    B.owner = NULL;
    forget();
}

static void bus_leave(void)
{
    guint i;

    if (B.cancel) {
        g_cancellable_cancel(B.cancel);
        g_clear_object(&B.cancel);
    }
    if (!B.conn) return;
    question_end();
    if (B.agent) g_dbus_connection_unregister_object(B.conn, B.agent);
    B.agent = 0;
    g_free(B.owner);
    B.owner = NULL;
    g_bus_unwatch_name(B.watch);
    for (i = 0; i < G_N_ELEMENTS(B.subs); ++i)
        g_dbus_connection_signal_unsubscribe(B.conn, B.subs[i]);
    g_signal_handler_disconnect(B.conn, B.closed);
    g_clear_object(&B.conn);
}

static gboolean bus_again(gpointer data)
{
    B.retry = 0;
    bus_connect();
    return FALSE;
}

static void bus_closed(GDBusConnection *c, gboolean vanished, GError *e,
                       gpointer data)
{
    bus_leave();
    forget();
    if (!B.retry)
        B.retry = g_timeout_add_seconds(RECONNECT_SECS, bus_again, NULL);
}

static void bus_connected(GObject *src, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    GDBusConnection *c = g_dbus_connection_new_for_address_finish(res, &err);

    if (!c) {
        if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
            !B.retry)
            B.retry = g_timeout_add_seconds(RECONNECT_SECS, bus_again, NULL);
        if (B.cancel == data) g_clear_object(&B.cancel);
        g_error_free(err);
        return;
    }
    if (g_cancellable_is_cancelled(data)) { g_object_unref(c); return; }
    B.conn = c;
    B.closed = g_signal_connect(c, "closed", G_CALLBACK(bus_closed), NULL);
    B.subs[0] = g_dbus_connection_signal_subscribe(
        c, BLUEZ, OBJECTS, "InterfacesAdded", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, interfaces_added, NULL, NULL);
    B.subs[1] = g_dbus_connection_signal_subscribe(
        c, BLUEZ, OBJECTS, "InterfacesRemoved", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, interfaces_removed, NULL, NULL);
    B.subs[2] = g_dbus_connection_signal_subscribe(
        c, BLUEZ, PROPS, "PropertiesChanged", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, properties_changed, NULL, NULL);
    B.watch = g_bus_watch_name_on_connection(
        c, BLUEZ, G_BUS_NAME_WATCHER_FLAGS_NONE, appeared, vanished, NULL,
        NULL);
}

/* Not g_bus_get(): its connection ends the program when the bus goes */
static void bus_connect(void)
{
    gchar *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, NULL,
                                                     NULL);

    if (!address) return;
    B.cancel = g_cancellable_new();
    g_dbus_connection_new_for_address(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, B.cancel,
        bus_connected, B.cancel);
    g_free(address);
}

/* ---- what is asked -------------------------------------------------------- */

static void ask(const gchar *path, const gchar *iface, const gchar *method,
                GVariant *args, gint ms, GAsyncReadyCallback done,
                gpointer data)
{
    g_dbus_connection_call(B.conn, BLUEZ, path, iface, method, args, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, ms, B.cancel, done,
                           data);
}

static GVariant *set_bool(const gchar *iface, const gchar *name, gboolean v)
{
    return g_variant_new("(ssv)", iface, name, g_variant_new_boolean(v));
}

/* How a call ended. FALSE when nobody is to know: this was shut down, or left
   the bus. error is NULL when it went well. */
static gboolean ended(GObject *src, GAsyncResult *res, gboolean *ok,
                      const gchar **error)
{
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res,
                                                &err);

    *error = NULL;
    *ok = TRUE;
    if (r) {
        g_variant_unref(r);
    } else {
        gchar *name;
        if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_error_free(err);
            return FALSE;
        }
        name = g_dbus_error_get_remote_error(err);
        g_dbus_error_strip_remote_error(err);
        *error = bt_error_text(name, err->message);
        /* it was so already, or it was given up */
        *ok = name && g_str_has_suffix(name, ".AlreadyExists");
        g_free(name);
        g_error_free(err);
    }
    return TRUE;
}

/* The device a call was about, if it is still there. Takes the path. */
static Device *whose(gchar *path)
{
    Device *d = g_hash_table_lookup(B.devices, path);

    g_free(path);
    return d;
}

static void device_done(GObject *src, GAsyncResult *res, gpointer data)
{
    const gchar *error;
    gboolean ok;
    Device *d;

    if (!ended(src, res, &ok, &error)) { g_free(data); return; }
    if (!(d = whose(data))) return;
    d->d.busy = OB_BT_IDLE;
    /* a profile that fails says so while the link is still up. That it is being
       connected already is no failure once it is. */
    if (d->gave_up || (d->d.connected && error && !strcmp(error, bt_error_text(
                           "org.bluez.Error.InProgress", NULL)))) error = NULL;
    d->d.error = error;
    d->gave_up = FALSE;
    changed();
}

static void device_connect(Device *d)
{
    d->d.busy = OB_BT_CONNECTING;
    d->welcome = TRUE;
    ask(d->d.path, DEVICE, "Connect", NULL, CONNECT_MS, device_done,
        g_strdup(d->d.path));
}

static void pair_done(GObject *src, GAsyncResult *res, gpointer data)
{
    const gchar *error;
    gboolean ok;
    Device *d;

    if (!ended(src, res, &ok, &error)) { g_free(data); return; }
    if (!(d = whose(data))) return;
    question_end_of(d->d.path);
    if (ok && !d->gave_up) {
        /* so that it connects by itself the next time */
        ask(d->d.path, PROPS, "Set", set_bool(DEVICE, "Trusted", TRUE),
            CALL_MS, NULL, NULL);
        device_connect(d);
    } else {
        d->d.busy = OB_BT_IDLE;
        d->d.error = d->gave_up ? NULL : error;
        d->gave_up = FALSE;
    }
    changed();
}

/* Looking for devices gets in the way of pairing and connecting */
static void search_stop(void)
{
    /* BlueZ doesn't stop what it is still starting: search_done() does */
    if (B.searching && !B.starting)
        ask(B.search_on, ADAPTER, "StopDiscovery", NULL, CALL_MS, NULL, NULL);
    search_stopped();
}

void bluetooth_use(const gchar *path)
{
    Device *d = B.conn ? g_hash_table_lookup(B.devices, path) : NULL;

    if (!d || d->gave_up) return;
    d->d.error = NULL;
    if (d->d.busy == OB_BT_PAIRING) {
        d->gave_up = TRUE;
        question_end_of(path);
        ask(path, DEVICE, "CancelPairing", NULL, CALL_MS, NULL, NULL);
    } else if (d->d.busy == OB_BT_CONNECTING) {
        d->gave_up = TRUE;
        ask(path, DEVICE, "Disconnect", NULL, CALL_MS, NULL, NULL);
    } else if (d->d.busy == OB_BT_DISCONNECTING) {
        return;
    } else if (d->d.connected) {
        d->d.busy = OB_BT_DISCONNECTING;
        ask(path, DEVICE, "Disconnect", NULL, CONNECT_MS, device_done,
            g_strdup(path));
    } else {
        search_stop();
        if (d->d.paired) device_connect(d);
        else {
            d->d.busy = OB_BT_PAIRING;
            ask(path, DEVICE, "Pair", NULL, PAIR_MS, pair_done,
                g_strdup(path));
        }
    }
    changed();
}

static void adapter_done(GObject *src, GAsyncResult *res, gpointer data)
{
    const gchar *error;
    gboolean ok;

    if (!ended(src, res, &ok, &error)) return;
    B.switching = FALSE;
    B.error = error;
    changed();
}

void bluetooth_set_powered(gboolean on)
{
    const gchar *adapter = adapter_path();

    if (!B.conn || !adapter || B.switching) return;
    if (!on) search_stopped();      /* BlueZ stops by itself */
    B.switching = TRUE;
    B.error = NULL;
    ask(adapter, PROPS, "Set", set_bool(ADAPTER, "Powered", on), CALL_MS,
        adapter_done, NULL);
    changed();
}

static gboolean search_over(gpointer data)
{
    B.search_timer = 0;
    search_stop();
    changed();
    return FALSE;
}

static void search_done(GObject *src, GAsyncResult *res, gpointer data)
{
    const gchar *error;
    gboolean ok;

    if (!ended(src, res, &ok, &error)) return;
    B.starting = FALSE;
    if (ok) {
        if (!B.searching && B.search_on)
            ask(B.search_on, ADAPTER, "StopDiscovery", NULL, CALL_MS, NULL,
                NULL);
        return;
    }
    if (!B.searching) return;
    search_stopped();
    B.error = error;
    changed();
}

void bluetooth_search(void)
{
    const gchar *adapter = adapter_path();

    if (!B.conn || !adapter || B.searching || !bluetooth_powered()) return;
    B.searching = B.listing = TRUE;
    B.error = NULL;
    B.search_timer = g_timeout_add_seconds(SEARCH_SECS, search_over, NULL);
    changed();
    if (B.starting) return;     /* the last one, that was ended too soon */
    B.starting = TRUE;
    g_free(B.search_on);
    B.search_on = g_strdup(adapter);
    ask(adapter, ADAPTER, "StartDiscovery", NULL, CALL_MS, search_done, NULL);
}

void bluetooth_search_end(void)
{
    if (!B.conn || !B.listing) return;
    search_stop();
    B.listing = FALSE;
    changed();
}

/* ---- the codes ------------------------------------------------------------ */

static const gchar agent_xml[] =
    "<node><interface name='" AGENT "'>"
    "<method name='Release'/>"
    "<method name='Cancel'/>"
    "<method name='RequestPinCode'>"
    " <arg direction='in' type='o'/><arg direction='out' type='s'/></method>"
    "<method name='DisplayPinCode'>"
    " <arg direction='in' type='o'/><arg direction='in' type='s'/></method>"
    "<method name='RequestPasskey'>"
    " <arg direction='in' type='o'/><arg direction='out' type='u'/></method>"
    "<method name='DisplayPasskey'><arg direction='in' type='o'/>"
    " <arg direction='in' type='u'/><arg direction='in' type='q'/></method>"
    "<method name='RequestConfirmation'>"
    " <arg direction='in' type='o'/><arg direction='in' type='u'/></method>"
    "<method name='RequestAuthorization'><arg direction='in' type='o'/></method>"
    "<method name='AuthorizeService'>"
    " <arg direction='in' type='o'/><arg direction='in' type='s'/></method>"
    "</interface></node>";

static void refuse(GDBusMethodInvocation *inv)
{
    g_dbus_method_invocation_return_dbus_error(
        inv, "org.bluez.Error.Rejected", "Rejected");
}

/* No more question: whoever waits for the answer is refused */
static void question_end(void)
{
    if (!B.asking) return;
    if (B.question_timer) g_source_remove(B.question_timer);
    B.question_timer = 0;
    if (B.waiting) refuse(B.waiting);
    B.waiting = NULL;
    B.asking = FALSE;
    g_free(B.asker);
    B.asker = NULL;
    memset(&B.question, 0, sizeof B.question);
    changed();
}

/* BlueZ doesn't always tell when it no longer waits, nor when a device that
   asked on its own went wrong */
static gboolean question_late(gpointer data)
{
    B.question_timer = 0;
    question_end();
    return FALSE;
}

static void question_end_of(const gchar *path)
{
    if (B.asking && !strcmp(B.asker, path)) question_end();
}

static void agent_call(GDBusConnection *c, const gchar *sender,
                       const gchar *path, const gchar *iface,
                       const gchar *method, GVariant *args,
                       GDBusMethodInvocation *inv, gpointer data)
{
    const gchar *device = NULL, *pin = NULL;
    ObBtQuestion q = { 0 };
    gboolean waits = TRUE;
    guint32 number = 0;
    guint16 entered = 0;
    Device *d;

    /* anybody on the bus can call; only BlueZ is answered */
    if (g_strcmp0(sender, B.owner)) { refuse(inv); return; }
    if (!strcmp(method, "Cancel") || !strcmp(method, "Release")) {
        /* it wants no answer any more, but one is due on the bus */
        question_end();
        g_dbus_method_invocation_return_value(inv, NULL);
        return;
    }
    g_variant_get_child(args, 0, "&o", &device);
    if (!(d = g_hash_table_lookup(B.devices, device))) { refuse(inv); return; }

    if (!strcmp(method, "AuthorizeService")) {
        /* only of those that aren't trusted */
        if (d->welcome || d->d.busy == OB_BT_PAIRING) {
            g_dbus_method_invocation_return_value(inv, NULL);
            return;
        }
    }
    q.serial = ++B.serial;
    q.ours = d->d.busy == OB_BT_PAIRING;
    if (!strcmp(method, "AuthorizeService"))
        q.kind = OB_BT_ASK_SERVICE;
    else if (!strcmp(method, "RequestAuthorization")) {
        /* the click that started it said so */
        if (q.ours) { g_dbus_method_invocation_return_value(inv, NULL); return; }
        q.kind = OB_BT_ASK_ALLOW;
    } else if (!strcmp(method, "RequestConfirmation")) {
        q.kind = OB_BT_ASK_CONFIRM;
        g_variant_get_child(args, 1, "u", &number);
        g_snprintf(q.code, sizeof q.code, "%06u", number);
    } else if (!strcmp(method, "RequestPasskey"))
        q.kind = OB_BT_ASK_DIGITS;
    else if (!strcmp(method, "RequestPinCode"))
        q.kind = OB_BT_ASK_PIN;
    else {
        q.kind = OB_BT_ASK_SHOW;
        waits = FALSE;
        if (!strcmp(method, "DisplayPasskey")) {
            g_variant_get_child(args, 1, "u", &number);
            g_variant_get_child(args, 2, "q", &entered);
            g_snprintf(q.code, sizeof q.code, "%06u", number);
            q.entered = MIN(entered, 6);
        } else {
            g_variant_get_child(args, 1, "&s", &pin);
            g_strlcpy(q.code, pin, sizeof q.code);
            if (!g_str_is_ascii(q.code)) { refuse(inv); return; }
        }
    }
    if (B.asking) {
        /* the same number again, with more of it typed */
        if (!waits && !B.waiting && !strcmp(B.asker, device)) {
            q.serial = B.question.serial;
            B.question = q;
            g_dbus_method_invocation_return_value(inv, NULL);
            changed();
        } else refuse(inv);
        return;
    }
    B.asking = TRUE;
    B.asker = g_strdup(device);
    B.question = q;
    if (!q.ours)        /* those end with the pairing */
        B.question_timer = g_timeout_add_seconds(QUESTION_SECS, question_late,
                                                 NULL);
    if (waits) B.waiting = inv;
    else g_dbus_method_invocation_return_value(inv, NULL);
    changed();
}

static void agent_registered(GObject *src, GAsyncResult *res, gpointer data)
{
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res,
                                                NULL);

    if (!r) return;
    g_variant_unref(r);
    if (g_cancellable_is_cancelled(data)) return;
    /* for the devices that ask on their own; the last to say so is it, and the
       one before comes back when that one goes */
    ask("/org/bluez", AGENTS, "RequestDefaultAgent",
        g_variant_new("(o)", AGENT_PATH), CALL_MS, NULL, NULL);
}

static void agent_start(void)
{
    static const GDBusInterfaceVTable calls = { agent_call, NULL, NULL };
    GDBusNodeInfo *info;

    if (!B.agent) {
        info = g_dbus_node_info_new_for_xml(agent_xml, NULL);
        B.agent = g_dbus_connection_register_object(
            B.conn, AGENT_PATH, info->interfaces[0], &calls, NULL, NULL, NULL);
        g_dbus_node_info_unref(info);
    }
    if (B.agent)
        ask("/org/bluez", AGENTS, "RegisterAgent",
            g_variant_new("(os)", AGENT_PATH, "KeyboardDisplay"), CALL_MS,
            agent_registered, B.cancel);
}

const ObBtQuestion *bluetooth_question(void)
{
    const Device *d = B.asking ? g_hash_table_lookup(B.devices, B.asker) : NULL;

    if (!d) return NULL;
    B.question.label = d->d.label;
    return &B.question;
}

void bluetooth_answer(const gchar *text)
{
    Device *d = B.asking ? g_hash_table_lookup(B.devices, B.asker) : NULL;
    GDBusMethodInvocation *inv = B.waiting;
    GVariant *value = NULL;

    if (!d) return;
    if (!text) {
        /* that it isn't paired now is what was wanted */
        if (d->d.busy == OB_BT_PAIRING) {
            d->gave_up = TRUE;
            if (!inv)
                ask(d->d.path, DEVICE, "CancelPairing", NULL, CALL_MS, NULL,
                    NULL);
        }
        question_end();
        return;
    }
    if (!inv) return;       /* the device is what ends it */
    if (B.question.kind == OB_BT_ASK_DIGITS)
        value = g_variant_new("(u)", (guint32)
                              MIN(g_ascii_strtoull(text, NULL, 10), 999999));
    else if (B.question.kind == OB_BT_ASK_PIN)
        value = g_variant_new("(s)", text);
    if (B.question.kind == OB_BT_ASK_SERVICE) d->welcome = TRUE;
    B.waiting = NULL;
    g_dbus_method_invocation_return_value(inv, value);
    question_end();
}

/* ---- what is answered ----------------------------------------------------- */

void bluetooth_startup(void (*changed_)(void))
{
    if (B.changed) return;
    B.changed = changed_;
    B.adapters = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                       adapter_free);
    B.devices = g_hash_table_new_full(g_str_hash, g_str_equal, NULL,
                                      device_free);
    B.shown = g_ptr_array_new();
    bus_connect();
}

void bluetooth_shutdown(void)
{
    if (!B.changed) return;
    bus_leave();
    search_stopped();
    if (B.retry) g_source_remove(B.retry);
    if (B.idle) g_source_remove(B.idle);
    g_ptr_array_free(B.shown, TRUE);
    g_hash_table_destroy(B.devices);
    g_hash_table_destroy(B.adapters);
    g_free(B.search_on);
    memset(&B, 0, sizeof B);
}

gboolean bluetooth_present(void)
{
    return adapter_path() != NULL;
}

gboolean bluetooth_powered(void)
{
    const gchar *path = adapter_path();

    return path && ((Adapter*)g_hash_table_lookup(B.adapters, path))->powered;
}

gboolean bluetooth_switching(void)
{
    return B.switching;
}

const gchar *bluetooth_error(void)
{
    return B.error;
}

guint bluetooth_count(void)
{
    return B.shown ? B.shown->len : 0;
}

const ObBtDevice *bluetooth_nth(guint n)
{
    return n < bluetooth_count() ? g_ptr_array_index(B.shown, n) : NULL;
}

guint bluetooth_connected(void)
{
    guint i, n = 0;

    for (i = 0; i < bluetooth_count(); ++i)
        n += bluetooth_nth(i)->connected;
    return n;
}

gboolean bluetooth_searching(void)
{
    return B.searching;
}
