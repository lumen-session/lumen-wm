/* Test which application a desktop file or a command is, and what the word of
   a start on the session bus may carry */
#undef G_DISABLE_ASSERT
#include "openbox/appstart.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* what appicon.c takes from the configuration */
gchar *config_shelf_icon_theme = NULL;

static gchar *dir, *apps;

static gchar *put(const gchar *name, const gchar *text)
{
    gchar *file = g_build_filename(apps, name, NULL);

    g_assert_true(g_file_set_contents(file, text, -1, NULL));
    return file;
}

static void entry(const gchar *name, const gchar *more)
{
    gchar *text = g_strdup_printf("[Desktop Entry]\nType=Application\n%s",
                                  more);

    g_free(put(name, text));
    g_free(text);
}

static const gchar *id_of(const gchar *command, gboolean known)
{
    static gchar id[64];
    ObApp *app = app_of_command(command, "none", known);

    g_strlcpy(id, app ? app->id : "-", sizeof id);
    app_free(app);
    return id;
}

static void test_file(void)
{
    gchar *file = g_build_filename(apps, "org.example.Editor.desktop", NULL);
    ObApp *app = app_of_file(file, "none");

    g_assert_nonnull(app);
    g_assert_cmpstr(app->id, ==, "org.example.Editor");
    g_assert_cmpstr(app->name, ==, "Editor");
    g_assert_cmpstr(app->program, ==, "editor");
    g_assert_true(g_str_has_suffix(app->icon, "/editor.svg"));
    g_assert_true(app_has_window(app, "editor", NULL));
    g_assert_true(app_has_window(app, NULL, "org.example.editor"));
    g_assert_false(app_has_window(app, "Other", ""));
    g_assert_false(app_has_window(app, NULL, NULL));
    app_free(app);
    g_free(file);

    /* an installed one, by its name */
    app = app_of_file("guest.desktop", "none");
    g_assert_nonnull(app);
    g_assert_null(app->icon);
    g_assert_true(app_has_window(app, "Browser", "web-guest"));
    g_assert_false(app_has_window(app, "Browser", "browser"));
    app_free(app);
    app_free(NULL);
}

/* nothing that isn't one, and none waits */
static void test_hostile(void)
{
    static const gchar *const bad[] = {
        "hidden.desktop", "gone.desktop", "link.desktop", "empty.desktop",
        "junk.desktop", "pipe.desktop", "folder.desktop", "large.desktop",
        "text.txt", "none.desktop", "quote.desktop", "shot.desktop",
        "../applications/guest.desktop", "", "/", ".desktop", "/.desktop",
        "/dev/zero", NULL
    };
    gchar *file, *large = g_strnfill(1024 * 1024, '#');
    guint i;

    entry("hidden.desktop", "Exec=x\nNoDisplay=true\n");
    entry("gone.desktop", "Exec=x\nHidden=true\n");
    entry("none.desktop", "Name=No command\n");
    entry("quote.desktop", "Exec=x \"unclosed\n");
    entry("shot.desktop", "Exec=/usr/bin/lumen-shot\n");
    g_free(put("text.txt", "[Desktop Entry]\nType=Application\nExec=x\n"));
    g_free(put("link.desktop", "[Desktop Entry]\nType=Link\nURL=x\nExec=x\n"));
    g_free(put("empty.desktop", ""));
    g_free(put("junk.desktop", "\xff\xfe[Desktop\n\x01=\n"));
    g_free(put("large.desktop", large));
    g_free(large);
    file = g_build_filename(apps, "pipe.desktop", NULL);
    g_assert_cmpint(mkfifo(file, 0600), ==, 0);
    g_free(file);
    file = g_build_filename(apps, "folder.desktop", NULL);
    g_assert_cmpint(g_mkdir(file, 0700), ==, 0);
    g_free(file);

    g_assert_null(app_of_file(NULL, NULL));
    for (i = 0; bad[i]; ++i) {
        g_assert_null(app_of_file(bad[i], NULL));
        file = g_build_filename(apps, bad[i], NULL);
        if (!strstr(bad[i], "..")) g_assert_null(app_of_file(file, "none"));
        g_free(file);
    }
    /* what the session starts */
    file = g_build_filename(dir, "autostart", NULL);
    g_assert_cmpint(g_mkdir(file, 0700), ==, 0);
    g_free(file);
    file = g_build_filename(dir, "autostart", "a.desktop", NULL);
    g_assert_true(g_file_set_contents(file, "[Desktop Entry]\n"
                                      "Type=Application\nExec=x\n", -1, NULL));
    g_assert_null(app_of_file(file, NULL));
    g_free(file);
}

