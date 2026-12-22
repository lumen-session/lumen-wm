/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   network.c for the Openbox window manager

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

#include "network.h"
#include "panel-common.h"
#include "sysbus.h"
#include <string.h>

#define NM        "org.freedesktop.NetworkManager"
#define NM_PATH   "/org/freedesktop/NetworkManager"
#define DEVICE    NM ".Device"
#define WIRELESS  NM ".Device.Wireless"
#define AP        NM ".AccessPoint"
#define ACTIVE    NM ".Connection.Active"
#define PROFILE   NM ".Settings.Connection"
#define SETTINGS  NM ".settings"      /* the permissions' */
#define SECURITY  "802-11-wireless-security"

#define CALL_MS   10000
/* somebody may have to type a password to be allowed */
#define JOIN_MS   120000
#define SCAN_SECS 10
#ifndef SWITCH_SECS
#define SWITCH_SECS 15
#endif
/* a connection ended, and its device says why a moment before or after */
#define WHY_MS    500

enum { STATE_PREPARE = 40, STATE_ACTIVATED = 100, STATE_FAILED = 120 };
enum { ACTIVE_ACTIVATED = 2, ACTIVE_DEACTIVATED = 4 };
enum { ACTIVE_WHY_USER = 2, ACTIVE_WHY_NO_SECRETS = 9, ACTIVE_WHY_LOGIN = 10 };

typedef struct {
    gchar    *name;             /* its bytes, up to the first 0 */
    gchar    *hex;              /* all of them */
    guint     strength, flags, wpa, rsn;
} Ap;

typedef struct {
    guint     type, state;
    gboolean  managed;
    gchar    *active, *ap;      /* paths; "/" for none */
    gchar   **aps, **available;
    gint64    last_scan;
} Dev;

typedef struct {
    gchar       *hex, *name;    /* NULL when it isn't for Wi-Fi */
    NetSecurity  security;
    guint64      used;
} Profile;

typedef struct {
    ObNetwork n;
    gchar    *ap, *profile;     /* what to connect with */
} Net;

/* A connection that was asked for here. The calls under way hold it too. */
typedef struct {
    gint         refs;
    gchar       *key, *device, *ap, *profile, *password;
    NetSecurity  security;
    gchar       *active;        /* once it is known */
    gchar       *created;       /* the profile made for it */
    GVariant    *before;        /* the saved one's settings, and its secrets or */
    GVariant    *secrets;       /* NULL, until the new password is known good */
    gboolean     updated;       /* they are to be put back if it isn't */
    guint        why;           /* waits for the reason */
    gboolean     connected;     /* it went well */
} Join;

static struct {
    SysBus      *bus;
    void       (*changed)(void);
    GHashTable  *devs, *aps, *profiles, *actives;   /* by path; an active one
                                                       has its profile's path */
    GPtrArray   *nets;          /* of Net, in their order */
    GHashTable  *errors;        /* key: text */
    GHashTable  *wrong;         /* keys whose password isn't right */
    gchar       *dev;           /* the card in use, or NULL */
    gboolean     powered, hardware, switching, want;
    const gchar *error;
    Join        *join;          /* the one that counts */
    gchar       *leaving;       /* the key of the one being disconnected */
    gboolean     search, searching;
    gboolean     own_only;      /* may save connections for this user alone */
    guint        idle, scan, slow;
} N;

static void join_end(const gchar *error, gboolean password);
static void join_give_up(void);
static void join_done(void);

/* ---- what NetworkManager tells -------------------------------------------- */

static void ap_free(gpointer data)
{
    Ap *a = data;

    g_free(a->name); g_free(a->hex);
    g_slice_free(Ap, a);
}

static void dev_free(gpointer data)
{
    Dev *d = data;

    g_free(d->active); g_free(d->ap);
    g_strfreev(d->aps); g_strfreev(d->available);
    g_slice_free(Dev, d);
}

static void profile_free(gpointer data)
{
    Profile *p = data;

    g_free(p->hex); g_free(p->name);
    g_slice_free(Profile, p);
}

static void net_free(gpointer data)
{
    Net *n = data;

    g_free(n->n.key); g_free(n->n.label);
    g_free(n->ap); g_free(n->profile);
    g_slice_free(Net, n);
}

/* The bytes of a network's name. FALSE for a hidden one: none, or zeros. */
static gboolean read_ssid(GVariant *v, gchar **name, gchar **hex)
{
    gsize len, i;
    const guchar *b;
    GString *s;

    if (!g_variant_is_of_type(v, G_VARIANT_TYPE_BYTESTRING)) return FALSE;
    b = g_variant_get_fixed_array(v, &len, 1);
    if (!len || !b[0]) return FALSE;
    s = g_string_new(NULL);
    for (i = 0; i < len; ++i) g_string_append_printf(s, "%02x", b[i]);
    g_free(*name);
    g_free(*hex);
    *name = g_strndup((const gchar*)b, len);
    *hex = g_string_free(s, FALSE);
    return TRUE;
}

