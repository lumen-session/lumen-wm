/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   mpris.c for the Openbox window manager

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

#include "mpris.h"
#include <gio/gio.h>
#include <string.h>

#define PREFIX    "org.mpris.MediaPlayer2."
#define ROOT      "org.mpris.MediaPlayer2"
#define PLAYER    ROOT ".Player"
#define LIST      ROOT ".TrackList"
#define PATH      "/org/mpris/MediaPlayer2"
#define PROPS     "org.freedesktop.DBus.Properties"
#define CALL_MS   2000
#define PLAYERS   16      /* that are asked, */
#define TRACKS    100     /* and tracks after the one that plays */

/* A search for the player: all are asked, and the best is taken when the last
   has answered */
typedef struct {
    guint     waiting;
    gint      score;
    gchar    *name;
    GVariant *props;
} Look;

/* Which of them answers */
typedef struct {
    Look  *look;
    gchar *name;
} Asked;

static struct {
    void           (*changed)(void);   /* NULL when it is closed */
    GCancellable    *cancel;           /* all that was asked since it opened */
    GDBusConnection *bus;
    gchar           *title;            /* the island's */
    Look            *look;             /* the one that counts, or NULL */
    gchar           *name;             /* the player, or NULL */
    guint            subs[3];
    gchar           *track;            /* the id of what plays, or NULL */
    gboolean         asking, listing;  /* one of each at a time: what it tells
                                          meanwhile is asked for after it */
    gboolean         ask_again, list_again;
    gint64           position, at;     /* and when it was there; -1 */
    gdouble          rate;
    MprisNow         now;
} M;

static void look(void);
static void ask_player(void);
static void ask_list(void);

static void track_free(gpointer data)
{
    MprisTrack *t = data;

    g_free(t->id); g_free(t->title); g_free(t->artist);
    g_free(t);
}

/* The reply's only value, unpacked from its variant when it is in one, or NULL.
   *gone: it was closed meanwhile, and nothing here is to be touched. */
static GVariant *reply(GObject *bus, GAsyncResult *res, gboolean *gone)
{
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), res,
                                                &err);
    GVariant *v = NULL;

    *gone = err && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error(&err);
    if (!r) return NULL;
    if (g_variant_n_children(r)) v = g_variant_get_child_value(r, 0);
    g_variant_unref(r);
    if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_VARIANT)) {
        r = g_variant_get_variant(v);
        g_variant_unref(v);
        v = r;
    }
    return v;
}

static void call(const gchar *name, const gchar *path, const gchar *iface,
                 const gchar *method, GVariant *args, GAsyncReadyCallback done,
                 gpointer data)
{
    g_dbus_connection_call(M.bus, name, path, iface, method, args, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_MS, M.cancel,
                           done, data);
}

/* ---- what a player tells --------------------------------------------------- */

static gchar *text_of(GVariant *meta, const gchar *key)
{
    GVariant *v = meta ? g_variant_lookup_value(meta, key, NULL) : NULL;
    gchar *s = NULL;

    if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING))
        s = g_variant_dup_string(v, NULL);
    else if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_OBJECT_PATH))
        s = g_variant_dup_string(v, NULL);
    else if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING_ARRAY)) {
        const gchar **all = g_variant_get_strv(v, NULL);
        s = g_strjoinv(", ", (gchar**)all);
        g_free(all);
    }
    if (v) g_variant_unref(v);
    return s ? g_strstrip(s) : g_strdup("");
}

/* Players differ in what they count with */
static gint64 number_of(GVariant *dict, const gchar *key, gint64 none)
{
    GVariant *v = dict ? g_variant_lookup_value(dict, key, NULL) : NULL;
    gint64 n = none;

    if (!v) return none;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_INT64))
        n = g_variant_get_int64(v);
    else if (g_variant_is_of_type(v, G_VARIANT_TYPE_UINT64))
        n = (gint64)MIN(g_variant_get_uint64(v), (guint64)G_MAXINT64);
    else if (g_variant_is_of_type(v, G_VARIANT_TYPE_INT32))
        n = g_variant_get_int32(v);
    else if (g_variant_is_of_type(v, G_VARIANT_TYPE_DOUBLE)) {
        const gdouble d = g_variant_get_double(v);
        if (d > -1e15 && d < 1e15) n = (gint64)d;
    }
    g_variant_unref(v);
    return n;
}

