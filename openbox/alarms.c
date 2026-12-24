/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   alarms.c for the Openbox window manager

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

/* An alarm is done with when it is answered, not when it rings: what ends this
   program in the middle doesn't lose one. A timer doesn't count the time that
   the computer is suspended, nor know when the clock is set, so the clock is
   looked at from time to time while there is an alarm on.

   There may be another window manager with the same file, on another screen.
   What it writes is read before anything is written here. Both know what is to
   ring, and can answer it; the one that holds the lock shows it and sounds. */

#include "alarms.h"
#include "gettext.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define _(str) gettext(str)
#define N_(str) str

#define NAME  "org.freedesktop.Notifications"
#define PATH_ "/org/freedesktop/Notifications"

/* The tests don't wait as long */
#ifndef RING_SECS
#define RING_SECS   300     /* of sound; and later than that it was missed */
#endif
#ifndef RETRY_SECS
#define RETRY_SECS  5       /* while nothing shows notifications */
#endif
#ifndef RETRY_SLOW
#define RETRY_SLOW  60
#endif
#define PATIENCE    4       /* tries, before the bus starts one */
/* What isn't seen here is left for another to ring, for a while */
#define YIELD_SECS  RETRY_SECS
#define YIELD_LATE  (6 * RETRY_SECS)    /* one that was missed is in no hurry */
#define LOOK_SECS   30
#define SNOOZE_SECS 600
#define CALL_MS     10000
#define SECOND      G_USEC_PER_SEC

/* One to be answered, or only to be told of */
typedef struct {
    guint    id;            /* the alarm's */
    gint64   at;
    gboolean missed;
    guint32  note;          /* the notification, once it shows */
    guint    asked;         /* the call for it that counts */
    /* on the clock that only goes on */
    gint64   until;         /* the sound's end */
    gint64   retry;         /* when to show it again, or 0 */
    guint    tries;
} Ring;

static struct {
    gboolean         running, bus, unsaved, lost;
    gboolean         odd;       /* not all that the file says is known here */
    gchar           *data;      /* what it says; NULL when there is none */
    GFileMonitor    *monitor;
    gint             lock;      /* or -1; while these are the ones to ring */
    gint        writing;    /* while one is changed: that lock, or -1 */
    gint64           waiting;   /* for the lock, from when */
    gboolean         server;    /* there is who shows notifications */
    void           (*changed)(void);
    GPtrArray       *all;
    GSList          *rings;
    guint            idle, timer, calls;
    GDBusConnection *conn;
    GCancellable    *cancel;    /* while it runs */
    gboolean         connecting;
    guint            watch, sub;
    gulong           closed;
    /* the sound */
    GPid             pid;
    guint            pipe, again, player;
    gint64           since;
} A;

static void look(void);
static Ring *ring_of(guint id);
static void ring_drop(Ring *r);

#ifdef ALARMS_TEST_CLOCK
gint64 ALARMS_TEST_CLOCK(void);
#define real_time ALARMS_TEST_CLOCK
#else
#define real_time g_get_real_time
#endif

gint64 alarms_now(void)
{
    return real_time() / SECOND;
}

static gboolean tell_changed(gpointer data)
{
    A.idle = 0;
    A.changed();
    return FALSE;
}

static void changed(void)
{
    if (!A.idle) A.idle = g_idle_add(tell_changed, NULL);
}

/* ---- the file ------------------------------------------------------------- */

static void alarm_free(gpointer data)
{
    ObAlarm *a = data;

    g_free(a->name);
    g_free(a);
}

static gchar *file_name(void)
{
    return g_build_filename(g_get_user_data_dir(), "lumen", "alarms.ini", NULL);
}

static gint compare(gconstpointer a, gconstpointer b)
{
    return alarm_compare(*(ObAlarm *const*)a, *(ObAlarm *const*)b);
}

static ObAlarm *find(guint id)
{
    guint i;

    for (i = 0; A.all && i < A.all->len; ++i)
        if (((ObAlarm*)A.all->pdata[i])->id == id) return A.all->pdata[i];
    return NULL;
}