static gchar *net_key_of(const gchar *hex, NetSecurity security)
{
    return g_strdup_printf("%s:%d", hex, security);
}

static gchar *ap_key(const Ap *a)
{
    return net_key_of(a->hex, net_security(a->flags, a->wpa, a->rsn));
}

static gboolean some(const gchar *path)
{
    return path && path[0] == '/' && path[1];
}

static Dev *device(void)
{
    return N.dev ? g_hash_table_lookup(N.devs, N.dev) : NULL;
}

/* The card to show: the same one while it can be used, else one that is
   connected, else the first */
static void pick_device(void)
{
    GHashTableIter it;
    gpointer path, value;
    const gchar *best = NULL;
    Dev *d = device(), *b = NULL;

    if (d && d->managed) return;
    g_hash_table_iter_init(&it, N.devs);
    while (g_hash_table_iter_next(&it, &path, &value)) {
        gboolean on, best_on;
        d = value;
        if (d->type != 2 || !d->managed) continue;
        on = d->state == STATE_ACTIVATED;
        best_on = b && b->state == STATE_ACTIVATED;
        if (!b || (on && !best_on) ||
            (on == best_on && strcmp(path, best) < 0)) {
            best = path;
            b = d;
        }
    }
    g_free(N.dev);
    N.dev = g_strdup(best);
}

/* The saved connection to use for a network: one that this card can, then the
   one used last */
static const gchar *profile_for(const Dev *d, const gchar *hex,
                                NetSecurity security)
{
    GHashTableIter it;
    gpointer path, value;
    const gchar *best = NULL;
    const Profile *b = NULL;
    gboolean best_can = FALSE;

    g_hash_table_iter_init(&it, N.profiles);
    while (g_hash_table_iter_next(&it, &path, &value)) {
        const Profile *p = value;
        gboolean can;
        if (!p->hex || strcmp(p->hex, hex) || p->security != security) continue;
        can = d->available &&
            g_strv_contains((const gchar *const*)d->available, path);
        if (!b || (can && !best_can) ||
            (can == best_can && (p->used > b->used ||
             (p->used == b->used && strcmp(path, best) < 0)))) {
            best = path;
            b = p;
            best_can = can;
        }
    }
    return best;
}

static Net *net_find(GPtrArray *nets, const gchar *key)
{
    guint i;

    for (i = 0; nets && i < nets->len; ++i) {
        Net *n = g_ptr_array_index(nets, i);
        if (!strcmp(n->n.key, key)) return n;
    }
    return NULL;
}

static Net *net_add(GPtrArray *nets, const gchar *key, const gchar *name,
                    const gchar *hex, NetSecurity security, const Dev *d)
{
    Net *n = g_slice_new0(Net);

    n->n.key = g_strdup(key);
    n->n.label = panel_label(name, "?");
    n->n.security = security;
    n->profile = g_strdup(profile_for(d, hex, security));
    n->n.saved = n->profile != NULL;
    n->n.asks = (security == NET_WEP || security == NET_PASSWORD) &&
        (!n->n.saved || g_hash_table_contains(N.wrong, key));
    n->n.error = g_hash_table_lookup(N.errors, key);
    g_ptr_array_add(nets, n);
    return n;
}

static gint net_compare(gconstpointer a, gconstpointer b)
{
    const ObNetwork *x = &(*(Net *const*)a)->n, *y = &(*(Net *const*)b)->n;

    return net_order(x->connected, x->saved, x->strength, x->label,
                     y->connected, y->saved, y->strength, y->label);
}

/* Keep the order there was, with the new ones last */
static void keep_order(GPtrArray *nets)
{
    GPtrArray *was = g_ptr_array_new();
    guint i, j;

    g_ptr_array_sort(nets, net_compare);
    for (i = 0; N.nets && i < N.nets->len; ++i) {
        Net *n = net_find(nets, ((Net*)g_ptr_array_index(N.nets, i))->n.key);
        if (n) g_ptr_array_add(was, n);
    }
    for (i = 0; i < nets->len; ++i) {
        Net *n = g_ptr_array_index(nets, i);
        for (j = 0; j < was->len && g_ptr_array_index(was, j) != n; ++j);
        if (j == was->len) g_ptr_array_add(was, n);
    }
    for (i = 0; i < nets->len; ++i)
        nets->pdata[i] = was->pdata[i];
    g_ptr_array_free(was, TRUE);
}

/* The key of what the card is connected or connecting to, or NULL */
static gchar *current(const Dev *d, GPtrArray *nets)
{
    const Ap *a = some(d->ap) ? g_hash_table_lookup(N.aps, d->ap) : NULL;
    const gchar *path;
    const Profile *p;
    gchar *key;

    if (a && a->hex) return ap_key(a);
    /* between two access points, or a hidden one */
    path = some(d->active) ? g_hash_table_lookup(N.actives, d->active) : NULL;
    p = path ? g_hash_table_lookup(N.profiles, path) : NULL;
    if (!p || !p->hex) return NULL;
    key = net_key_of(p->hex, p->security);
    if (!net_find(nets, key)) {
        const Net *was = net_find(N.nets, key);
        net_add(nets, key, p->name, p->hex, p->security, d)->n.strength =
            was ? was->n.strength : 0;
    }
    return key;
}

