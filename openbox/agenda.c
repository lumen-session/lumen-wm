/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   agenda.c for the Openbox window manager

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

/* A reminder is done with when the notification server has taken it, so what
   ends this program doesn't lose one. As for the alarms (alarms.c), the clock
   is looked at from time to time while one is to come, and there may be
   another window manager with the same file: a lock is held from before a
   reminder is shown until it is written that it was. */

#include "agenda.h"
#include "alarms.h"
#include "gettext.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define _(str) gettext(str)
#define N_(str) str

#define NAME  "org.freedesktop.Notifications"
#define PATH_ "/org/freedesktop/Notifications"

/* The tests don't wait as long */
#ifndef AGENDA_RETRY
#define AGENDA_RETRY 5          /* seconds, while nothing shows them */
#endif
#define RETRY_SLOW  (12 * AGENDA_RETRY)
#define PATIENCE    4           /* tries, before the bus starts one */
#ifndef LOOK_SECS
#define LOOK_SECS   30
#endif
#define SHOW_MS     60000
#define SOUND_MS    400         /* for the server to say it isn't to be seen */
#define CALL_MS     10000
#define SECOND      G_USEC_PER_SEC

static struct {
    gboolean         running, bus, unsaved, lost;
    gboolean         odd;       /* not all that the file says is known here */
    gchar           *data;      /* what it says; NULL when there is none */
    GFileMonitor    *monitor;
    gint             writing;   /* while one is changed: that lock, or -1 */
    gint             lock;      /* while one is told of, or -1 */
    void           (*changed)(void);
    GPtrArray       *all;
    guint            idle, timer;
    GDBusConnection *conn;
    GCancellable    *cancel;    /* while it runs */
    gboolean         connecting;
    guint            sub;
    gulong           closed;
    /* the one that is told of now */
    guint            asked;     /* its id, or 0 */
    guint            tries;
    gint64           retry;     /* not before, on the clock that only goes on */
    /* those that show since the last sound */
    GSList          *fresh;
    guint32          gone;      /* the last one that went by itself */
    guint            sound;
} G;

static void look(void);

static gboolean tell_changed(gpointer data)
{
    G.idle = 0;
    G.changed();
    return FALSE;
}

static void changed(void)
{
    if (!G.idle) G.idle = g_idle_add(tell_changed, NULL);
}

/* ---- the file ------------------------------------------------------------- */

static const gchar *repeats[] = { NULL, "week", "month", "year" };

static void event_free(gpointer data)
{
    AgendaEvent *e = data;

    g_free(e->name);
    g_free(e);
}

static gchar *file_name(const gchar *name)
{
    return g_build_filename(g_get_user_data_dir(), "lumen", name, NULL);
}

static AgendaEvent *find(guint id)
{
    guint i;

    for (i = 0; G.all && i < G.all->len; ++i)
        if (((AgendaEvent*)G.all->pdata[i])->id == id) return G.all->pdata[i];
    return NULL;
}

/* A time of the day in minutes; FALSE when it is none */
static gboolean read_time(const gchar *s, gint *to)
{
    gint h, m;
    gchar end;

    if (sscanf(s, "%d:%d%c", &h, &m, &end) != 2 || h < 0 || h > 23 || m < 0 ||
        m > 59) return FALSE;
    *to = h * 60 + m;
    return TRUE;
}

/* What a key says, or NULL; odd when it isn't text */
static gchar *read_text(GKeyFile *f, const gchar *group, const gchar *key,
                        gboolean *odd)
{
    GError *err = NULL;
    gchar *s = g_key_file_get_string(f, group, key, &err);

    if (err && !g_error_matches(err, G_KEY_FILE_ERROR,
                                G_KEY_FILE_ERROR_KEY_NOT_FOUND)) *odd = TRUE;
    g_clear_error(&err);
    return s;
}

/* And for a number, or none */
static gint64 read_number(GKeyFile *f, const gchar *group, const gchar *key,
                          gint64 none, gint64 most, gboolean *odd)
{
    GError *err = NULL;
    gint64 n;

    if (!g_key_file_has_key(f, group, key, NULL)) return none;
    n = g_key_file_get_int64(f, group, key, &err);
    if (!err && n >= 0 && n <= most) return n;
    g_clear_error(&err);
    *odd = TRUE;
    return none;
}