static void took_props(GVariant *props)
{
    GVariant *meta = g_variant_lookup_value(props, "Metadata",
                                            G_VARIANT_TYPE_VARDICT);
    gchar *status = text_of(props, "PlaybackStatus");
    gchar *id = text_of(meta, "mpris:trackid");
    const gboolean other = g_strcmp0(id, M.track) != 0;

    g_free(M.now.title); g_free(M.now.artist); g_free(M.now.album);
    M.now.title = text_of(meta, "xesam:title");
    M.now.artist = text_of(meta, "xesam:artist");
    M.now.album = text_of(meta, "xesam:album");
    M.now.length = MAX(0, number_of(meta, "mpris:length", 0));
    M.now.playing = !strcmp(status, "Playing");
    M.now.shuffle = FALSE;
    g_variant_lookup(props, "Shuffle", "b", &M.now.shuffle);
    M.rate = 1;
    g_variant_lookup(props, "Rate", "d", &M.rate);
    if (!(M.rate > 0 && M.rate < 100)) M.rate = 1;
    M.position = number_of(props, "Position", -1);
    M.at = g_get_monotonic_time();
    g_free(M.track);
    M.track = id;
    g_free(status);
    if (meta) g_variant_unref(meta);
    /* what comes next is other too */
    if (other) ask_list();
    M.changed();
}

static void got_props(GObject *bus, GAsyncResult *res, gpointer data)
{
    gboolean gone;
    GVariant *v = reply(bus, res, &gone);

    if (v && !gone && M.name && !strcmp(M.name, data) &&
        g_variant_is_of_type(v, G_VARIANT_TYPE_VARDICT)) took_props(v);
    if (v) g_variant_unref(v);
    g_free(data);
    /* or that closed the card */
    if (gone || !M.changed) return;
    M.asking = FALSE;
    if (M.ask_again) ask_player();
}

static void ask_player(void)
{
    M.ask_again = M.asking;
    if (M.asking || !M.name) return;
    M.asking = TRUE;
    call(M.name, PATH, PROPS, "GetAll", g_variant_new("(s)", PLAYER),
         got_props, g_strdup(M.name));
}

/* ---- its list ------------------------------------------------------------- */

static void listed(void)
{
    M.listing = FALSE;
    if (M.list_again) ask_list();
}

static void got_tracks(GObject *bus, GAsyncResult *res, gpointer data)
{
    gboolean gone;
    GVariant *v = reply(bus, res, &gone);
    GPtrArray *next;
    gsize i;

    if (v && !gone && !g_strcmp0(M.track, data) &&
        g_variant_is_of_type(v, G_VARIANT_TYPE("aa{sv}")))
    {
        next = g_ptr_array_new_with_free_func(track_free);
        for (i = 0; i < g_variant_n_children(v) && i < TRACKS; ++i) {
            GVariant *meta = g_variant_get_child_value(v, i);
            MprisTrack *t = g_new0(MprisTrack, 1);
            t->id = text_of(meta, "mpris:trackid");
            t->title = text_of(meta, "xesam:title");
            t->artist = text_of(meta, "xesam:artist");
            if (!*t->title) {
                /* a file without tags: its name */
                gchar *url = text_of(meta, "xesam:url");
                gchar *base = g_path_get_basename(url);
                g_free(t->title);
                t->title = g_uri_unescape_string(base, NULL);
                if (!t->title || !g_utf8_validate(t->title, -1, NULL)) {
                    g_free(t->title);
                    t->title = g_strdup(base);
                }
                g_free(base);
                g_free(url);
            }
            if (g_variant_is_object_path(t->id)) g_ptr_array_add(next, t);
            else track_free(t);
            g_variant_unref(meta);
        }
        g_ptr_array_unref(M.now.next);
        M.now.next = next;
        M.changed();
    }
    if (v) g_variant_unref(v);
    g_free(data);
    /* unless that closed the card */
    if (!gone && M.changed) listed();
}