static void rebuild(void)
{
    GPtrArray *nets = g_ptr_array_new_with_free_func(net_free);
    const Dev *d;
    gchar *now = NULL;
    Net *n;
    gint i;

    pick_device();
    d = device();
    if (N.join && (!d || strcmp(N.join->device, N.dev))) join_give_up();
    for (i = 0; d && N.powered && d->aps && d->aps[i]; ++i) {
        const Ap *a = g_hash_table_lookup(N.aps, d->aps[i]);
        const gboolean used = a && !g_strcmp0(d->ap, d->aps[i]);
        gchar *key;
        if (!a || !a->hex) continue;
        key = ap_key(a);
        n = net_find(nets, key);
        if (!n) n = net_add(nets, key, a->name, a->hex,
                            net_security(a->flags, a->wpa, a->rsn), d);
        /* the signal of the one in use, else of the best */
        if (!n->ap || used ||
            (g_strcmp0(d->ap, n->ap) && a->strength > n->n.strength)) {
            g_free(n->ap);
            n->ap = g_strdup(d->aps[i]);
            n->n.strength = a->strength;
        }
        g_free(key);
    }
    if (d && N.powered && d->state >= STATE_PREPARE &&
        d->state <= STATE_ACTIVATED)
        now = current(d, nets);
    n = now ? net_find(nets, now) : NULL;
    if (n && d->state == STATE_ACTIVATED) {
        n->n.connected = TRUE;
        n->n.asks = FALSE;
        n->n.error = NULL;
        g_hash_table_remove(N.errors, now);
        g_hash_table_remove(N.wrong, now);
        if (N.join && !strcmp(N.join->key, now)) join_done();
    } else if (n && !N.join) n->n.busy = OB_NET_CONNECTING;
    if (N.join && (n = net_find(nets, N.join->key)))
        n->n.busy = OB_NET_CONNECTING;
    if (N.leaving) {
        if (g_strcmp0(now, N.leaving)) {
            g_free(N.leaving);
            N.leaving = NULL;
        } else if ((n = net_find(nets, N.leaving)))
            n->n.busy = OB_NET_DISCONNECTING;
    }
    g_free(now);
    if (N.search && N.nets) keep_order(nets);
    else g_ptr_array_sort(nets, net_compare);
    if (N.nets) g_ptr_array_free(N.nets, TRUE);
    N.nets = nets;
}

static gboolean tell(gpointer data)
{
    N.idle = 0;
    rebuild();
    N.changed();
    return FALSE;
}

/* What is asked of a call's own is told after it, and once for many changes */
static void changed(void)
{
    if (!N.idle) N.idle = g_idle_add(tell, NULL);
}

static void take_string(gchar **to, GVariant *v)
{
    g_free(*to);
    *to = g_variant_dup_string(v, NULL);
}

static void take_dev(const gchar *path, const gchar *iface, GVariant *props)
{
    Dev *d = g_hash_table_lookup(N.devs, path);
    const gchar *name;
    GVariantIter it;
    GVariant *v;

    g_variant_iter_init(&it, props);
    while (g_variant_iter_next(&it, "{&sv}", &name, &v)) {
        if (!strcmp(iface, DEVICE)) {
            if (!strcmp(name, "DeviceType")) d->type = g_variant_get_uint32(v);
            else if (!strcmp(name, "State")) d->state = g_variant_get_uint32(v);
            else if (!strcmp(name, "Managed"))
                d->managed = g_variant_get_boolean(v);
            else if (!strcmp(name, "ActiveConnection"))
                take_string(&d->active, v);
            else if (!strcmp(name, "AvailableConnections")) {
                g_strfreev(d->available);
                d->available = g_variant_dup_objv(v, NULL);
            }
        } else if (!strcmp(name, "ActiveAccessPoint")) take_string(&d->ap, v);
        else if (!strcmp(name, "AccessPoints")) {
            g_strfreev(d->aps);
            d->aps = g_variant_dup_objv(v, NULL);
        } else if (!strcmp(name, "LastScan")) {
            const gint64 t = g_variant_get_int64(v);
            if (t != d->last_scan && !g_strcmp0(path, N.dev))
                N.searching = FALSE;
            d->last_scan = t;
        }
        g_variant_unref(v);
    }
}

static void take_ap(const gchar *path, GVariant *props)
{
    Ap *a = g_hash_table_lookup(N.aps, path);
    const gchar *name;
    GVariantIter it;
    GVariant *v;

    g_variant_iter_init(&it, props);
    while (g_variant_iter_next(&it, "{&sv}", &name, &v)) {
        if (!strcmp(name, "Ssid")) read_ssid(v, &a->name, &a->hex);
        else if (!strcmp(name, "Strength"))
            a->strength = MIN(g_variant_get_byte(v), 100);
        else if (!strcmp(name, "Flags")) a->flags = g_variant_get_uint32(v);
        else if (!strcmp(name, "WpaFlags")) a->wpa = g_variant_get_uint32(v);
        else if (!strcmp(name, "RsnFlags")) a->rsn = g_variant_get_uint32(v);
        g_variant_unref(v);
    }
}