static void test_command(void)
{
    g_assert_cmpstr(id_of("editor", FALSE), ==, "org.example.Editor");
    g_assert_cmpstr(id_of("/usr/bin/editor --new", FALSE), ==,
                    "org.example.Editor");
    g_assert_cmpstr(id_of("env A=b C= editor", FALSE), ==,
                    "org.example.Editor");
    /* the one that says the most of it */
    g_assert_cmpstr(id_of("browser", FALSE), ==, "browser");
    g_assert_cmpstr(id_of("browser --app=guest", FALSE), ==, "guest");
    /* none of these */
    g_assert_cmpstr(id_of("wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%+", FALSE),
                    ==, "-");
    g_assert_cmpstr(id_of("sh -c 'editor'", FALSE), ==, "-");
    g_assert_cmpstr(id_of("tui", FALSE), ==, "-");
    g_assert_cmpstr(id_of("env", FALSE), ==, "-");
    g_assert_cmpstr(id_of("", TRUE), ==, "-");
    g_assert_cmpstr(id_of("a \"b", TRUE), ==, "-");
    g_assert_cmpstr(id_of(NULL, TRUE), ==, "-");
    /* one that isn't to show is nobody's, unless it is known to open */
    entry("connections.desktop", "Exec=connections\nNoDisplay=true\n");
    g_assert_cmpstr(id_of("connections", FALSE), ==, "-");
    g_assert_cmpstr(id_of("connections", TRUE), ==, "connections");
    g_assert_cmpstr(id_of("/opt/strange thing", TRUE), ==, "strange");
    /* the list is read again once there is another */
    g_usleep(50000);    /* the time of a folder isn't exact */
    entry("new.desktop", "Exec=brand-new %U\n");
    g_assert_cmpstr(id_of("brand-new", FALSE), ==, "new");

    g_assert_true(app_windowless("rofi -show drun"));
    g_assert_true(app_windowless("/usr/bin/lumen-shot --full"));
    g_assert_true(app_windowless("env A=b lumen-start"));
    g_assert_false(app_windowless("lumen-files --new-window"));
    g_assert_false(app_windowless(""));
    g_assert_false(app_windowless("\""));
}

static void test_signal(void)
{
    static const struct {
        const gchar *said, *file;
        gint pid;
        const gchar *id;
    } of[] = {
        { "(b'/a/b.desktop', ':0', int64 42, @as [], "
          "{'startup-id': <'one'>})", "/a/b.desktop", 42, "one" },
        { "(b'b.desktop', '', int64 -1, ['x'], @a{sv} {})", "b.desktop", 0,
          NULL },
        { "(b'b.desktop', '', int64 9999999999, @as [], "
          "{'startup-id': <int32 3>})", "b.desktop", 0, NULL },
        { "(b'b.desktop', '', int64 1, @as [], {'startup-id': <''>})",
          "b.desktop", 0, NULL },
        { "(b'', '', int64 42, @as [], @a{sv} {})", NULL, 0, NULL },
        { "(b'/bin/sh', '', int64 42, @as [], @a{sv} {})", NULL, 0, NULL },
        /* without the zero at its end */
        { "([byte 0x61, 0x62], '', int64 42, @as [], @a{sv} {})", NULL, 0,
          NULL },
        { "(@ay [], '', int64 42, @as [], @a{sv} {})", NULL, 0, NULL },
        { "('/a/b.desktop', '', int64 42, @as [], @a{sv} {})", NULL, 0, NULL },
        { "(b'/a/b.desktop', '', 42)", NULL, 0, NULL },
        { "()", NULL, 0, NULL }
    };
    gchar *file, *id, *path;
    GVariant *v;
    gint pid;
    guint i;

    for (i = 0; i < G_N_ELEMENTS(of); ++i) {
        v = g_variant_ref_sink(g_variant_new_parsed(of[i].said));
        g_assert_cmpint(app_launched_read(v, &file, &pid, &id), ==,
                        !!of[i].file);
        g_assert_cmpstr(file, ==, of[i].file);
        g_assert_cmpint(pid, ==, of[i].pid);
        g_assert_cmpstr(id, ==, of[i].id);
        g_free(file);
        g_free(id);
        g_variant_unref(v);
    }
    g_assert_false(app_launched_read(NULL, &file, &pid, &id));
    path = g_strdup_printf("/%*s.desktop", 5000, "x");
    v = g_variant_ref_sink(g_variant_new("(@aysxasa{sv})",
                                         g_variant_new_bytestring(path), "",
                                         (gint64)5, NULL, NULL));
    g_assert_false(app_launched_read(v, &file, &pid, &id));
    g_variant_unref(v);
    g_free(path);
}

