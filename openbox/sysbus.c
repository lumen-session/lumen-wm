/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   sysbus.c for the Openbox window manager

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

#include "sysbus.h"

#define OBJECTS   "org.freedesktop.DBus.ObjectManager"
#define PROPS     "org.freedesktop.DBus.Properties"
#define CALL_MS   10000

#ifndef RECONNECT_SECS
#define RECONNECT_SECS  5
#endif

struct _SysBus {
    const gchar       *name, *manager;
    const SysBusCalls *calls;
    GDBusConnection   *conn;
    GCancellable      *cancel;
    guint              watch, subs[4], retry;
    gulong             closed;
    gboolean           here;
};

static void bus_connect(SysBus *b);

static void on_added(GDBusConnection *c, const gchar *sender,
                     const gchar *path, const gchar *iface, const gchar *name,
                     GVariant *params, gpointer data)
{
    SysBus *b = data;
    const gchar *object;
    GVariant *ifaces;

    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(oa{sa{sv}})"))) return;
    g_variant_get(params, "(&o@a{sa{sv}})", &object, &ifaces);
    b->calls->object(object, ifaces);
    g_variant_unref(ifaces);
}

static void on_removed(GDBusConnection *c, const gchar *sender,
                       const gchar *path, const gchar *iface,
                       const gchar *name, GVariant *params, gpointer data)
{
    SysBus *b = data;
    const gchar *object, **gone;
    guint i;

    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(oas)"))) return;
    g_variant_get(params, "(&o^a&s)", &object, &gone);
    for (i = 0; gone[i]; ++i) b->calls->dropped(object, gone[i]);
    g_free(gone);
}

static void on_props(GDBusConnection *c, const gchar *sender,
                     const gchar *path, const gchar *iface, const gchar *name,
                     GVariant *params, gpointer data)
{
    SysBus *b = data;
    const gchar *which;
    GVariant *props;

    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(sa{sv}as)"))) return;
    g_variant_get(params, "(&s@a{sv}@as)", &which, &props, NULL);
    b->calls->props(path, which, props);
    g_variant_unref(props);
}

static void on_signal(GDBusConnection *c, const gchar *sender,
                      const gchar *path, const gchar *iface,
                      const gchar *name, GVariant *params, gpointer data)
{
    SysBus *b = data;

    b->calls->signal(path, iface, name, params);
}

static void got_objects(GObject *src, GAsyncResult *res, gpointer data)
{
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res,
                                                NULL);
    SysBus *b = data;
    GVariant *ifaces;
    GVariantIter *it;
    const gchar *path;

    /* cancelled too: b may be gone by now */
    if (!r) return;
    g_variant_get(r, "(a{oa{sa{sv}}})", &it);
    while (g_variant_iter_next(it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        b->calls->object(path, ifaces);
        g_variant_unref(ifaces);
    }
    g_variant_iter_free(it);
    g_variant_unref(r);
}

static void appeared(GDBusConnection *c, const gchar *name, const gchar *owner,
                     gpointer data)
{
    SysBus *b = data;

    b->here = TRUE;
    b->calls->here(owner);
    g_dbus_connection_call(c, b->name, b->manager, OBJECTS,
                           "GetManagedObjects", NULL,
                           G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_MS, b->cancel,
                           got_objects, b);
}

static void gone(SysBus *b)
{
    if (b->here) b->calls->gone();
    b->here = FALSE;
}

static void vanished(GDBusConnection *c, const gchar *name, gpointer data)
{
    gone(data);
}

static void bus_leave(SysBus *b)
{
    guint i;

    if (b->cancel) {
        g_cancellable_cancel(b->cancel);
        g_clear_object(&b->cancel);
    }
    if (!b->conn) return;
    gone(b);
    g_bus_unwatch_name(b->watch);
    for (i = 0; i < G_N_ELEMENTS(b->subs); ++i)
        if (b->subs[i])
            g_dbus_connection_signal_unsubscribe(b->conn, b->subs[i]);
    g_signal_handler_disconnect(b->conn, b->closed);
    g_clear_object(&b->conn);
}