/* odd when there is anything that would be lost if it were written again */
static AgendaEvent *read_one(GKeyFile *f, const gchar *group, gboolean *odd)
{
    static const gchar *known[] = { "date", "start", "end", "repeat", "remind",
                                    "name", "from", "late", NULL };
    AgendaEvent *e = g_new0(AgendaEvent, 1);
    gchar *date = read_text(f, group, "date", odd);
    gchar *start = read_text(f, group, "start", odd);
    gchar *end = read_text(f, group, "end", odd);
    gchar *repeat = read_text(f, group, "repeat", odd);
    gchar **keys = g_key_file_get_keys(f, group, NULL, NULL);
    gint y, m, d, i;
    gchar more;
    gboolean good = date &&
        sscanf(date, "%d-%d-%d%c", &y, &m, &d, &more) == 3 &&
        y > 0 && y <= 9998 && m > 0 && m < 13 && d > 0 && d < 32 &&
        g_date_valid_dmy(d, m, y);

    for (i = 0; keys && keys[i]; ++i)
        if (!g_strv_contains(known, keys[i])) *odd = TRUE;
    if (good) {
        GDate g;
        g_date_clear(&g, 1);
        g_date_set_dmy(&g, d, m, y);
        e->date = g_date_get_julian(&g);
        good = agenda_valid(e->date);
    }
    e->start = e->end = AGENDA_ALL_DAY;
    if (start) {
        good = good && read_time(start, &e->start);
        e->end = e->start;
        if (end) good = good && read_time(end, &e->end);
    } else if (end) good = FALSE;
    if (repeat) {
        for (i = 1; i < AGENDA_REPEATS && strcmp(repeat, repeats[i]); ++i);
        if (i < AGENDA_REPEATS) e->repeat = i;
        else good = FALSE;
    }
    e->remind = read_number(f, group, "remind", AGENDA_NO_REMINDER,
                            AGENDA_REMIND_MAX, odd);
    e->name = read_text(f, group, "name", odd);
    if (e->name && !*e->name) { g_free(e->name); e->name = NULL; }
    /* one written by hand has none */
    e->from = read_number(f, group, "from", 0, G_MAXINT64, odd);
    e->late = read_number(f, group, "late", 0, G_MAXINT64, odd);
    g_strfreev(keys);
    g_free(date);
    g_free(start);
    g_free(end);
    g_free(repeat);
    if (good) return e;
    *odd = TRUE;
    event_free(e);
    return NULL;
}

/* What a file of these has that isn't there when it is written again, though
   nothing in it is wrong */
static gboolean has_comments(const gchar *data)
{
    for (; data; data = strchr(data, '\n')) {
        data += strspn(data, "\n \t\r");
        if (*data == '#') return TRUE;
    }
    return FALSE;
}

/* Two groups of a name are one for GKeyFile */
static guint count_groups(const gchar *data)
{
    guint n = 0;

    for (; data; data = strchr(data, '\n')) {
        data += strspn(data, "\n \t\r");
        n += *data == '[';
    }
    return n;
}

/* The events that data has; NULL when it is no such file. odd when there is
   anything else in it. */
static GPtrArray *parse(const gchar *data, gboolean *odd)
{
    GPtrArray *all = g_ptr_array_new_with_free_func(event_free);
    GKeyFile *f = g_key_file_new();
    gchar **groups;
    guint i, k, top = 0;

    *odd = FALSE;
    if (data && *data && !g_key_file_load_from_data(f, data, strlen(data),
                                                    G_KEY_FILE_NONE, NULL)) {
        *odd = TRUE;
        g_ptr_array_free(all, TRUE);
        g_key_file_free(f);
        return NULL;
    }
    groups = g_key_file_get_groups(f, NULL);
    if (count_groups(data) != g_strv_length(groups)) *odd = TRUE;
    for (i = 0; groups[i]; ++i) {
        AgendaEvent *e = all->len < AGENDA_MAX ?
            read_one(f, groups[i], odd) : NULL;
        if (!e) { *odd = TRUE; continue; }
        /* the same for all who read it */
        if (sscanf(groups[i], "event %u", &e->id) != 1 || e->id > 1000000)
            e->id = 0;
        for (k = 0; k < all->len; ++k)
            if (((AgendaEvent*)all->pdata[k])->id == e->id) e->id = 0;
        top = MAX(top, e->id);
        g_ptr_array_add(all, e);
    }
    for (k = 0; k < all->len; ++k) {
        AgendaEvent *e = all->pdata[k];
        if (!e->id) e->id = ++top;
    }
    g_strfreev(groups);
    g_key_file_free(f);
    return all;
}