static void switch_end(void)
{
    N.switching = FALSE;
    if (N.slow) g_source_remove(N.slow);
    N.slow = 0;
}

static void take_manager(GVariant *props)
{
    g_variant_lookup(props, "WirelessHardwareEnabled", "b", &N.hardware);
    if (g_variant_lookup(props, "WirelessEnabled", "b", &N.powered)) {
        if (N.switching && N.powered == N.want) switch_end();
        N.error = NULL;
    }
}

/* What a saved connection is for */
static void got_profile(GObject *src, GAsyncResult *res, gpointer data)
{
    gchar *path = data, *name, *message, *mgmt = NULL;
    GVariant *r, *all, *set, *v;
    Profile *p;

    if (sysbus_finish(src, res, &r, &name, &message)) {
        g_free(name);
        g_free(message);
        p = r ? g_hash_table_lookup(N.profiles, path) : NULL;
        if (p && g_variant_is_of_type(r, G_VARIANT_TYPE("(a{sa{sv}})"))) {
            all = g_variant_get_child_value(r, 0);
            g_clear_pointer(&p->hex, g_free);
            g_clear_pointer(&p->name, g_free);
            set = g_variant_lookup_value(all, "802-11-wireless", NULL);
            if (set) {
                gchar *mode = NULL;
                g_variant_lookup(set, "mode", "s", &mode);
                v = g_variant_lookup_value(set, "ssid", NULL);
                /* not those that make a network of their own */
                if (v && (!mode || !strcmp(mode, "infrastructure")))
                    read_ssid(v, &p->name, &p->hex);
                if (v) g_variant_unref(v);
                g_free(mode);
                g_variant_unref(set);
            }
            if ((set = g_variant_lookup_value(all, SECURITY, NULL))) {
                g_variant_lookup(set, "key-mgmt", "s", &mgmt);
                g_variant_unref(set);
            }
            p->security = net_saved_security(mgmt);
            g_free(mgmt);
            if ((set = g_variant_lookup_value(all, "connection", NULL))) {
                g_variant_lookup(set, "timestamp", "t", &p->used);
                g_variant_unref(set);
            }
            g_variant_unref(all);
            changed();
        }
        if (r) g_variant_unref(r);
    }
    g_free(path);
}

static void read_profile(const gchar *path)
{
    if (sysbus_here(N.bus))
        sysbus_call(N.bus, path, PROFILE, "GetSettings", NULL, CALL_MS,
                    got_profile, g_strdup(path));
}

/* Who may not save a connection for everybody may do it for themselves,
   without the password of an administrator */
static void got_permissions(GObject *src, GAsyncResult *res, gpointer data)
{
    gchar *name, *message, *all = NULL, *own = NULL;
    GVariant *r, *dict;

    if (!sysbus_finish(src, res, &r, &name, &message)) return;
    g_free(name);
    g_free(message);
    if (r && g_variant_is_of_type(r, G_VARIANT_TYPE("(a{ss})"))) {
        dict = g_variant_get_child_value(r, 0);
        g_variant_lookup(dict, SETTINGS ".modify.system", "s", &all);
        g_variant_lookup(dict, SETTINGS ".modify.own", "s", &own);
        N.own_only = g_strcmp0(all, "yes") && !g_strcmp0(own, "yes");
        g_variant_unref(dict);
        g_free(all);
        g_free(own);
    }
    if (r) g_variant_unref(r);
}

static void read_permissions(void)
{
    sysbus_call(N.bus, NM_PATH, NM, "GetPermissions", NULL, CALL_MS,
                got_permissions, NULL);
}

static void here(const gchar *owner)
{
    N.powered = N.hardware = TRUE;
    N.own_only = FALSE;
    read_permissions();
}

static void gone(void)
{
    if (N.join) join_end(NULL, FALSE);
    g_hash_table_remove_all(N.devs);
    g_hash_table_remove_all(N.aps);
    g_hash_table_remove_all(N.profiles);
    g_hash_table_remove_all(N.actives);
    g_hash_table_remove_all(N.errors);
    g_hash_table_remove_all(N.wrong);
    g_clear_pointer(&N.dev, g_free);
    g_clear_pointer(&N.leaving, g_free);
    switch_end();
    N.searching = FALSE;
    N.error = NULL;
    changed();
}