static ObAlarm *read_one(GKeyFile *f, const gchar *group, gint64 now)
{
    static const gchar *names[] = { "mon", "tue", "wed", "thu", "fri", "sat",
                                    "sun" };
    ObAlarm *a = g_new0(ObAlarm, 1);
    gchar *time = g_key_file_get_string(f, group, "time", NULL);
    gchar *date = g_key_file_get_string(f, group, "date", NULL);
    gchar **days = g_key_file_get_string_list(f, group, "days", NULL, NULL);
    gint y, m, d, i, k;
    gchar end;
    gboolean good = time &&
        sscanf(time, "%d:%d%c", &a->hour, &a->minute, &end) == 2 &&
        a->hour >= 0 && a->hour < 24 && a->minute >= 0 && a->minute < 60;

    for (i = 0; days && days[i]; ++i)
        for (k = 0; k < 7; ++k)
            if (!g_ascii_strcasecmp(g_strstrip(days[i]), names[k]))
                a->days |= 1 << k;
    if (good && !a->days) {
        good = date && sscanf(date, "%d-%d-%d%c", &y, &m, &d, &end) == 3 &&
            y >= 1970 && y <= 9999 && m > 0 && d > 0 &&
            g_date_valid_dmy(d, m, y);
        if (good) {
            GDate g;
            g_date_clear(&g, 1);
            g_date_set_dmy(&g, d, m, y);
            a->date = g_date_get_julian(&g);
        }
    }
    a->name = g_key_file_get_string(f, group, "name", NULL);
    if (a->name && !*a->name) { g_free(a->name); a->name = NULL; }
    a->on = g_key_file_get_boolean(f, group, "on", NULL);
    a->snooze = MAX(0, g_key_file_get_int64(f, group, "snooze", NULL));
    /* one written by hand has nothing to catch up with */
    a->from = g_key_file_has_key(f, group, "from", NULL) ?
        g_key_file_get_int64(f, group, "from", NULL) : now;
    g_free(time);
    g_free(date);
    g_strfreev(days);
    if (good) return a;
    alarm_free(a);
    return NULL;
}

/* The alarms that data has; NULL when it is no such file. odd when there is
   anything else in it. */
static GPtrArray *parse(const gchar *data, gboolean *odd)
{
    const gint64 now = alarms_now();
    GPtrArray *all = g_ptr_array_new_with_free_func(alarm_free);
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
    for (i = 0; groups[i]; ++i) {
        ObAlarm *a = all->len < ALARMS_MAX ? read_one(f, groups[i], now) : NULL;
        if (!a) { *odd = TRUE; continue; }
        /* the same for all who read it */
        if (sscanf(groups[i], "alarm %u", &a->id) != 1 || a->id > 1000000)
            a->id = 0;
        for (k = 0; k < all->len; ++k)
            if (((ObAlarm*)all->pdata[k])->id == a->id) a->id = 0;
        top = MAX(top, a->id);
        g_ptr_array_add(all, a);
    }
    for (k = 0; k < all->len; ++k) {
        ObAlarm *a = all->pdata[k];
        if (!a->id) a->id = ++top;
    }
    g_strfreev(groups);
    g_key_file_free(f);
    return all;
}

/* What another wrote, if it did. Every ObAlarm* from before is gone then. */
static gboolean reload(void)
{
    const gint64 now = alarms_now();
    gchar *file = file_name(), *data = NULL;
    GPtrArray *all, *was = A.all;
    GError *err = NULL;
    GSList *it, *next;
    gsize len = 0;
    guint i;

    if (!g_file_get_contents(file, &data, &len, &err)) {
        const gboolean none = g_error_matches(err, G_FILE_ERROR,
                                              G_FILE_ERROR_NOENT);
        if (!none && !A.lost)
            g_message("Can't read the alarms: %s", err->message);
        g_error_free(err);
        if (!none) {
            A.lost = A.odd = TRUE;
            g_free(file);
            return FALSE;
        }
    }
    g_free(file);
    if (!g_strcmp0(data, A.data)) { g_free(data); return FALSE; }
    g_free(A.data);
    A.data = data;
    if (data && strlen(data) != len) {
        all = NULL;
        A.odd = TRUE;
    } else all = parse(data, &A.odd);
    if (A.odd) {
        g_message("Not all of the file of alarms could be read");
        A.lost = TRUE;
    }
    if (!all) { changed(); return FALSE; }

    A.all = all;
    for (i = 0; i < all->len; ++i) {
        ObAlarm *a = all->pdata[i];
        guint k;
        for (k = 0; k < was->len; ++k)
            if (((ObAlarm*)was->pdata[k])->id == a->id)
                a->behind = ((ObAlarm*)was->pdata[k])->behind;
    }
    g_ptr_array_free(was, TRUE);
    /* those that were answered there */
    for (it = A.rings; it; it = next) {
        Ring *r = it->data;
        ObAlarm *a = find(r->id);
        next = it->next;
        if (!a || !alarm_due(a, now)) ring_drop(r);
        else a->ringing = !r->missed;
    }
    g_ptr_array_sort(A.all, compare);
    changed();
    return TRUE;
}