/* What another wrote, if it did. Every AgendaEvent* from before is gone
   then. */
static gboolean reload(void)
{
    gchar *file = file_name("events.ini"), *data = NULL;
    GPtrArray *all, *was = G.all;
    GError *err = NULL;
    gsize len = 0;
    guint i;

    if (!g_file_get_contents(file, &data, &len, &err)) {
        const gboolean none = g_error_matches(err, G_FILE_ERROR,
                                              G_FILE_ERROR_NOENT);
        if (!none && !G.lost)
            g_message("Can't read the events: %s", err->message);
        g_error_free(err);
        /* what couldn't be written is still only here */
        if (none && G.unsaved) { g_free(file); return FALSE; }
        if (!none) {
            G.lost = G.odd = TRUE;
            g_free(file);
            return FALSE;
        }
    }
    g_free(file);
    if (!g_strcmp0(data, G.data)) { g_free(data); return FALSE; }
    g_free(G.data);
    G.data = data;
    if (data && strlen(data) != len) {
        all = NULL;
        G.odd = TRUE;
    } else all = parse(data, &G.odd);
    if (G.odd) {
        g_message("Not all of the file of events could be read");
        G.lost = TRUE;
    }
    G.odd |= has_comments(data);
    changed();
    if (!all) return FALSE;

    G.all = all;
    for (i = 0; i < was->len; ++i) {
        const AgendaEvent *old = was->pdata[i];
        AgendaEvent *e = find(old->id);
        if (e) e->behind = old->behind;
    }
    g_ptr_array_free(was, TRUE);
    return TRUE;
}

static void file_changed(GFileMonitor *m, GFile *a, GFile *b,
                         GFileMonitorEvent event, gpointer data)
{
    if (reload()) look();
}

static void write_time(GKeyFile *f, const gchar *group, const gchar *key,
                       gint t)
{
    gchar *s = g_strdup_printf("%02d:%02d", t / 60, t % 60);

    g_key_file_set_string(f, group, key, s);
    g_free(s);
}

static void save(void)
{
    gchar *file = file_name("events.ini"), *data;
    GKeyFile *f = g_key_file_new();
    GError *err = NULL;
    guint i;

    for (i = 0; i < G.all->len; ++i) {
        const AgendaEvent *e = G.all->pdata[i];
        gchar *group = g_strdup_printf("event %u", e->id), *s;
        GDate d;

        g_date_clear(&d, 1);
        g_date_set_julian(&d, e->date);
        s = g_strdup_printf("%04d-%02d-%02d", g_date_get_year(&d),
                            g_date_get_month(&d), g_date_get_day(&d));
        g_key_file_set_string(f, group, "date", s);
        g_free(s);
        if (e->start != AGENDA_ALL_DAY) {
            write_time(f, group, "start", e->start);
            if (e->end != e->start) write_time(f, group, "end", e->end);
        }
        if (e->repeat)
            g_key_file_set_string(f, group, "repeat", repeats[e->repeat]);
        if (e->remind >= 0)
            g_key_file_set_integer(f, group, "remind", e->remind);
        if (e->name) g_key_file_set_string(f, group, "name", e->name);
        if (e->from) g_key_file_set_int64(f, group, "from", e->from);
        if (e->late) g_key_file_set_int64(f, group, "late", e->late);
        g_free(group);
    }
    data = g_key_file_to_data(f, NULL, NULL);
    if (G.odd) {
        /* what isn't understood is kept, each time under another name */
        gchar *aside = g_strconcat(file, ".bad", NULL);
        for (i = 2; i < 100 && g_file_test(aside, G_FILE_TEST_EXISTS); ++i) {
            g_free(aside);
            aside = g_strdup_printf("%s.bad%u", file, i);
        }
        /* it stays in its place until the new one is there */
        if (link(file, aside) && g_rename(file, aside) && errno != ENOENT)
            g_message("Can't put %s aside: %s", file, g_strerror(errno));
        g_free(aside);
        G.odd = FALSE;
    }
    G.unsaved = !g_file_set_contents(file, data, -1, &err);
    if (G.unsaved) {
        g_message("Can't save the events: %s", err->message);
        g_error_free(err);
        g_free(data);
    } else {
        g_free(G.data);
        G.data = data;
    }
    g_free(file);
    g_key_file_free(f);
}

static gint open_lock(const gchar *name)
{
    gchar *file = file_name(name);
    const gint fd = open(file, O_RDWR | O_CREAT | O_CLOEXEC, 0600);

    g_free(file);
    return fd;
}

