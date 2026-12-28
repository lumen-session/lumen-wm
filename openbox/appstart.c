/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   appstart.c for the Lumen window manager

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

#include "appstart.h"
#include "appicon.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FILE_MAX   (256 * 1024)       /* a desktop file is a few KB */
#define ICON_MAX   (8 * 1024 * 1024)
#define TEXT_MAX   1024               /* of a path or a name from outside */
#define LOOKS_MAX  8                  /* at once */
#define GROUP      "Desktop Entry"

void app_free(ObApp *app)
{
    if (!app) return;
    g_free(app->id);
    g_free(app->name);
    g_free(app->icon);
    g_free(app->wmclass);
    g_free(app->program);
    g_slice_free(ObApp, app);
}

gchar *app_plain_command(const gchar *exec)
{
    GString *s = g_string_new(NULL);

    for (; exec && *exec; ++exec) {
        if (*exec != '%') g_string_append_c(s, *exec);
        else if (!*++exec) break;
        else if (*exec == '%') g_string_append_c(s, '%');
    }
    return g_strstrip(g_string_free(s, FALSE));
}

gint app_id_fits(const gchar *id, const gchar *name)
{
    const gchar *last = strrchr(id, '.');

    if (!name || !*name) return 0;
    if (!g_ascii_strcasecmp(id, name)) return 2;
    return last && !g_ascii_strcasecmp(last + 1, name) ? 1 : 0;
}

gboolean app_has_window(const ObApp *app, const gchar *class,
                        const gchar *name)
{
    const gchar *const is[] = { class, name };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(is); ++i) {
        if (!is[i] || !*is[i]) continue;
        if (app->id && app_id_fits(app->id, is[i])) return TRUE;
        if (app->wmclass && !g_ascii_strcasecmp(app->wmclass, is[i]))
            return TRUE;
        /* one that says its class may be another's guest: a browser's */
        if (!app->wmclass && app->program &&
            !g_ascii_strcasecmp(app->program, is[i])) return TRUE;
    }
    return FALSE;
}

/* ---- commands ------------------------------------------------------------- */

/* A command's words, from the program on (not env and what it sets), and that
   one without its folder; or NULL */
static gchar **words(const gchar *command)
{
    gchar **argv, **from, **r, *base;

    if (!command || !g_shell_parse_argv(command, NULL, &argv, NULL))
        return NULL;
    from = argv;
    if (!strcmp(*from, "env") || g_str_has_suffix(*from, "/env")) {
        ++from;
        while (*from && strchr(*from, '=') && **from != '-') ++from;
    }
    r = *from && **from ? g_strdupv(from) : NULL;
    g_strfreev(argv);
    if (r) {
        base = g_path_get_basename(r[0]);
        g_free(r[0]);
        r[0] = base;
    }
    return r;
}

gboolean app_windowless(const gchar *command)
{
    static const gchar *const programs[] = {
        "lumen-start", "lumen-shot", "lumen-power", "lumen-wm", "rofi",
        "dmenu", "dmenu_run", "wofi", "fuzzel", "tofi", "bemenu", NULL
    };
    gchar **argv = words(command);
    gboolean r = argv && g_strv_contains(programs, argv[0]);

    g_strfreev(argv);
    return r;
}

/* How many words of argv the command of a desktop file has when argv is it,
   perhaps with some more at its end; or 0 */
static guint same_command(gchar **argv, gchar **exec)
{
    guint i;

    for (i = 0; exec[i]; ++i)
        if (g_strcmp0(argv[i], exec[i])) return 0;
    return i;
}

/* ---- desktop files -------------------------------------------------------- */

/* A desktop file, or NULL. Whatever has that name may be anything: nothing is
   waited for, and it isn't read if it is large. */
static GKeyFile *load(const gchar *file)
{
    const gint fd = g_open(file, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC,
                           0);
    GKeyFile *kf = NULL;
    struct stat st;
    gchar *data;
    gsize len = 0;

    if (fd < 0) return NULL;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 &&
        st.st_size <= FILE_MAX)
    {
        data = g_malloc(st.st_size);
        while (len < (gsize)st.st_size) {
            const gssize n = read(fd, data + len, st.st_size - len);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            len += n;
        }
        kf = g_key_file_new();
        if (!len || !g_key_file_load_from_data(kf, data, len, G_KEY_FILE_NONE,
                                               NULL))
        {
            g_key_file_free(kf);
            kf = NULL;
        }
        g_free(data);
    }
    close(fd);
    return kf;
}