static void got_ids(GObject *bus, GAsyncResult *res, gpointer data)
{
    gboolean gone, more = FALSE;
    GVariant *v = reply(bus, res, &gone);

    if (gone) { if (v) g_variant_unref(v); g_free(data); return; }
    if (v && M.name && !g_strcmp0(M.track, data) &&
        g_variant_is_of_type(v, G_VARIANT_TYPE_OBJECT_PATH_ARRAY))
    {
        gsize n, i, from = 0;
        const gchar **ids = g_variant_get_objv(v, &n);
        for (i = 0; i < n && !from; ++i)
            if (!g_strcmp0(ids[i], M.track)) from = i + 1;
        if ((more = from < n))
            call(M.name, PATH, LIST, "GetTracksMetadata",
                 g_variant_new("(@ao)", g_variant_new_objv(
                                   ids + from, MIN(n - from, TRACKS))),
                 got_tracks, g_strdup(M.track));
        else if (M.now.next->len) {
            g_ptr_array_set_size(M.now.next, 0);
            M.changed();
        }
        g_free(ids);
    }
    if (v) g_variant_unref(v);
    g_free(data);
    if (!more && M.changed) listed();
}

/* A player without one answers with an error, and that is all */
static void ask_list(void)
{
    M.list_again = M.listing;
    if (M.listing || !M.name) return;
    M.listing = TRUE;
    call(M.name, PATH, PROPS, "Get", g_variant_new("(ss)", LIST, "Tracks"),
         got_ids, g_strdup(M.track));
}

/* ---- which player --------------------------------------------------------- */

static void got_signal(GDBusConnection *bus, const gchar *sender,
                       const gchar *path, const gchar *iface,
                       const gchar *signal, GVariant *args, gpointer data)
{
    (void)bus; (void)sender; (void)path; (void)data;
    if (!M.changed || !M.name) return;
    if (!strcmp(iface, LIST)) ask_list();
    else if (!strcmp(signal, "Seeked")) {
        if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(x)"))) return;
        g_variant_get(args, "(x)", &M.position);
        M.at = g_get_monotonic_time();
        M.changed();
    } else {
        /* VLC tells so of its list too */
        const gchar *of = "";
        if (g_variant_is_of_type(args, G_VARIANT_TYPE("(sa{sv}as)")))
            g_variant_get_child(args, 0, "&s", &of);
        if (!strcmp(of, LIST)) ask_list();
        else if (!strcmp(of, PLAYER)) ask_player();
    }
}

static void leave_player(void)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS(M.subs); ++i) {
        if (M.subs[i]) g_dbus_connection_signal_unsubscribe(M.bus, M.subs[i]);
        M.subs[i] = 0;
    }
    g_free(M.name);
    M.name = NULL;
    g_free(M.track);
    M.track = NULL;
    M.position = -1;
    g_ptr_array_set_size(M.now.next, 0);
}

static void take_player(const gchar *name, GVariant *props)
{
    static const gchar *const of[][2] = {
        { PROPS, "PropertiesChanged" }, { PLAYER, "Seeked" }, { LIST, NULL }
    };
    guint i;

    if (g_strcmp0(name, M.name)) {
        leave_player();
        M.name = g_strdup(name);
        for (i = 0; i < G_N_ELEMENTS(of); ++i)
            M.subs[i] = g_dbus_connection_signal_subscribe(
                M.bus, name, of[i][0], of[i][1], PATH, NULL,
                G_DBUS_SIGNAL_FLAGS_NONE, got_signal, NULL, NULL);
    }
    took_props(props);
}

static void look_free(Look *l)
{
    if (l->props) g_variant_unref(l->props);
    g_free(l->name);
    g_free(l);
}

/* One less to wait for */
static void look_step(Look *l, gboolean gone)
{
    if (--l->waiting) return;
    if (!gone && l == M.look) {
        M.look = NULL;
        if (l->name) take_player(l->name, l->props);
        else if (M.name) { leave_player(); M.changed(); }
    }
    look_free(l);
}