static void change_end(void)
{
    if (G.writing >= 0) close(G.writing);
    G.writing = -1;
}

/* Before any change to one: what is there now, and nobody else changes it until
   change_end() or settled(). One who has it and doesn't go on isn't waited for:
   the desktop stands still meanwhile. */
static void change_begin(void)
{
    const gint64 end = g_get_monotonic_time() + SECOND / 2;

    change_end();
    G.writing = open_lock("events.write");
    while (G.writing >= 0 && flock(G.writing, LOCK_EX | LOCK_NB) &&
           (errno == EWOULDBLOCK || errno == EINTR) &&
           g_get_monotonic_time() < end)
        g_usleep(1000);
    reload();
}

/* After any change to one */
static void settled(void)
{
    save();
    change_end();
    changed();
    look();
}

/* ---- the notification ----------------------------------------------------- */

static void unlock(void)
{
    if (G.lock >= 0) close(G.lock);
    G.lock = -1;
}

/* FALSE when another window manager is telling of one */
static gboolean lock(void)
{
    if (G.lock >= 0) return TRUE;
    G.lock = open_lock("events.lock");
    /* twice is better than never */
    if (G.lock < 0 || !flock(G.lock, LOCK_EX | LOCK_NB) ||
        errno != EWOULDBLOCK) return TRUE;
    unlock();
    return FALSE;
}

static void later(void)
{
    G.retry = g_get_monotonic_time() +
        (++G.tries > 12 ? RETRY_SLOW : AGENDA_RETRY) * (gint64)SECOND;
}

/* One for all that came together, unless none is to be seen: that is what a
   server does when it isn't to disturb */
static gboolean sound(gpointer data)
{
    static const gchar *const names[] = { "complete", "message-new-instant",
                                          "bell", NULL };
    static const gchar *const players[][2] = {
        { "paplay", "--property=media.role=event" },
        { "pw-play", "--media-role=Notification" },
        { "canberra-gtk-play", "-f" } };
    gchar *file = G.fresh ? alarms_sound_file(names) : NULL;
    guint i;

    G.sound = 0;
    g_slist_free(G.fresh);
    G.fresh = NULL;
    for (i = 0; file && i < G_N_ELEMENTS(players); ++i) {
        gchar *argv[] = { (gchar*)players[i][0], (gchar*)players[i][1], file,
                          NULL };
        if (g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH |
                          G_SPAWN_STDOUT_TO_DEV_NULL |
                          G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL))
            break;
    }
    g_free(file);
    return FALSE;
}

static void on_closed(GDBusConnection *c, const gchar *sender,
                      const gchar *path, const gchar *iface,
                      const gchar *name, GVariant *args, gpointer data)
{
    guint32 note, reason;

    if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(uu)"))) return;
    g_variant_get(args, "(uu)", &note, &reason);
    /* its answer may not be here yet */
    G.gone = note;
    G.fresh = g_slist_remove(G.fresh, GUINT_TO_POINTER(note));
}

static void showed(GObject *src, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res,
                                                &err);
    AgendaEvent *e;
    guint32 note = 0;
    guint id;

    if (v && g_variant_is_of_type(v, G_VARIANT_TYPE("(u)")))
        g_variant_get(v, "(u)", &note);
    if (v) g_variant_unref(v);
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(err);
        return;
    }
    g_clear_error(&err);
    id = G.asked;
    G.asked = 0;
    if (!note) {
        unlock();
        later();
        look();
        return;
    }
    G.tries = 0;
    G.retry = 0;
    if (note != G.gone)
        G.fresh = g_slist_prepend(G.fresh, GUINT_TO_POINTER(note));
    if (!G.sound) G.sound = g_timeout_add(SOUND_MS, sound, NULL);
    change_begin();
    if ((e = find(id))) {
        e->from = alarms_now();
        e->behind = 0;
        if (e->late <= e->from) e->late = 0;
        save();
    }
    change_end();
    unlock();
    look();
}

static void bus_drop(void)
{
    if (!G.conn) return;
    g_dbus_connection_signal_unsubscribe(G.conn, G.sub);
    g_signal_handler_disconnect(G.conn, G.closed);
    g_clear_object(&G.conn);
}

/* What was asked is answered with an error */
static void bus_closed(GDBusConnection *c, gboolean remote, GError *err,
                       gpointer data)
{
    bus_drop();
}