/* A text of the file, or NULL without one */
static gchar *said(GKeyFile *kf, const gchar *key)
{
    gchar *s = g_key_file_get_string(kf, GROUP, key, NULL);

    if (s && !*s) { g_free(s); s = NULL; }
    return s;
}

static gboolean yes(GKeyFile *kf, const gchar *key)
{
    return g_key_file_get_boolean(kf, GROUP, key, NULL);
}

static gboolean shown(GKeyFile *kf)
{
    return !yes(kf, "NoDisplay") && !yes(kf, "Hidden");
}

/* The words of the command that an application's file says, or NULL */
static gchar **exec_of(GKeyFile *kf)
{
    gchar *type = said(kf, "Type"), *exec = said(kf, "Exec");
    gchar *plain = !g_strcmp0(type, "Application") && exec ?
        app_plain_command(exec) : NULL;
    gchar **argv = words(plain);

    g_free(type);
    g_free(exec);
    g_free(plain);
    return argv;
}

static gchar *icon_of(GKeyFile *kf, const gchar *theme)
{
    gchar *icon = said(kf, "Icon"), *file;
    GStatBuf st;

    file = app_icon_file(theme, icon);
    if (!file) file = app_icon_file("hicolor", icon);
    if (file && (g_stat(file, &st) || st.st_size > ICON_MAX)) {
        g_free(file);
        file = NULL;
    }
    g_free(icon);
    return file;
}

static ObApp *app_new(const gchar *file, GKeyFile *kf, gchar **argv,
                      const gchar *theme)
{
    ObApp *app = g_slice_new0(ObApp);
    gchar *base = g_path_get_basename(file);

    app->id = g_strndup(base, strlen(base) - strlen(".desktop"));
    app->name = g_key_file_get_locale_string(kf, GROUP, "Name", NULL, NULL);
    app->icon = icon_of(kf, theme);
    app->wmclass = said(kf, "StartupWMClass");
    app->terminal = yes(kf, "Terminal");
    /* the first word of others may be anybody's: a browser's, python's */
    if (!argv[1]) app->program = g_strdup(argv[0]);
    g_free(base);
    return app;
}

/* The folders of desktop files, the user's own first, which stand for the
   system's */
static GPtrArray *folders(void)
{
    const gchar *const *sys = g_get_system_data_dirs();
    GPtrArray *r = g_ptr_array_new_with_free_func(g_free);
    guint i;

    g_ptr_array_add(r, g_build_filename(g_get_user_data_dir(), "applications",
                                        NULL));
    for (i = 0; sys[i]; ++i)
        g_ptr_array_add(r, g_build_filename(sys[i], "applications", NULL));
    return r;
}

ObApp *app_of_file(const gchar *file, const gchar *theme)
{
    GKeyFile *kf = NULL;
    ObApp *app = NULL;
    gchar *found = NULL, *dir, *base;
    guint i;

    if (!file || !g_str_has_suffix(file, ".desktop")) return NULL;
    if (g_path_is_absolute(file)) {
        /* what starts with the session, not somebody */
        dir = g_path_get_dirname(file);
        base = g_path_get_basename(dir);
        if (strcmp(base, "autostart")) found = g_strdup(file);
        g_free(base);
        g_free(dir);
        if (found) kf = load(found);
    } else if (!strchr(file, '/')) {
        GPtrArray *dirs = folders();

        for (i = 0; i < dirs->len && !kf; ++i) {
            g_free(found);
            found = g_build_filename(g_ptr_array_index(dirs, i), file, NULL);
            kf = load(found);
        }
        g_ptr_array_free(dirs, TRUE);
    }
    if (kf) {
        gchar **argv = exec_of(kf);

        if (argv && shown(kf) && !app_windowless(argv[0]))
            app = app_new(found, kf, argv, theme);
        g_strfreev(argv);
        g_key_file_free(kf);
    }
    g_free(found);
    return app;
}

/* ---- which one a command is ----------------------------------------------- */

typedef struct {
    gchar   *file;
    gchar  **argv;
    gboolean shown;
} Entry;