static void take_object(const gchar *path, GVariant *ifaces)
{
    const gchar *iface;
    GVariantIter it;
    GVariant *props;

    g_variant_iter_init(&it, ifaces);
    while (g_variant_iter_next(&it, "{&s@a{sv}}", &iface, &props)) {
        if (!strcmp(iface, NM)) take_manager(props);
        else if (!strcmp(iface, DEVICE) || !strcmp(iface, WIRELESS)) {
            if (!g_hash_table_contains(N.devs, path))
                g_hash_table_insert(N.devs, g_strdup(path), g_slice_new0(Dev));
            take_dev(path, iface, props);
        } else if (!strcmp(iface, AP)) {
            if (!g_hash_table_contains(N.aps, path))
                g_hash_table_insert(N.aps, g_strdup(path), g_slice_new0(Ap));
            take_ap(path, props);
        } else if (!strcmp(iface, ACTIVE)) {
            gchar *of = NULL;
            g_variant_lookup(props, "Connection", "o", &of);
            g_hash_table_replace(N.actives, g_strdup(path), of);
        } else if (!strcmp(iface, PROFILE)) {
            if (!g_hash_table_contains(N.profiles, path))
                g_hash_table_insert(N.profiles, g_strdup(path),
                                    g_slice_new0(Profile));
            read_profile(path);
        }
        g_variant_unref(props);
    }
    changed();
}

static void props_changed(const gchar *path, const gchar *iface,
                          GVariant *props)
{
    if (!strcmp(iface, NM)) take_manager(props);
    else if (!strcmp(iface, DEVICE) || !strcmp(iface, WIRELESS)) {
        if (!g_hash_table_contains(N.devs, path)) return;
        take_dev(path, iface, props);
    } else if (!strcmp(iface, AP)) {
        if (!g_hash_table_contains(N.aps, path)) return;
        take_ap(path, props);
    } else return;
    changed();
}

/* ---- connecting ----------------------------------------------------------- */

static void join_unref(Join *j)
{
    if (--j->refs) return;
    if (j->password) {
        net_password_wipe(j->password, strlen(j->password));
        g_free(j->password);
    }
    g_free(j->key); g_free(j->device); g_free(j->ap); g_free(j->profile);
    g_free(j->active); g_free(j->created);
    if (j->before) g_variant_unref(j->before);
    if (j->secrets) g_variant_unref(j->secrets);
    g_slice_free(Join, j);
}

/* The secret as NetworkManager is to keep it: with the connection, for there
   may be no program to ask for it */
static void add_secret(GVariantBuilder *b, const Join *j)
{
    const gboolean wep = j->security == NET_WEP;

    g_variant_builder_add(b, "{sv}", wep ? "wep-key0" : "psk",
                          g_variant_new_string(j->password));
    g_variant_builder_add(b, "{sv}", wep ? "wep-key-flags" : "psk-flags",
                          g_variant_new_uint32(0));
}

/* Its settings as they were, but for the password: the new one, or those there
   were when it is to be put back */