static void connected(GObject *src, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    GDBusConnection *c = g_dbus_connection_new_for_address_finish(res, &err);

    if (!c) {
        const gboolean stopped = g_error_matches(err, G_IO_ERROR,
                                                 G_IO_ERROR_CANCELLED);
        g_error_free(err);
        if (stopped) return;
        G.connecting = FALSE;
        later();
        look();
        return;
    }
    if (g_cancellable_is_cancelled(data)) { g_object_unref(c); return; }
    G.connecting = FALSE;
    G.conn = c;
    G.closed = g_signal_connect(c, "closed", G_CALLBACK(bus_closed), NULL);
    G.sub = g_dbus_connection_signal_subscribe(
        c, NAME, NAME, "NotificationClosed", PATH_, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_closed, NULL, NULL);
    look();
}

static void bus_connect(void)
{
    gchar *address;

    if (G.connecting) return;
    address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!address) { later(); return; }
    G.connecting = TRUE;
    g_dbus_connection_new_for_address(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, G.cancel,
        connected, G.cancel);
    g_free(address);
}

static void show(const AgendaEvent *e, guint32 on, gint64 now)
{
    const gboolean missed = agenda_over(e, on) <= now;
    GVariantBuilder actions, hints;
    gchar *hours = agenda_hours(e), *day = alarm_when_day(on, alarm_day(now));
    gchar *name = e->name ? g_markup_escape_text(e->name, -1) : NULL;
    gchar *body = missed && name ?
        g_strdup_printf("%s\n%s, %s", name, day, hours) :
        g_strdup_printf("%s, %s", day, hours);

    G.asked = e->id;
    G.gone = 0;             /* a server that began again repeats its numbers */
    g_variant_builder_init(&actions, G_VARIANT_TYPE("as"));
    g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&hints, "{sv}", "urgency", g_variant_new_byte(1));
    g_variant_builder_add(&hints, "{sv}", "suppress-sound",
                          g_variant_new_boolean(TRUE));
    g_dbus_connection_call(
        G.conn, NAME, PATH_, NAME, "Notify",
        g_variant_new("(susssasa{sv}i)", _("Calendar"), 0, "appointment-soon",
                      missed ? _("Missed event") : e->name ? e->name :
                      _("Event"), body, &actions, &hints, SHOW_MS),
        /* when the session begins the one it has may not be there yet, and the
           bus could start another in its place */
        NULL, G.tries < PATIENCE ? G_DBUS_CALL_FLAGS_NO_AUTO_START :
        G_DBUS_CALL_FLAGS_NONE, CALL_MS, G.cancel, showed, NULL);
    g_free(name);
    g_free(hours);
    g_free(day);
    g_free(body);
}

/* ---- the clock ------------------------------------------------------------ */

static gboolean timed(gpointer data)
{
    G.timer = 0;
    look();
    return FALSE;
}

/* The first that is to be told of now */
static const AgendaEvent *due(gint64 now, guint32 *day)
{
    guint i;

    for (i = 0; i < G.all->len; ++i) {
        AgendaEvent *e = G.all->pdata[i];

        /* the clock was wrong when it was told of, or is now */
        if (e->from <= now + 120) e->behind = 0;
        else if (!e->behind || e->behind > now + 120) e->behind = now;
    }
    for (i = 0; i < G.all->len; ++i)
        if ((*day = agenda_due(G.all->pdata[i], now))) return G.all->pdata[i];
    return NULL;
}

/* Tell of what is due, and see when to look again */
static void look(void)
{
    const gint64 now = alarms_now(), mono = g_get_monotonic_time();
    const AgendaEvent *e;
    gint64 wait = -1, wake;
    guint32 day;
    guint i;

    if (!G.running) return;
    if (G.timer) g_source_remove(G.timer);
    G.timer = 0;
    if (!G.bus || G.asked) return;      /* its answer looks again */

    e = due(now, &day);
    if (e && G.retry <= mono) {
        if (!G.conn) bus_connect();
        else if (!lock()) G.retry = mono + AGENDA_RETRY * (gint64)SECOND;
        else {
            /* who had it may have just told of it */
            if (reload()) e = due(now, &day);
            if (e) {
                show(e, day, now);
                return;
            }
            unlock();
        }
    }
    if (e && G.retry > mono) wait = (G.retry - mono) / 1000 + 1;
    for (i = 0; i < G.all->len; ++i) {
        const AgendaEvent *o = G.all->pdata[i];
        /* with none to come, the clock may still be set back */
        wake = agenda_wake(o, now);
        wake = wake ? (wake - now) * 1000 :
            o->remind < 0 ? -1 : LOOK_SECS * 1000;
        if (wake >= 0 && (wait < 0 || wake < wait)) wait = wake;
    }
    if (wait >= 0)
        G.timer = g_timeout_add(CLAMP(wait, 1, LOOK_SECS * 1000), timed, NULL);
}