static void file_changed(GFileMonitor *m, GFile *a, GFile *b,
                         GFileMonitorEvent event, gpointer data)
{
    if (reload()) look();
}

static void save(void)
{
    static const gchar *names[] = { "mon", "tue", "wed", "thu", "fri", "sat",
                                    "sun" };
    gchar *file = file_name(), *data;
    GKeyFile *f = g_key_file_new();
    GError *err = NULL;
    guint i, k;

    for (i = 0; i < A.all->len; ++i) {
        const ObAlarm *a = A.all->pdata[i];
        gchar *group = g_strdup_printf("alarm %u", a->id);
        gchar *s = g_strdup_printf("%02d:%02d", a->hour, a->minute);
        const gchar *days[7];

        g_key_file_set_string(f, group, "time", s);
        g_free(s);
        if (a->days) {
            gsize n = 0;
            for (k = 0; k < 7; ++k)
                if (a->days & 1 << k) days[n++] = names[k];
            g_key_file_set_string_list(f, group, "days", days, n);
        } else {
            GDate d;
            g_date_clear(&d, 1);
            g_date_set_julian(&d, a->date);
            s = g_strdup_printf("%04d-%02d-%02d", g_date_get_year(&d),
                                g_date_get_month(&d), g_date_get_day(&d));
            g_key_file_set_string(f, group, "date", s);
            g_free(s);
        }
        if (a->name) g_key_file_set_string(f, group, "name", a->name);
        g_key_file_set_boolean(f, group, "on", a->on);
        g_key_file_set_int64(f, group, "from", a->from);
        if (a->snooze) g_key_file_set_int64(f, group, "snooze", a->snooze);
        g_free(group);
    }
    data = g_key_file_to_data(f, NULL, NULL);
    if (A.odd) {
        /* what isn't understood is kept, each time under another name */
        gchar *aside = g_strconcat(file, ".bad", NULL);
        for (i = 2; i < 100 && g_file_test(aside, G_FILE_TEST_EXISTS); ++i) {
            g_free(aside);
            aside = g_strdup_printf("%s.bad%u", file, i);
        }
        if (g_rename(file, aside) && errno != ENOENT)
            g_message("Can't put %s aside: %s", file, g_strerror(errno));
        g_free(aside);
        A.odd = FALSE;
    }
    A.unsaved = !g_file_set_contents(file, data, -1, &err);
    if (A.unsaved) {
        g_message("Can't save the alarms: %s", err->message);
        g_error_free(err);
        g_free(data);
    } else {
        g_free(A.data);
        A.data = data;
    }
    g_free(file);
    g_key_file_free(f);
}

static void change_end(void)
{
    if (A.writing >= 0) close(A.writing);
    A.writing = -1;
}

/* Before any change to one: what is there now, and nobody else changes it until
   change_end() or settled(). One who has it and doesn't go on (stopped, a disk
   that hangs) isn't waited for, since the desktop stands still meanwhile. */
static void change_begin(void)
{
    gchar *file = g_build_filename(g_get_user_data_dir(), "lumen",
                                   "alarms.write", NULL);
    const gint64 end = g_get_monotonic_time() + SECOND / 2;

    change_end();
    A.writing = open(file, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    g_free(file);
    while (A.writing >= 0 && flock(A.writing, LOCK_EX | LOCK_NB) &&
           (errno == EWOULDBLOCK || errno == EINTR) &&
           g_get_monotonic_time() < end)
        g_usleep(1000);
    reload();
}

/* After any change to one */
static void settled(void)
{
    g_ptr_array_sort(A.all, compare);
    save();
    change_end();
    changed();
    look();
}

/* ---- who rings ------------------------------------------------------------ */

static void unlock(void)
{
    if (A.lock >= 0) close(A.lock);
    A.lock = -1;
    A.waiting = 0;
}

/* The kernel lets it go when who has it ends, however that is */
static gboolean lock(void)
{
    gchar *file = g_build_filename(g_get_user_data_dir(), "lumen",
                                   "alarms.lock", NULL);
    const gint fd = open(file, O_RDWR | O_CREAT | O_CLOEXEC, 0600);

    g_free(file);
    if (fd < 0) {
        /* twice is better than never */
        A.lock = open("/dev/null", O_RDONLY | O_CLOEXEC);
        return A.lock >= 0;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) && errno == EWOULDBLOCK) {
        close(fd);
        return FALSE;
    }
    A.lock = fd;
    return TRUE;
}