/* The installed ones, as they were when the folders had that time. Only with
   the lock: two may be looked for at once. */
static GMutex lock;
static GPtrArray *entries;
static guint64 entries_at;

static void entry_free(gpointer data)
{
    Entry *e = data;

    g_free(e->file);
    g_strfreev(e->argv);
    g_slice_free(Entry, e);
}

/* Reads them again if a folder changed since */
static void entries_read(void)
{
    GPtrArray *dirs = folders();
    GHashTable *seen;
    guint64 at = 5381;
    guint i;

    for (i = 0; i < dirs->len; ++i) {
        const gchar *path = g_ptr_array_index(dirs, i);
        GStatBuf st;

        at = at * 33 + g_str_hash(path);
        if (!g_stat(path, &st))
            at = at * 33 + (guint64)st.st_mtim.tv_sec * 1000000000 +
                st.st_mtim.tv_nsec;
    }
    if (!entries || at != entries_at) {
        if (entries) g_ptr_array_free(entries, TRUE);
        entries = g_ptr_array_new_with_free_func(entry_free);
        entries_at = at;
        seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        for (i = 0; i < dirs->len; ++i) {
            const gchar *path = g_ptr_array_index(dirs, i), *f;
            GDir *dir = g_dir_open(path, 0, NULL);

            while (dir && (f = g_dir_read_name(dir))) {
                gchar *file, **argv;
                GKeyFile *kf;

                if (!g_str_has_suffix(f, ".desktop") ||
                    !g_hash_table_add(seen, g_strdup(f)))
                    continue;
                file = g_build_filename(path, f, NULL);
                kf = load(file);
                /* a command doesn't run in a terminal for being one's */
                argv = kf && !yes(kf, "Terminal") ? exec_of(kf) : NULL;
                if (argv) {
                    Entry *e = g_slice_new(Entry);
                    e->file = g_strdup(file);
                    e->argv = argv;
                    e->shown = shown(kf);
                    g_ptr_array_add(entries, e);
                }
                if (kf) g_key_file_free(kf);
                g_free(file);
            }
            if (dir) g_dir_close(dir);
        }
        g_hash_table_destroy(seen);
    }
    g_ptr_array_free(dirs, TRUE);
}

ObApp *app_of_command(const gchar *command, const gchar *theme,
                      gboolean known)
{
    gchar **argv = words(command);
    const Entry *best = NULL;
    ObApp *app = NULL;
    guint i, n = 0;

    if (!argv) return NULL;
    g_mutex_lock(&lock);
    entries_read();
    for (i = 0; i < entries->len; ++i) {
        const Entry *e = g_ptr_array_index(entries, i);
        const guint fits = e->shown || known ? same_command(argv, e->argv) : 0;

        if (fits > n || (fits && fits == n && e->shown && !best->shown)) {
            best = e;
            n = fits;
        }
    }
    if (best) {
        GKeyFile *kf = load(best->file);

        if (kf) {
            app = app_new(best->file, kf, best->argv, theme);
            g_key_file_free(kf);
        }
    }
    g_mutex_unlock(&lock);
    if (!app && known) {
        app = g_slice_new0(ObApp);
        app->id = g_strdup(argv[0]);
    }
    g_strfreev(argv);
    return app;
}

/* ---- in a thread ---------------------------------------------------------- */

typedef struct {
    gchar     *what, *theme;
    gboolean   command, known;
    guint      serial;
    ObAppFound found;
} Look;

static guint looks;

static void look_free(gpointer data)
{
    Look *l = data;

    g_free(l->what);
    g_free(l->theme);
    g_slice_free(Look, l);
}

static void look_run(GTask *task, gpointer source, gpointer data,
                     GCancellable *cancel)
{
    const Look *l = data;

    (void)source; (void)cancel;
    g_task_return_pointer(task, l->command ?
                          app_of_command(l->what, l->theme, l->known) :
                          app_of_file(l->what, l->theme),
                          (GDestroyNotify)app_free);
}

static void look_done(GObject *source, GAsyncResult *res, gpointer data)
{
    const Look *l = g_task_get_task_data(G_TASK(res));

    (void)source; (void)data;
    --looks;
    l->found(l->serial, g_task_propagate_pointer(G_TASK(res), NULL));
}