static GVariant *join_settings(const Join *j, gboolean back)
{
    static const gchar *skip[] = { "psk", "psk-flags", "wep-key0",
                                   "wep-key-flags", NULL };
    GVariantBuilder all, one;
    GVariantIter it, in;
    const gchar *section, *name;
    GVariant *props, *v, *old = back && j->secrets ?
        g_variant_lookup_value(j->secrets, SECURITY, NULL) : NULL;

    g_variant_builder_init(&all, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_iter_init(&it, j->before);
    while (g_variant_iter_next(&it, "{&s@a{sv}}", &section, &props)) {
        const gboolean its = !strcmp(section, SECURITY);
        g_variant_builder_init(&one, G_VARIANT_TYPE("a{sv}"));
        g_variant_iter_init(&in, props);
        while (g_variant_iter_next(&in, "{&sv}", &name, &v)) {
            if (back ? !its || !old || !g_variant_lookup(old, name, "*", NULL)
                : !its || !g_strv_contains(skip, name))
                g_variant_builder_add(&one, "{sv}", name, v);
            g_variant_unref(v);
        }
        if (its && old) {
            g_variant_iter_init(&in, old);
            while (g_variant_iter_next(&in, "{&sv}", &name, &v)) {
                g_variant_builder_add(&one, "{sv}", name, v);
                g_variant_unref(v);
            }
        }
        if (its && !back) add_secret(&one, j);
        g_variant_builder_add(&all, "{sa{sv}}", section, &one);
        g_variant_unref(props);
    }
    if (old) g_variant_unref(old);
    return g_variant_new("(a{sa{sv}})", &all);
}

/* The password that was saved is the one to keep */
static void join_restore(Join *j)
{
    if (!j->updated) return;
    j->updated = FALSE;
    sysbus_call(N.bus, j->profile, PROFILE, "Update", join_settings(j, TRUE),
                JOIN_MS, NULL, NULL);
}

/* What was made or begun for one that isn't wanted any more */
static void join_undo(Join *j)
{
    if (!sysbus_here(N.bus)) return;
    if (j->created)
        sysbus_call(N.bus, j->created, PROFILE, "Delete", NULL, CALL_MS, NULL,
                    NULL);
    else if (j->active)
        sysbus_call(N.bus, NM_PATH, NM, "DeactivateConnection",
                    g_variant_new("(o)", j->active), CALL_MS, NULL, NULL);
    join_restore(j);
}

/* It is over: with a reason when it failed. A profile that was made for it is
   not kept then. */
static void join_end(const gchar *error, gboolean password)
{
    Join *j = N.join;

    N.join = NULL;
    if (j->why) g_source_remove(j->why);
    j->why = 0;
    if (error) {
        g_hash_table_replace(N.errors, g_strdup(j->key), (gpointer)error);
        if (j->created) join_undo(j);
        else if (sysbus_here(N.bus)) join_restore(j);
    }
    if (password) g_hash_table_add(N.wrong, g_strdup(j->key));
    join_unref(j);
    changed();
}

static void join_give_up(void)
{
    /* when nothing of it is known yet, joined() undoes it */
    join_undo(N.join);
    join_end(NULL, FALSE);
}

/* It is connected. Its call may not have answered yet. */
static void join_done(void)
{
    N.join->connected = TRUE;
    g_hash_table_remove(N.wrong, N.join->key);
    join_end(NULL, FALSE);
}

static void join_failed(guint reason)
{
    const gchar *text = net_reason_text(reason);

    if (!text) join_give_up();
    else join_end(text, net_reason_password(reason, N.join->security));
}

/* No reason came: something else took its place */
static gboolean join_no_why(gpointer data)
{
    N.join->why = 0;
    join_give_up();
    return FALSE;
}

static void on_signal(const gchar *path, const gchar *iface, const gchar *name,
                      GVariant *args)
{
    guint now, was, reason;

    if (!strcmp(iface, PROFILE) && !strcmp(name, "Updated")) {
        if (g_hash_table_contains(N.profiles, path)) read_profile(path);
        return;
    }
    if (!strcmp(iface, NM) && !strcmp(name, "CheckPermissions"))
        read_permissions();
    if (!N.join || strcmp(name, "StateChanged")) return;
    if (!strcmp(iface, DEVICE) && !strcmp(path, N.join->device) &&
        g_variant_is_of_type(args, G_VARIANT_TYPE("(uuu)"))) {
        g_variant_get(args, "(uuu)", &now, &was, &reason);
        /* until its call answers, it is another one's */
        if (now == STATE_FAILED && N.join->active)
            join_failed(reason ? reason : 1);
    } else if (!strcmp(iface, ACTIVE) && !g_strcmp0(path, N.join->active) &&
               g_variant_is_of_type(args, G_VARIANT_TYPE("(uu)"))) {
        g_variant_get(args, "(uu)", &now, &reason);
        /* whatever the access point is called: an open network may have an
           encrypted one of another name behind */
        if (now == ACTIVE_ACTIVATED) join_done();
        if (now != ACTIVE_DEACTIVATED) return;
        if (reason == ACTIVE_WHY_USER) join_give_up();
        else if (reason == ACTIVE_WHY_NO_SECRETS || reason == ACTIVE_WHY_LOGIN)
            join_failed(7);
        else if (!N.join->why)
            N.join->why = g_timeout_add(WHY_MS, join_no_why, NULL);
    }
}

static void dropped(const gchar *path, const gchar *iface)
{
    if (!strcmp(iface, DEVICE)) g_hash_table_remove(N.devs, path);
    else if (!strcmp(iface, AP)) g_hash_table_remove(N.aps, path);
    else if (!strcmp(iface, PROFILE)) g_hash_table_remove(N.profiles, path);
    else if (!strcmp(iface, ACTIVE)) {
        g_hash_table_remove(N.actives, path);
        if (N.join && !g_strcmp0(N.join->active, path) && !N.join->why)
            N.join->why = g_timeout_add(WHY_MS, join_no_why, NULL);
    } else return;
    changed();
}

/* The end of a call for a connection. FALSE when it isn't to go on: it was
   given up, or it failed and that is told. */
static gboolean join_goes(Join *j, GObject *src, GAsyncResult *res,
                          GVariant **r)
{
    gchar *name, *message;
    const gchar *text;

    *r = NULL;
    if (!sysbus_finish(src, res, r, &name, &message)) return FALSE;
    if (name && N.join == j) {
        text = net_error_text(name, message);
        /* the password can be given again */
        join_end(text, net_error_password(name, message));
    }
    if (name) { g_free(name); g_free(message); return FALSE; }
    return TRUE;
}

static void joined(GObject *src, GAsyncResult *res, gpointer data)
{
    Join *j = data;
    GVariant *r;

    if (join_goes(j, src, res, &r)) {
        if (g_variant_is_of_type(r, G_VARIANT_TYPE("(oo)")))
            g_variant_get(r, "(oo)", &j->created, &j->active);
        else if (g_variant_is_of_type(r, G_VARIANT_TYPE("(o)")))
            g_variant_get(r, "(o)", &j->active);
        if (N.join == j) {
            const Dev *d = device();
            /* the signal may have come before this */
            if (d && d->state == STATE_ACTIVATED &&
                !g_strcmp0(d->active, j->active)) join_done();
        } else if (!j->connected) join_undo(j);
        changed();
    }
    if (r) g_variant_unref(r);
    join_unref(j);
}

static void join_activate(Join *j)
{
    ++j->refs;
    sysbus_call(N.bus, NM_PATH, NM, "ActivateConnection",
                g_variant_new("(ooo)", j->profile, j->device, j->ap), JOIN_MS,
                joined, j);
}

static void updated(GObject *src, GAsyncResult *res, gpointer data)
{
    Join *j = data;
    GVariant *r;

    if (join_goes(j, src, res, &r)) {
        j->updated = TRUE;
        if (N.join == j) join_activate(j);
        else join_undo(j);
    }
    if (r) g_variant_unref(r);
    join_unref(j);
}

/* The password there was, when NetworkManager keeps it and tells */
static void got_secrets(GObject *src, GAsyncResult *res, gpointer data)
{
    Join *j = data;
    gchar *name, *message;
    GVariant *r;

    if (sysbus_finish(src, res, &r, &name, &message)) {
        g_free(name);
        g_free(message);
        if (r && g_variant_is_of_type(r, G_VARIANT_TYPE("(a{sa{sv}})")))
            j->secrets = g_variant_get_child_value(r, 0);
        if (r) g_variant_unref(r);
        if (N.join == j) {
            ++j->refs;
            sysbus_call(N.bus, j->profile, PROFILE, "Update",
                        join_settings(j, FALSE), JOIN_MS, updated, j);
        }
    }
    join_unref(j);
}

/* A saved connection's settings, to put the new password in them */
static void got_settings(GObject *src, GAsyncResult *res, gpointer data)
{
    Join *j = data;
    GVariant *r;

    if (join_goes(j, src, res, &r) && N.join == j &&
        g_variant_is_of_type(r, G_VARIANT_TYPE("(a{sa{sv}})"))) {
        j->before = g_variant_get_child_value(r, 0);
        ++j->refs;
        sysbus_call(N.bus, j->profile, PROFILE, "GetSecrets",
                    g_variant_new("(s)", SECURITY), JOIN_MS, got_secrets, j);
    }
    if (r) g_variant_unref(r);
    join_unref(j);
}

static void join(const Net *n, const gchar *password)
{
    Join *j = g_slice_new0(Join);
    GVariantBuilder all, one;

    if (N.join) join_give_up();
    j->refs = 1;
    j->key = g_strdup(n->n.key);
    j->device = g_strdup(N.dev);
    j->ap = g_strdup(n->ap ? n->ap : "/");
    j->profile = g_strdup(n->profile);
    j->password = g_strdup(password);
    j->security = n->n.security;
    N.join = j;
    if (!n->profile) {
        /* the rest it completes from the access point */
        g_variant_builder_init(&all, G_VARIANT_TYPE("a{sa{sv}}"));
        if (password) {
            g_variant_builder_init(&one, G_VARIANT_TYPE("a{sv}"));
            add_secret(&one, j);
            g_variant_builder_add(&all, "{sa{sv}}", SECURITY, &one);
        }
        if (N.own_only) {
            gchar *who[] = { g_strdup_printf("user:%s:", g_get_user_name()),
                             NULL };
            g_variant_builder_init(&one, G_VARIANT_TYPE("a{sv}"));
            g_variant_builder_add(&one, "{sv}", "permissions",
                g_variant_new_strv((const gchar *const*)who, 1));
            g_variant_builder_add(&all, "{sa{sv}}", "connection", &one);
            g_free(who[0]);
        }
        ++j->refs;
        sysbus_call(N.bus, NM_PATH, NM, "AddAndActivateConnection",
                    g_variant_new("(a{sa{sv}}oo)", &all, j->device, j->ap),
                    JOIN_MS, joined, j);
    } else if (password) {
        ++j->refs;
        sysbus_call(N.bus, j->profile, PROFILE, "GetSettings", NULL, CALL_MS,
                    got_settings, j);
    } else join_activate(j);
}

static void left(GObject *src, GAsyncResult *res, gpointer data)
{
    gchar *name, *message;

    if (!sysbus_finish(src, res, NULL, &name, &message)) return;
    if (name && N.leaving && !g_str_has_suffix(name, ".NotActive")) {
        g_hash_table_replace(N.errors, g_strdup(N.leaving),
                             (gpointer)net_error_text(name, message));
        g_clear_pointer(&N.leaving, g_free);
    }
    g_free(name);
    g_free(message);
    changed();
}

gboolean network_use(const gchar *key, const gchar *password)
{
    const Net *n = net_find(N.nets, key);

    if (!n || !device() || !sysbus_here(N.bus)) return FALSE;
    /* what was typed for it is late: it connected, or is about to */
    if (password && (n->n.connected || n->n.busy != OB_NET_IDLE)) return TRUE;
    if (N.join && !strcmp(N.join->key, key)) join_give_up();
    else if (n->n.connected || n->n.busy == OB_NET_CONNECTING) {
        if (N.leaving) return TRUE;
        /* so that it doesn't connect by itself again */
        N.leaving = g_strdup(key);
        sysbus_call(N.bus, N.dev, DEVICE, "Disconnect", NULL, CALL_MS, left,
                    NULL);
    } else if ((n->n.asks && (!password || (!*password && !n->n.saved))) ||
               (n->n.security == NET_SETUP && !n->n.saved)) return FALSE;
    else {
        g_hash_table_remove_all(N.errors);
        join(n, n->n.asks && *password ? password : NULL);
    }
    changed();
    return TRUE;
}

/* ---- the card ------------------------------------------------------------- */

static void switched(GObject *src, GAsyncResult *res, gpointer data)
{
    gchar *name, *message;

    if (!sysbus_finish(src, res, NULL, &name, &message)) return;
    if (!name) return;      /* the property tells when it is */
    switch_end();
    N.error = net_error_text(name, message);
    g_free(name);
    g_free(message);
    changed();
}

static gboolean switch_slow(gpointer data)
{
    N.slow = 0;
    switch_end();
    N.error = net_error_text(NULL, NULL);
    changed();
    return FALSE;
}

void network_set_powered(gboolean on)
{
    if (!network_present() || N.switching || N.powered == !!on) return;
    if (on && !N.hardware) {
        N.error = net_error_text("rfkill.Blocked", NULL);
        changed();
        return;
    }
    N.switching = TRUE;
    N.slow = g_timeout_add_seconds(SWITCH_SECS, switch_slow, NULL);
    N.want = !!on;
    N.error = NULL;
    sysbus_set_bool(N.bus, NM_PATH, NM, "WirelessEnabled", on, switched, NULL);
    changed();
}

static void scanned(GObject *src, GAsyncResult *res, gpointer data)
{
    gchar *name, *message;

    if (!sysbus_finish(src, res, NULL, &name, &message)) return;
    /* it did a moment ago: what there is, is there */
    if (name) { N.searching = FALSE; changed(); }
    g_free(name);
    g_free(message);
}

static gboolean scan(gpointer data)
{
    const gboolean can = network_present() && N.powered;

    /* the next one is due: nothing came of the last */
    N.searching = can && !data;
    if (can)
        sysbus_call(N.bus, N.dev, WIRELESS, "RequestScan",
                    g_variant_new("(a{sv})", NULL), CALL_MS, scanned, NULL);
    changed();
    return TRUE;
}

void network_search(gboolean on)
{
    if (N.scan) g_source_remove(N.scan);
    N.scan = 0;
    if (N.search && !on) {
        /* they were seen */
        g_hash_table_remove_all(N.errors);
        N.error = NULL;
        changed();
    }
    N.search = on;
    N.searching = FALSE;
    if (!on || !N.bus) return;
    N.scan = g_timeout_add_seconds(SCAN_SECS, scan, &N);
    scan(NULL);
}

gboolean network_searching(void)
{
    return N.searching;
}

gboolean network_here(void)
{
    return sysbus_here(N.bus);
}

gboolean network_present(void)
{
    return network_here() && N.dev;
}

gboolean network_powered(void)
{
    return N.powered && N.hardware;
}

gboolean network_switching(void)
{
    return N.switching;
}

const gchar *network_error(void)
{
    return N.error;
}

guint network_count(void)
{
    return N.nets ? N.nets->len : 0;
}

const ObNetwork *network_nth(guint n)
{
    return n < network_count() ? &((Net*)g_ptr_array_index(N.nets, n))->n :
        NULL;
}

const ObNetwork *network_find(const gchar *key)
{
    const Net *n = net_find(N.nets, key);

    return n ? &n->n : NULL;
}

const ObNetwork *network_connected(void)
{
    guint i;

    for (i = 0; i < network_count(); ++i)
        if (network_nth(i)->connected) return network_nth(i);
    return NULL;
}

void network_startup(void (*changed_)(void))
{
    static const SysBusCalls calls = {
        here, gone, take_object, dropped, props_changed, on_signal, NULL
    };

    if (N.bus) { N.changed = changed_; return; }
    N.changed = changed_;
    N.devs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, dev_free);
    N.aps = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, ap_free);
    N.profiles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                       profile_free);
    N.actives = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    N.errors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    N.wrong = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    N.bus = sysbus_new(NM, "/org/freedesktop", &calls);
}

void network_shutdown(void)
{
    if (!N.bus) return;
    if (N.scan) g_source_remove(N.scan);
    sysbus_free(N.bus);
    if (N.idle) g_source_remove(N.idle);
    g_hash_table_destroy(N.devs);
    g_hash_table_destroy(N.aps);
    g_hash_table_destroy(N.profiles);
    g_hash_table_destroy(N.actives);
    g_hash_table_destroy(N.errors);
    g_hash_table_destroy(N.wrong);
    if (N.nets) g_ptr_array_free(N.nets, TRUE);
    g_free(N.dev);
    memset(&N, 0, sizeof N);
}