/* ---- the sound ------------------------------------------------------------ */

gchar *alarms_sound_file(const gchar *const *names)
{
    const gchar *const *dirs = g_get_system_data_dirs();
    guint i;
    gint d;

    for (i = 0; names[i]; ++i)
        for (d = -1; d < 0 || dirs[d]; ++d) {
            gchar *base = g_strconcat(names[i], ".oga", NULL);
            gchar *file = g_build_filename(
                d < 0 ? g_get_user_data_dir() : dirs[d], "sounds",
                "freedesktop", "stereo", base, NULL);
            g_free(base);
            if (g_file_test(file, G_FILE_TEST_IS_REGULAR)) return file;
            g_free(file);
        }
    return NULL;
}

static void sound_stop(void)
{
    if (A.pipe) g_source_remove(A.pipe);
    if (A.again) g_source_remove(A.again);
    /* its end of the pipe is open, so it is still that program */
    if (A.pid) kill(A.pid, SIGTERM);
    A.pipe = A.again = 0;
    A.pid = 0;
}

static gboolean sound_play(gpointer data);

static gboolean sound_ended(GIOChannel *c, GIOCondition cond, gpointer data)
{
    /* one that ends at once didn't sound: the next one may */
    const gboolean played = g_get_monotonic_time() - A.since > SECOND / 2;

    if (cond & G_IO_IN) {
        gchar buf[256];
        gsize n;
        if (g_io_channel_read_chars(c, buf, sizeof buf, &n, NULL) ==
            G_IO_STATUS_NORMAL) return TRUE;
    }
    A.pipe = 0;
    A.pid = 0;
    if (!played) ++A.player;
    A.again = g_timeout_add(played ? 300 : 1000, sound_play, NULL);
    return FALSE;
}

static gboolean sound_play(gpointer data)
{
    /* by way of a pipe, since who runs this may be who waits for children */
    static const gchar *players[][3] = {
        { "paplay", "--property=media.role=alarm", NULL },
        { "pw-play", "--media-role=Alarm", NULL },
        { "canberra-gtk-play", "-f", NULL } };
    static const gchar *const names[] = { "alarm-clock-elapsed", "complete",
                                          "bell", NULL };
    gchar *file = alarms_sound_file(names);
    guint i;
    gint out;

    A.again = 0;
    for (i = 0; file && i < G_N_ELEMENTS(players); ++i) {
        const gchar **p = players[(A.player + i) % G_N_ELEMENTS(players)];
        gchar *argv[] = { (gchar*)p[0], (gchar*)p[1], file, NULL };
        GIOChannel *c;

        if (!g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_SEARCH_PATH |
                                      G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                                      &A.pid, NULL, &out, NULL, NULL)) {
            A.pid = 0;
            continue;
        }
        A.player = (A.player + i) % G_N_ELEMENTS(players);
        A.since = g_get_monotonic_time();
        c = g_io_channel_unix_new(out);
        g_io_channel_set_close_on_unref(c, TRUE);
        g_io_channel_set_encoding(c, NULL, NULL);
        g_io_channel_set_flags(c, G_IO_FLAG_NONBLOCK, NULL);
        A.pipe = g_io_add_watch(c, G_IO_IN | G_IO_HUP | G_IO_ERR, sound_ended,
                                NULL);
        g_io_channel_unref(c);
        break;
    }
    if (!A.pid) A.again = g_timeout_add_seconds(LOOK_SECS, sound_play, NULL);
    g_free(file);
    return FALSE;
}

/* ---- the notification ----------------------------------------------------- */