static void got_candidate(GObject *bus, GAsyncResult *res, gpointer data)
{
    Asked *a = data;
    Look *l = a->look;
    gboolean gone;
    GVariant *v = reply(bus, res, &gone);

    if (v && !gone && l == M.look &&
        g_variant_is_of_type(v, G_VARIANT_TYPE_VARDICT))
    {
        GVariant *meta = g_variant_lookup_value(v, "Metadata",
                                                G_VARIANT_TYPE_VARDICT);
        gchar *title = text_of(meta, "xesam:title");
        gchar *status = text_of(v, "PlaybackStatus");
        /* of two with that title, the one that plays; and without one, what
           plays has just gone on to another */
        const gint score = 2 * !strcmp(title, M.title) +
            !strcmp(status, "Playing");
        if (score > l->score) {
            l->score = score;
            g_free(l->name);
            l->name = g_strdup(a->name);
            if (l->props) g_variant_unref(l->props);
            l->props = g_variant_ref(v);
        }
        g_free(title);
        g_free(status);
        if (meta) g_variant_unref(meta);
    }
    if (v) g_variant_unref(v);
    look_step(l, gone);
    g_free(a->name);
    g_free(a);
}

static void got_names(GObject *bus, GAsyncResult *res, gpointer data)
{
    Look *l = data;
    gboolean gone;
    GVariant *v = reply(bus, res, &gone);

    if (v && !gone && l == M.look &&
        g_variant_is_of_type(v, G_VARIANT_TYPE_STRING_ARRAY))
    {
        const gchar **names = g_variant_get_strv(v, NULL);
        guint i, n = 0;
        for (i = 0; names[i] && n < PLAYERS; ++i) {
            Asked *a;
            if (!g_str_has_prefix(names[i], PREFIX)) continue;
            a = g_new0(Asked, 1);
            a->look = l;
            a->name = g_strdup(names[i]);
            ++l->waiting;
            ++n;
            call(names[i], PATH, PROPS, "GetAll",
                 g_variant_new("(s)", PLAYER), got_candidate, a);
        }
        g_free(names);
    }
    if (v) g_variant_unref(v);
    look_step(l, gone);
}

static void look(void)
{
    Look *l = g_new0(Look, 1);

    l->waiting = 1;
    M.look = l;
    call("org.freedesktop.DBus", "/org/freedesktop/DBus",
         "org.freedesktop.DBus", "ListNames", NULL, got_names, l);
}

static void got_bus(GObject *source, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_finish(res, &err);

    (void)source; (void)data;
    /* it would end the desktop with the bus */
    if (bus) g_dbus_connection_set_exit_on_close(bus, FALSE);
    if (bus && M.changed && !M.bus) {
        M.bus = bus;
        look();
    } else if (bus)
        g_object_unref(bus);
    g_clear_error(&err);
}

/* ---- from outside --------------------------------------------------------- */

void mpris_open(const gchar *title, void (*changed)(void))
{
    if (M.changed) {
        if (!strcmp(title, M.title)) return;
        g_free(M.title);
        M.title = g_strdup(title);
        if (M.bus) look();
        return;
    }
    M.changed = changed;
    M.title = g_strdup(title);
    M.cancel = g_cancellable_new();
    M.position = -1;
    M.now.next = g_ptr_array_new_with_free_func(track_free);
    g_bus_get(G_BUS_TYPE_SESSION, M.cancel, got_bus, NULL);
}

void mpris_close(void)
{
    if (!M.changed) return;
    g_cancellable_cancel(M.cancel);
    g_object_unref(M.cancel);
    if (M.bus) {
        leave_player();
        g_object_unref(M.bus);
    }
    g_free(M.title);
    g_free(M.now.title); g_free(M.now.artist); g_free(M.now.album);
    g_ptr_array_unref(M.now.next);
    memset(&M, 0, sizeof M);
}

const MprisNow *mpris_now(void)
{
    return M.name ? &M.now : NULL;
}

gint64 mpris_position(void)
{
    gint64 p = M.position;

    if (!M.name || p < 0) return -1;
    if (M.now.playing)
        p += (g_get_monotonic_time() - M.at) * M.rate;
    return M.now.length ? MIN(p, M.now.length) : p;
}

void mpris_play(guint next)
{
    const MprisTrack *t;

    if (!M.name || next >= M.now.next->len) return;
    t = g_ptr_array_index(M.now.next, next);
    /* asked for even if the card closes now */
    g_dbus_connection_call(M.bus, M.name, PATH, LIST, "GoTo",
                           g_variant_new("(o)", t->id), NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_MS, NULL,
                           NULL, NULL);
}