static gboolean look(const gchar *what, const gchar *theme, gboolean command,
                     gboolean known, guint serial, ObAppFound found)
{
    GTask *task;
    Look *l;

    if (looks >= LOOKS_MAX) return FALSE;
    ++looks;
    l = g_slice_new0(Look);
    l->what = g_strdup(what);
    l->theme = g_strdup(theme);
    l->command = command;
    l->known = known;
    l->serial = serial;
    l->found = found;
    task = g_task_new(NULL, NULL, look_done, NULL);
    g_task_set_task_data(task, l, look_free);
    g_task_run_in_thread(task, look_run);
    g_object_unref(task);
    return TRUE;
}

gboolean app_find_file(const gchar *file, const gchar *theme, guint serial,
                       ObAppFound found)
{
    return look(file, theme, FALSE, FALSE, serial, found);
}

gboolean app_find_command(const gchar *command, const gchar *theme,
                          gboolean known, guint serial, ObAppFound found)
{
    return look(command, theme, TRUE, known, serial, found);
}

/* ---- what others start ---------------------------------------------------- */

static struct {
    GCancellable    *cancel;
    GDBusConnection *bus;
    guint            sub;
    ObAppLaunched    launched;
} L;

gboolean app_launched_read(GVariant *args, gchar **file, gint *pid,
                           gchar **startup_id)
{
    GVariant *path, *extra;
    gint64 p;
    gsize len;

    *file = *startup_id = NULL;
    *pid = 0;
    if (!args || !g_variant_is_of_type(args, G_VARIANT_TYPE("(aysxasa{sv})")))
        return FALSE;
    path = g_variant_get_child_value(args, 0);
    /* empty unless it ends in a zero */
    *file = g_strdup(g_variant_get_bytestring(path));
    g_variant_unref(path);
    len = strlen(*file);
    if (len > TEXT_MAX || !g_str_has_suffix(*file, ".desktop")) {
        g_free(*file);
        *file = NULL;
        return FALSE;
    }
    g_variant_get_child(args, 2, "x", &p);
    if (p > 1 && p <= G_MAXINT) *pid = p;
    extra = g_variant_get_child_value(args, 4);
    if (g_variant_lookup(extra, "startup-id", "s", startup_id) &&
        (!**startup_id || strlen(*startup_id) > TEXT_MAX))
    {
        g_free(*startup_id);
        *startup_id = NULL;
    }
    g_variant_unref(extra);
    return TRUE;
}

static void got_launched(GDBusConnection *bus, const gchar *sender,
                         const gchar *path, const gchar *iface,
                         const gchar *signal, GVariant *args, gpointer data)
{
    gchar *file, *id;
    gint pid;

    (void)bus; (void)sender; (void)path; (void)iface; (void)signal;
    (void)data;
    if (!L.launched || !app_launched_read(args, &file, &pid, &id)) return;
    L.launched(file, pid, id);
    g_free(file);
    g_free(id);
}

static void got_bus(GObject *source, GAsyncResult *res, gpointer data)
{
    GDBusConnection *bus = g_bus_get_finish(res, NULL);

    (void)source; (void)data;
    if (!bus) return;
    /* it would end the desktop with the bus */
    g_dbus_connection_set_exit_on_close(bus, FALSE);
    if (!L.launched || L.bus) {
        g_object_unref(bus);
        return;
    }
    L.bus = bus;
    L.sub = g_dbus_connection_signal_subscribe(
        bus, NULL, "org.gtk.gio.DesktopAppInfo", "Launched",
        "/org/gtk/gio/DesktopAppInfo", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        got_launched, NULL, NULL);
}

void app_launched_startup(ObAppLaunched launched)
{
    if (L.launched) return;
    L.launched = launched;
    L.cancel = g_cancellable_new();
    g_bus_get(G_BUS_TYPE_SESSION, L.cancel, got_bus, NULL);
}

void app_launched_shutdown(void)
{
    if (!L.launched) return;
    g_cancellable_cancel(L.cancel);
    g_object_unref(L.cancel);
    if (L.bus) {
        g_dbus_connection_signal_unsubscribe(L.bus, L.sub);
        g_object_unref(L.bus);
    }
    memset(&L, 0, sizeof L);
}