static void ring_drop(Ring *r)
{
    if (r->note && A.conn)
        g_dbus_connection_call(A.conn, NAME, PATH_, NAME, "CloseNotification",
                               g_variant_new("(u)", r->note), NULL,
                               G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_MS, NULL,
                               NULL, NULL);
    A.rings = g_slist_remove(A.rings, r);
    g_free(r);
}

static Ring *ring_of(guint id)
{
    GSList *it;

    for (it = A.rings; it; it = it->next)
        if (((Ring*)it->data)->id == id) return it->data;
    return NULL;
}

/* It isn't to ring for what was until now */
static void done(ObAlarm *a)
{
    const gint64 now = alarms_now();

    if (!a->days && a->on && alarm_last(a, now)) a->on = FALSE;
    if (a->snooze <= now) a->snooze = 0;
    a->from = now;
    a->behind = 0;
    a->ringing = FALSE;
}

static void answered(guint id, gboolean snooze)
{
    ObAlarm *a;
    Ring *r;

    if (!A.running) return;
    change_begin();
    a = find(id);
    r = ring_of(id);

    if (!a || !r || r->missed) { change_end(); look(); return; }
    ring_drop(r);
    done(a);
    if (snooze) a->snooze = alarms_now() + SNOOZE_SECS;
    settled();
}

static void later(Ring *r)
{
    r->note = 0;
    r->retry = g_get_monotonic_time() +
        (++r->tries > 12 ? RETRY_SLOW : RETRY_SECS) * SECOND;
}

static void showed(GObject *src, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res,
                                                &err);
    const guint call = GPOINTER_TO_UINT(data);
    guint32 note = 0;
    GSList *it;
    Ring *r = NULL;

    if (v && g_variant_is_of_type(v, G_VARIANT_TYPE("(u)")))
        g_variant_get(v, "(u)", &note);
    if (v) g_variant_unref(v);
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(err);
        return;
    }
    g_clear_error(&err);
    for (it = A.rings; it && !r; it = it->next)
        if (((Ring*)it->data)->asked == call) r = it->data;
    if (!r) {
        /* it was answered in the panel meanwhile */
        if (note)
            g_dbus_connection_call(G_DBUS_CONNECTION(src), NAME, PATH_, NAME,
                                   "CloseNotification",
                                   g_variant_new("(u)", note), NULL,
                                   G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_MS,
                                   NULL, NULL, NULL);
        return;
    }
    r->asked = 0;
    if (!note) later(r);
    else if (r->missed) {
        const guint id = r->id;
        ObAlarm *a;
        ring_drop(r);           /* the notification stays: it isn't known */
        change_begin();
        if ((a = find(id))) done(a);
        settled();
        return;
    } else {
        r->note = note;
        r->tries = 0;
    }
    look();
}

static void bus_lost(void)
{
    GSList *it;

    for (it = A.rings; it; it = it->next) {
        Ring *r = it->data;
        r->asked = 0;
        later(r);
    }
}

static void bus_drop(void)
{
    A.server = FALSE;
    if (!A.conn) return;
    g_bus_unwatch_name(A.watch);
    g_dbus_connection_signal_unsubscribe(A.conn, A.sub);
    g_signal_handler_disconnect(A.conn, A.closed);
    g_clear_object(&A.conn);
}

static void bus_closed(GDBusConnection *c, gboolean remote, GError *err,
                       gpointer data)
{
    bus_drop();
    bus_lost();
    look();
}

/* Who shows them ended, and they with it */
static void gone(GDBusConnection *c, const gchar *name, gpointer data)
{
    GSList *it;

    A.server = FALSE;
    for (it = A.rings; it; it = it->next)
        if (((Ring*)it->data)->note) later(it->data);
    look();
}

static void came(GDBusConnection *c, const gchar *name, const gchar *owner,
                 gpointer data)
{
    GSList *it;

    A.server = TRUE;
    A.waiting = 0;
    for (it = A.rings; it; it = it->next)
        if (((Ring*)it->data)->retry) ((Ring*)it->data)->retry = 1;
    look();
}