static GMainLoop *loop;
static guint told, nobody;

static void found(guint serial, ObApp *app)
{
    told += serial;
    nobody += !app;
    app_free(app);
    if (told == 1 + 2 + 3) g_main_loop_quit(loop);
}

/* never before it returns, and always */
static void test_thread(void)
{
    guint i, n = 0;

    loop = g_main_loop_new(NULL, FALSE);
    g_assert_true(app_find_file("guest.desktop", NULL, 1, found));
    g_assert_true(app_find_command("editor", NULL, FALSE, 2, found));
    g_assert_true(app_find_command("nothing", NULL, FALSE, 3, found));
    g_assert_cmpint(told, ==, 0);
    g_main_loop_run(loop);
    g_assert_cmpint(nobody, ==, 1);
    told = nobody = 0;
    for (i = 0; i < 1000; ++i) n += app_find_file("x", NULL, 0, found);
    g_assert_cmpint(n, <, 20);
    while (nobody < n) g_main_context_iteration(NULL, TRUE);
    g_main_loop_unref(loop);
}

int main(int argc, char **argv)
{
    gchar *icons, *rm;
    gint r;

    dir = g_dir_make_tmp("appstart-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_setenv("XDG_DATA_HOME", dir, TRUE);
    g_setenv("XDG_DATA_DIRS", "/nonexistent", TRUE);
    g_setenv("LC_ALL", "C", TRUE);
    g_test_init(&argc, &argv, NULL);
    apps = g_build_filename(dir, "applications", NULL);
    icons = g_build_filename(dir, "pixmaps", NULL);
    g_assert_cmpint(g_mkdir(apps, 0700) | g_mkdir(icons, 0700), ==, 0);
    g_free(put("../pixmaps/editor.svg", "<svg/>"));
    entry("org.example.Editor.desktop",
          "Name=Editor\nIcon=editor\nExec=/usr/bin/editor %U\n");
    entry("browser.desktop", "Name=Browser\nExec=browser %U\n");
    entry("guest.desktop", "Name=Guest\nIcon=/dev/zero\n"
          "Exec=/opt/browser --app=guest\nStartupWMClass=web-guest\n");
    entry("tui.desktop", "Name=In a terminal\nExec=tui\nTerminal=true\n");

    g_test_add_func("/appstart/file", test_file);
    g_test_add_func("/appstart/hostile", test_hostile);
    g_test_add_func("/appstart/command", test_command);
    g_test_add_func("/appstart/signal", test_signal);
    g_test_add_func("/appstart/thread", test_thread);
    r = g_test_run();
    rm = g_strdup_printf("rm -rf '%s'", dir);
    g_spawn_command_line_sync(rm, NULL, NULL, NULL, NULL);
    g_free(rm);
    g_free(icons);
    g_free(apps);
    g_free(dir);
    return r;
}
