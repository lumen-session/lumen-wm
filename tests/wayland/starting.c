/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   What the shelf shows of an application that starts: its icon hops until it
   has a window. starting DIR FILE: where run.sh put the desktop files, and
   what the pin's command writes a line to each time it runs. The launcher is
   a command without a window. Prints TAP. */

#define _GNU_SOURCE
#include "client.h"

#include <gio/gio.h>

#define PINK  0xff00ff          /* the icon of lumen-test and lumen-key */
#define GREEN 0x00ff00          /* the pin's */
#define SHELF 100               /* the shelf is within so much of the bottom */

static struct zwlr_virtual_pointer_manager_v1 *manager;
static struct zwlr_virtual_pointer_v1 *vptr;
static GDBusConnection *bus;
static const char *dir, *pin_file;
static int width, height;

static void m_global(void *d, struct wl_registry *r, uint32_t name,
                     const char *i, uint32_t v)
{
    if (!strcmp(i, zwlr_virtual_pointer_manager_v1_interface.name))
        manager = wl_registry_bind(r, name,
            &zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void m_gone(void *d, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener m_listener = { m_global, m_gone };

/* what the bottom of the left half shows, where the tiles are and the clock
   is not; and where, from the left, the first pixel of a colour there is */
static uint32_t look(uint32_t color, int *at)
{
    struct zwlr_screencopy_frame_v1 *f =
        zwlr_screencopy_manager_v1_capture_output(screencopy, 0, output);
    uint32_t hash = 5381, x, y;
    Shot s = { 0 };

    if (at) *at = -1;
    zwlr_screencopy_frame_v1_add_listener(f, &c_shot_listener, &s);
    WAIT(s.done);
    zwlr_screencopy_frame_v1_destroy(f);
    if (s.done == 1) {
        width = s.w;
        height = s.h;
        for (x = 0; x < s.w / 2; ++x)
            for (y = s.h - SHELF; y < s.h; ++y) {
                const uint8_t *p = (uint8_t*)s.pixels + y * s.stride +
                    x * (s.stride / s.w);
                const uint32_t c = p[0] | p[1] << 8 | p[2] << 16;

                hash = hash * 33 + c;
                if (at && *at < 0 && c_alike(c, color)) *at = x;
            }
    }
    if (s.pixels) munmap(s.pixels, s.stride * s.h);
    if (s.buffer) wl_buffer_destroy(s.buffer);
    return hash;
}

static bool moves(void)
{
    const uint32_t first = look(0, NULL);
    int i;

    for (i = 0; i < 10; ++i) {
        run_for(60);
        if (look(0, NULL) != first) return true;
    }
    return false;
}

static bool tile(uint32_t color)
{
    return shown(color, -SHELF, 0) > 500;
}

static bool becomes(uint32_t color, bool is, int ms)
{
    const uint64_t end = now_ms() + ms;

    while (tile(color) != is && now_ms() < end) run_for(50);
    return tile(color) == is;
}

static void point(int x)
{
    zwlr_virtual_pointer_v1_motion_absolute(vptr, ++c_time, x, height - 44,
                                            width, height);
    zwlr_virtual_pointer_v1_frame(vptr);
    run_for(100);
}

static void click(uint32_t button)
{
    zwlr_virtual_pointer_v1_button(vptr, ++c_time, button, 1);
    zwlr_virtual_pointer_v1_frame(vptr);
    zwlr_virtual_pointer_v1_button(vptr, ++c_time, button, 0);
    zwlr_virtual_pointer_v1_frame(vptr);
    run_for(100);
}

/* as GIO says it */
static void launched(const char *name)
{
    char *path = g_strdup_printf("%s/%s.desktop", dir, name);

    g_dbus_connection_emit_signal(bus, NULL, "/org/gtk/gio/DesktopAppInfo",
                                  "org.gtk.gio.DesktopAppInfo", "Launched",
                                  g_variant_new("(@aysxasa{sv})",
                                      g_variant_new_bytestring(path), "",
                                      (gint64)0, NULL, NULL), NULL);
    g_dbus_connection_flush_sync(bus, NULL, NULL);
    g_free(path);
}

static int runs(void)
{
    char *text = NULL;
    int n = 0, i;

    g_file_get_contents(pin_file, &text, NULL, NULL);
    for (i = 0; text && text[i]; ++i) n += text[i] == '\n';
    g_free(text);
    return n;
}

static void win_hide(Win *w)
{
    wl_surface_attach(w->surface, NULL, 0, 0);
    wl_surface_commit(w->surface);
    wl_display_roundtrip(dpy);
}

int main(int argc, char **argv)
{
    struct zwp_virtual_keyboard_v1 *k;
    struct wl_registry *r;
    uint32_t rest;
    int at, i;
    Win w;

    if (argc < 3) return 2;
    dir = argv[1];
    pin_file = argv[2];
    setup();
    r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &m_listener, NULL);
    wl_display_roundtrip(dpy);
    bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!manager || !bus) {
        printf("Bail out! no virtual pointer or session bus\n");
        return 2;
    }
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager,
                                                                  NULL);
    k = keyboard_new();
    run_for(1500);

    look(GREEN, &at);
    ok(at > 0 && !moves(), "the pin rests");
    launched("lumen-test");
    run_for(400);
    ok(!tile(PINK), "what starts with the session shows nothing");

    /* the first tile is at the left of the pin, across a rule */
    point(at - 17 - 20);
    run_for(200);
    rest = look(0, NULL);
    click(BTN_LEFT);
    ok(look(0, NULL) != rest, "the start menu's tile is pressed at once");
    run_for(2000);
    ok(look(0, NULL) == rest, "and let go without a menu, after a while");

    launched("lumen-test");
    ok(becomes(PINK, true, 1000) && moves(),
       "an application that another program starts shows, hopping");
    look(PINK, &at);
    point(at + 20);
    click(BTN_LEFT);
    click(BTN_RIGHT);
    point(5);
    ok(tile(PINK) && moves(), "a click on it does no harm");
    win_open(&w, "lumen-test", 0x404040);
    run_for(1200);
    ok(tile(PINK) && !moves(), "until its window shows");
    launched("lumen-test");
    run_for(300);
    ok(moves(), "whose tile hops when it is started again");
    win_hide(&w);
    run_for(300);
    ok(tile(PINK) && moves(), "also once that window is gone");
    ok(becomes(PINK, false, 12000), "but not for ever");

    mods(k, 1 << 6);
    key(k, KEY_F7, true);
    key(k, KEY_F7, false);
    mods(k, 0);
    ok(becomes(PINK, true, 1000), "one that a key starts shows");
    win_open(&w, "lumen-key", 0x404040);
    run_for(1200);
    ok(!moves(), "until its window shows");
    win_hide(&w);
    ok(becomes(PINK, false, 2000), "and goes with it");

    look(GREEN, &at);
    point(at + 20);
    for (i = 0; i < 4; ++i) click(BTN_LEFT);
    point(5);
    run_for(200);
    ok(runs() == 1 && moves(), "many clicks on a pin start it once");
    win_open(&w, "lumen-pin", 0x404040);
    run_for(1200);
    ok(!moves(), "and it rests when it has a window");

    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