static void on_signal(GDBusConnection *c, const gchar *sender,
                      const gchar *path, const gchar *iface,
                      const gchar *name, GVariant *args, gpointer data)
{
    guint32 note, reason;
    const gchar *key;
    GSList *it;
    guint id = 0;
    gboolean action = !strcmp(name, "ActionInvoked");

    if (action && g_variant_is_of_type(args, G_VARIANT_TYPE("(us)")))
        g_variant_get(args, "(u&s)", &note, &key);
    else if (!strcmp(name, "NotificationClosed") &&
             g_variant_is_of_type(args, G_VARIANT_TYPE("(uu)")))
        g_variant_get(args, "(uu)", &note, &reason);
    else return;
    for (it = A.rings; it; it = it->next)
        if (note && ((Ring*)it->data)->note == note) {
            Ring *r = it->data;
            id = r->id;
            /* it is not there any more, whatever it was closed for */
            if (!action) r->note = 0;
        }
    if (!id) return;
    if (action) answered(id, !strcmp(key, "snooze"));
    /* one that only went from sight still waits: in the panel, too */
    else if (reason != 1) answered(id, FALSE);
}

static void connected(GObject *src, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    GDBusConnection *c = g_dbus_connection_new_for_address_finish(res, &err);
    GSList *it;

    if (!c) {
        const gboolean stopped = g_error_matches(err, G_IO_ERROR,
                                                 G_IO_ERROR_CANCELLED);
        g_error_free(err);
        if (stopped) return;
        A.connecting = FALSE;
        bus_lost();
        look();
        return;
    }
    if (g_cancellable_is_cancelled(data)) { g_object_unref(c); return; }
    A.connecting = FALSE;
    A.conn = c;
    A.closed = g_signal_connect(c, "closed", G_CALLBACK(bus_closed), NULL);
    A.sub = g_dbus_connection_signal_subscribe(
        c, NAME, NAME, NULL, PATH_, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_signal,
        NULL, NULL);
    A.watch = g_bus_watch_name_on_connection(
        c, NAME, G_BUS_NAME_WATCHER_FLAGS_NONE, came, gone, NULL, NULL);
    for (it = A.rings; it; it = it->next)
        if (((Ring*)it->data)->retry) ((Ring*)it->data)->retry = 1;
    look();
}

static void bus_connect(void)
{
    gchar *address;

    if (!A.bus || A.conn || A.connecting) return;
    address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!address) return;
    A.connecting = TRUE;
    g_dbus_connection_new_for_address(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL, A.cancel,
        connected, A.cancel);
    g_free(address);
}

static void show(Ring *r)
{
    const ObAlarm *a = find(r->id);
    GVariantBuilder actions, hints;
    gchar *time, *body, *name, *day;

    r->retry = 0;
    if (!A.bus) return;
    if (!A.conn) {
        bus_connect();
        later(r);
        return;
    }
    r->asked = ++A.calls;
    time = g_strdup_printf("%02d:%02d", a->hour, a->minute);
    name = a->name ? g_markup_escape_text(a->name, -1) : NULL;
    if (r->missed) {
        day = alarm_when_day(alarm_day(r->at), alarm_day(alarms_now()));
        body = g_strdup_printf("%s%s%s, %s", name ? name : "",
                               name ? "\n" : "", day, time);
        g_free(day);
    } else body = g_strdup(time);
    g_variant_builder_init(&actions, G_VARIANT_TYPE("as"));
    if (!r->missed) {
        /* a click on it is for it to stop, too; with no text, since some show
           a button for that */
        const gchar *all[] = { "default", "",
                               "snooze", _("Snooze 10 min"),
                               "stop", _("Stop") };
        guint i;
        for (i = 0; i < G_N_ELEMENTS(all); ++i)
            g_variant_builder_add(&actions, "s", all[i]);
    }
    g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&hints, "{sv}", "urgency",
                          g_variant_new_byte(r->missed ? 1 : 2));
    g_variant_builder_add(&hints, "{sv}", "suppress-sound",
                          g_variant_new_boolean(TRUE));
    g_dbus_connection_call(
        A.conn, NAME, PATH_, NAME, "Notify",
        g_variant_new("(susssasa{sv}i)", _("Alarms"), r->note,
                      "appointment-soon",
                      r->missed ? _("Missed alarm") :
                      a->name ? a->name : _("Alarm"), body, &actions, &hints,
                      0),
        /* when the session begins the one it has may not be there yet, and the
           bus could start another in its place */
        NULL, r->tries < PATIENCE ? G_DBUS_CALL_FLAGS_NO_AUTO_START :
        G_DBUS_CALL_FLAGS_NONE, CALL_MS, A.cancel, showed,
        GUINT_TO_POINTER(r->asked));
    g_free(name);
    g_free(time);
    g_free(body);
}