static gboolean bus_again(gpointer data)
{
    SysBus *b = data;

    b->retry = 0;
    bus_connect(b);
    return FALSE;
}

static void bus_later(SysBus *b)
{
    if (!b->retry)
        b->retry = g_timeout_add_seconds(RECONNECT_SECS, bus_again, b);
}

static void bus_closed(GDBusConnection *c, gboolean vanished, GError *e,
                       gpointer data)
{
    bus_leave(data);
    bus_later(data);
}

static void bus_connected(GObject *src, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    GDBusConnection *c = g_dbus_connection_new_for_address_finish(res, &err);
    SysBus *b = data;

    if (!c) {
        /* when it was cancelled, b may be gone */
        if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_clear_object(&b->cancel);
            bus_later(b);
        }
        g_error_free(err);
        return;
    }
    b->conn = c;
    b->closed = g_signal_connect(c, "closed", G_CALLBACK(bus_closed), b);
    b->subs[0] = g_dbus_connection_signal_subscribe(
        c, b->name, OBJECTS, "InterfacesAdded", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_added, b, NULL);
    b->subs[1] = g_dbus_connection_signal_subscribe(
        c, b->name, OBJECTS, "InterfacesRemoved", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_removed, b, NULL);
    b->subs[2] = g_dbus_connection_signal_subscribe(
        c, b->name, PROPS, "PropertiesChanged", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_props, b, NULL);
    b->subs[3] = !b->calls->signal ? 0 : g_dbus_connection_signal_subscribe(
        c, b->name, b->calls->signals_of, NULL, NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_signal, b, NULL);
    b->watch = g_bus_watch_name_on_connection(
        c, b->name, G_BUS_NAME_WATCHER_FLAGS_NONE, appeared, vanished, b,
        NULL);
}

/* Not g_bus_get(): its connection ends the program when the bus goes */
static void bus_connect(SysBus *b)
{
    gchar *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, NULL,
                                                     NULL);

    if (!address) return;
    b->cancel = g_cancellable_new();
    g_dbus_connection_new_for_address(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, b->cancel,
        bus_connected, b);
    g_free(address);
}

SysBus *sysbus_new(const gchar *name, const gchar *manager,
                   const SysBusCalls *calls)
{
    SysBus *b = g_slice_new0(SysBus);

    b->name = name;
    b->manager = manager;
    b->calls = calls;
    bus_connect(b);
    return b;
}

void sysbus_free(SysBus *b)
{
    if (!b) return;
    bus_leave(b);
    if (b->retry) g_source_remove(b->retry);
    g_slice_free(SysBus, b);
}

gboolean sysbus_here(const SysBus *b)
{
    return b && b->here;
}

GDBusConnection *sysbus_connection(const SysBus *b)
{
    return b->conn;
}

void sysbus_call(SysBus *b, const gchar *path, const gchar *iface,
                 const gchar *method, GVariant *args, gint ms,
                 GAsyncReadyCallback done, gpointer data)
{
    g_dbus_connection_call(b->conn, b->name, path, iface, method, args, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, ms, b->cancel, done,
                           data);
}

void sysbus_set_bool(SysBus *b, const gchar *path, const gchar *iface,
                     const gchar *name, gboolean value,
                     GAsyncReadyCallback done, gpointer data)
{
    sysbus_call(b, path, PROPS, "Set",
                g_variant_new("(ssv)", iface, name,
                              g_variant_new_boolean(value)), CALL_MS, done,
                data);
}

gboolean sysbus_finish(GObject *src, GAsyncResult *res, GVariant **reply,
                       gchar **name, gchar **message)
{
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res,
                                                &err);

    *name = *message = NULL;
    if (reply) *reply = r;
    else if (r) g_variant_unref(r);
    if (!err) return TRUE;
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(err);
        return FALSE;
    }
    *name = g_dbus_error_get_remote_error(err);
    if (!*name) *name = g_strdup("");
    g_dbus_error_strip_remote_error(err);
    *message = g_strdup(err->message);
    g_error_free(err);
    return TRUE;
}