/* ---- for the others ------------------------------------------------------- */

void agenda_startup(void (*tell)(void), gboolean bus)
{
    gchar *file, *dir;
    GFile *f;

    if (G.running) return;
    memset(&G, 0, sizeof G);
    G.running = TRUE;
    G.changed = tell;
    G.bus = bus;
    G.cancel = g_cancellable_new();
    G.lock = G.writing = -1;
    G.all = g_ptr_array_new_with_free_func(event_free);
    file = file_name("events.ini");
    dir = g_path_get_dirname(file);
    g_mkdir_with_parents(dir, 0700);
    f = g_file_new_for_path(file);
    G.monitor = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
    if (G.monitor)
        g_signal_connect(G.monitor, "changed", G_CALLBACK(file_changed), NULL);
    g_object_unref(f);
    g_free(dir);
    g_free(file);
    reload();
    look();
}

void agenda_shutdown(void)
{
    if (!G.running) return;
    G.running = FALSE;
    g_cancellable_cancel(G.cancel);
    g_object_unref(G.cancel);
    bus_drop();
    unlock();
    if (G.monitor) {
        g_signal_handlers_disconnect_by_func(G.monitor, file_changed, NULL);
        g_object_unref(G.monitor);
    }
    g_free(G.data);
    if (G.timer) g_source_remove(G.timer);
    if (G.idle) g_source_remove(G.idle);
    if (G.sound) g_source_remove(G.sound);
    g_slist_free(G.fresh);
    g_ptr_array_free(G.all, TRUE);
    memset(&G, 0, sizeof G);
}

guint agenda_count(guint32 day)
{
    guint i, n = 0;

    for (i = 0; G.all && i < G.all->len; ++i)
        n += agenda_on(G.all->pdata[i], day);
    return n;
}

static gint compare(gconstpointer a, gconstpointer b)
{
    return agenda_compare(*(AgendaEvent *const*)a, *(AgendaEvent *const*)b);
}

const AgendaEvent *agenda_nth(guint32 day, guint n)
{
    GPtrArray *on = g_ptr_array_new();
    const AgendaEvent *e;
    guint i;

    for (i = 0; G.all && i < G.all->len; ++i)
        if (agenda_on(G.all->pdata[i], day))
            g_ptr_array_add(on, G.all->pdata[i]);
    g_ptr_array_sort(on, compare);
    e = n < on->len ? on->pdata[n] : NULL;
    g_ptr_array_free(on, TRUE);
    return e;
}

const AgendaEvent *agenda_find(guint id)
{
    return find(id);
}

gboolean agenda_full(void)
{
    return G.all && G.all->len >= AGENDA_MAX;
}

const gchar *agenda_problem(void)
{
    return G.unsaved ? N_("They can't be saved") :
        G.lost ? N_("Some can't be read") : NULL;
}

guint agenda_set(const AgendaEvent *event)
{
    /* it may be one of those that a change by another takes away */
    const AgendaEvent want = *event;
    AgendaEvent *e;
    guint i, id = want.id;
    gchar *name;

    if (!G.running || !agenda_valid(want.date)) return 0;
    name = want.name ? g_strstrip(g_strdup(want.name)) : NULL;
    if (name && !*name) { g_free(name); name = NULL; }
    change_begin();
    e = id ? find(id) : NULL;
    if (id ? !e : G.all->len >= AGENDA_MAX) {
        change_end();
        g_free(name);
        look();
        return 0;
    }
    if (!e) {
        e = g_new0(AgendaEvent, 1);
        for (i = 0; i < G.all->len; ++i)
            id = MAX(id, ((AgendaEvent*)G.all->pdata[i])->id);
        g_ptr_array_add(G.all, e);
        ++id;
    }
    g_free(e->name);
    *e = want;
    e->id = id;
    e->name = name;
    e->behind = 0;
    e->from = alarms_now();
    e->late = agenda_late(e, e->from);
    settled();
    return id;
}

void agenda_remove(guint id)
{
    AgendaEvent *e;

    if (!G.running) return;
    change_begin();
    if (!(e = find(id))) { change_end(); look(); return; }
    g_ptr_array_remove(G.all, e);
    settled();
}