/* ---- the clock ------------------------------------------------------------ */

static gboolean timed(gpointer data)
{
    A.timer = 0;
    look();
    return FALSE;
}

/* Whether these are to ring now. If not, wait is until when to see again. */
static gboolean hold(gint64 now, gint64 mono, gint64 *wait)
{
    gboolean fresh = FALSE;
    gint64 left;
    GSList *it;

    if (!A.rings) { unlock(); return FALSE; }
    if (A.lock >= 0) return TRUE;
    for (it = A.rings; it; it = it->next)
        fresh |= !((Ring*)it->data)->missed &&
            now - ((Ring*)it->data)->at <= RING_SECS;
    if (!A.waiting) A.waiting = mono;
    bus_connect();
    left = A.waiting - mono +
        (A.server ? 0 : fresh ? YIELD_SECS : YIELD_LATE) * (gint64)SECOND;
    if (left > 0) { *wait = left; return FALSE; }
    if (!lock()) { *wait = RETRY_SECS * (gint64)SECOND; return FALSE; }
    /* who had it may have just answered */
    if (reload()) *wait = 0;
    if (!A.rings) { unlock(); return FALSE; }
    for (it = A.rings; it; it = it->next) {
        Ring *r = it->data;
        r->until = r->missed || now - r->at > RING_SECS ? 0 :
            mono + RING_SECS * (gint64)SECOND;
        r->retry = 1;
        r->tries = fresh || A.server ? 0 : PATIENCE;
    }
    return TRUE;
}

/* Ring what is due, and see when to look again */
static void look(void)
{
    const gint64 now = alarms_now(), mono = g_get_monotonic_time();
    gint64 wait = -1, wake = -1;
    gboolean sound = FALSE, rang = FALSE, asked = FALSE, held;
    GSList *it;
    guint i;

    if (!A.running) return;
    for (i = 0; i < A.all->len; ++i) {
        ObAlarm *a = A.all->pdata[i];
        gint64 due;
        Ring *r;

        /* the clock was wrong when it was answered, or is now */
        if (a->from <= now + 120) a->behind = 0;
        else if (!a->behind || a->behind > now + 120) a->behind = now;
        if (a->snooze > now + SNOOZE_SECS) a->snooze = now + SNOOZE_SECS;
        if ((due = alarm_due(a, now)) &&
            (!(r = ring_of(a->id)) || r->at < due)) {
            if (!r) {
                r = g_new0(Ring, 1);
                r->id = a->id;
                A.rings = g_slist_append(A.rings, r);
            }
            r->at = due;
            r->tries = 0;
            r->retry = 1;
            r->missed = now - due > RING_SECS;
            r->until = r->missed ? 0 : mono + RING_SECS * (gint64)SECOND;
            a->ringing = !r->missed;
            rang = TRUE;
        }
    }
    if (rang) {
        g_ptr_array_sort(A.all, compare);
        changed();
    }
    held = hold(now, mono, &wake);
    if (wake >= 0) wait = wake;
    for (i = 0; i < A.all->len; ++i)
        if ((wake = alarm_wake(A.all->pdata[i], now))) {
            /* it may have come since now was read */
            wake = MAX(0, wake * SECOND - real_time());
            if (wait < 0 || wake < wait) wait = wake;
        }
    for (it = A.rings; held && it; it = it->next) {
        Ring *r = it->data;
        if (r->retry && r->retry <= mono) show(r);
        if (r->retry && (wait < 0 || r->retry - mono < wait))
            wait = MAX(0, r->retry - mono);
        asked |= r->asked != 0;
        /* not for what was left of it before the computer was suspended */
        if (r->until > mono && now - r->at <= 2 * RING_SECS) {
            sound = TRUE;
            if (wait < 0 || r->until - mono < wait) wait = r->until - mono;
        }
    }
    if (!sound) sound_stop();
    else if (!A.pid && !A.again) sound_play(NULL);
    if (held && !sound && !asked && !A.server) {
        /* nobody knows of it here: another may have who to tell */
        unlock();
        A.waiting = mono + (RETRY_SLOW - YIELD_LATE) * (gint64)SECOND;
    }

    if (A.timer) g_source_remove(A.timer);
    A.timer = wait < 0 && !A.rings ? 0 :
        g_timeout_add(wait < 0 ? LOOK_SECS * 1000 :
                      CLAMP(wait / 1000 + 1, 1, LOOK_SECS * 1000), timed, NULL);
}

/* ---- for the others ------------------------------------------------------- */

void alarms_startup(void (*tell)(void), gboolean bus)
{
    gchar *file, *dir;
    GFile *f;

    if (A.running) return;
    memset(&A, 0, sizeof A);
    A.running = TRUE;
    A.changed = tell;
    A.bus = bus;
    A.cancel = g_cancellable_new();
    A.lock = A.writing = -1;
    A.all = g_ptr_array_new_with_free_func(alarm_free);
    file = file_name();
    dir = g_path_get_dirname(file);
    g_mkdir_with_parents(dir, 0700);
    f = g_file_new_for_path(file);
    A.monitor = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
    if (A.monitor)
        g_signal_connect(A.monitor, "changed", G_CALLBACK(file_changed), NULL);
    g_object_unref(f);
    g_free(dir);
    g_free(file);
    reload();
    look();
}

void alarms_shutdown(void)
{
    if (!A.running) return;
    A.running = FALSE;
    while (A.rings) ring_drop(A.rings->data);
    if (A.conn) g_dbus_connection_flush_sync(A.conn, NULL, NULL);
    bus_drop();
    g_cancellable_cancel(A.cancel);
    g_object_unref(A.cancel);
    sound_stop();
    unlock();
    if (A.monitor) {
        g_signal_handlers_disconnect_by_func(A.monitor, file_changed, NULL);
        g_object_unref(A.monitor);
    }
    g_free(A.data);
    if (A.timer) g_source_remove(A.timer);
    if (A.idle) g_source_remove(A.idle);
    g_ptr_array_free(A.all, TRUE);
    memset(&A, 0, sizeof A);
}

guint alarms_count(void)
{
    return A.all ? A.all->len : 0;
}

const ObAlarm *alarms_nth(guint i)
{
    return i < alarms_count() ? A.all->pdata[i] : NULL;
}

const ObAlarm *alarms_find(guint id)
{
    return find(id);
}

const gchar *alarms_problem(void)
{
    return A.unsaved ? N_("They can't be saved") :
        A.lost ? N_("Some could not be read") : NULL;
}

/* Whatever it was doing, it starts anew */
static void afresh(ObAlarm *a)
{
    Ring *r = ring_of(a->id);

    if (r) ring_drop(r);
    a->ringing = FALSE;
    a->snooze = 0;
    a->behind = 0;
    a->from = alarms_now();
}

guint alarms_set(guint id, gint hour, gint minute, guint days, guint32 date,
                 const gchar *name)
{
    ObAlarm *a;
    guint i;

    if (!A.running) return 0;
    change_begin();
    a = id ? find(id) : NULL;
    if (id ? !a : A.all->len >= ALARMS_MAX) { change_end(); return 0; }
    if (!a) {
        a = g_new0(ObAlarm, 1);
        for (i = 0; i < A.all->len; ++i)
            a->id = MAX(a->id, ((ObAlarm*)A.all->pdata[i])->id);
        id = ++a->id;
        g_ptr_array_add(A.all, a);
    }
    afresh(a);
    a->hour = hour;
    a->minute = minute;
    a->days = days & ALARM_EVERY_DAY;
    a->date = date;
    a->on = TRUE;
    g_free(a->name);
    a->name = name ? g_strstrip(g_strdup(name)) : NULL;
    if (a->name && !*a->name) { g_free(a->name); a->name = NULL; }
    settled();
    return id;
}

void alarms_switch(guint id, gboolean on)
{
    ObAlarm *a;

    if (!A.running) return;
    change_begin();
    if (!(a = find(id))) { change_end(); return; }
    afresh(a);
    a->on = on;
    if (on && !a->days && !alarm_next(a, a->from)) {
        a->date = alarm_day(a->from);
        if (!alarm_next(a, a->from)) ++a->date;
    }
    settled();
}

void alarms_remove(guint id)
{
    ObAlarm *a;

    if (!A.running) return;
    change_begin();
    if (!(a = find(id))) { change_end(); return; }
    afresh(a);
    g_ptr_array_remove(A.all, a);
    settled();
}

void alarms_snooze(guint id)
{
    answered(id, TRUE);
}

void alarms_stop(guint id)
{
    answered(id, FALSE);
}
