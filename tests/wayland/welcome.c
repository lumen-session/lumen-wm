/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The login screen's picture (LUMEN_LOGIN_PICTURE), on the three monitors
   run.sh sets up, two of them on their side: each shows the one of its shape
   from the start, over everything but the screen lock, and it fades away once
   all have a wallpaper ("wallpaper") or, if none comes, by itself ("alone").
   "quiet" is the first on one monitor, with nothing else drawn meanwhile;
   "lock" locks the screen while they show, "locked DIR" and "covered" are
   for a session that starts locked, and "none" is for pictures that can't be read. Prints TAP. */

#define _GNU_SOURCE
#include "client.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define WIDE 0xff00ff
#define TALL 0x00ff00
#define WALL 0x202020
#define BLACK 0x000000

typedef struct {
    struct wl_output *wl;
    bool tall;
    struct wl_surface *surface;
    int w, h;
} Monitor;

static Monitor monitors[8];
static int n_monitors;
static struct zwlr_layer_shell_v1 *layer_shell;

static void m_geometry(void *d, struct wl_output *o, int32_t x, int32_t y,
                       int32_t pw, int32_t ph, int32_t sub, const char *make,
                       const char *model, int32_t transform)
{
    ((Monitor*)d)->tall = transform % 2;
}
static void m_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w,
                   int32_t h, int32_t refresh) {}
static const struct wl_output_listener m_listener = {
    .geometry = m_geometry, .mode = m_mode
};

static void m_global(void *d, struct wl_registry *r, uint32_t name,
                     const char *i, uint32_t version)
{
    if (!strcmp(i, wl_output_interface.name) && n_monitors < 8) {
        Monitor *m = &monitors[n_monitors++];
        m->wl = wl_registry_bind(r, name, &wl_output_interface, 1);
        wl_output_add_listener(m->wl, &m_listener, m);
    } else if (!strcmp(i, zwlr_layer_shell_v1_interface.name))
        layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface,
                                       1);
}
static const struct wl_registry_listener m_registry = {
    m_global, c_global_remove
};

/*! The colour near the corner of a monitor; red and blue are the same in all
  of them, whatever their order. */
static uint32_t look(const Monitor *m)
{
    struct zwlr_screencopy_frame_v1 *f =
        zwlr_screencopy_manager_v1_capture_output_region(screencopy, 0, m->wl,
                                                         100, 100, 1, 1);
    Shot s = { 0 };
    uint32_t color = ~0u;

    zwlr_screencopy_frame_v1_add_listener(f, &c_shot_listener, &s);
    WAIT(s.done);
    zwlr_screencopy_frame_v1_destroy(f);
    if (s.done == 1) {
        const uint8_t *p = (uint8_t*)s.pixels;
        color = p[0] | p[1] << 8 | p[2] << 16;
    }
    if (s.pixels) munmap(s.pixels, s.stride * s.h);
    if (s.buffer) wl_buffer_destroy(s.buffer);
    return color;
}

static bool all_show(uint32_t wide, uint32_t tall)
{
    int i;

    for (i = 0; i < n_monitors; ++i) {
        const uint32_t c = look(&monitors[i]);

        if (!c_alike(c, monitors[i].tall ? tall : wide)) {
            printf("# monitor %d shows %06x\n", i, c);
            return false;
        }
    }
    return true;
}

static void l_configure(void *d, struct zwlr_layer_surface_v1 *l, uint32_t s,
                        uint32_t w, uint32_t h)
{
    Monitor *m = d;
    uint32_t *p;
    struct wl_buffer *b = shm_buffer(w, h, w * 4, WL_SHM_FORMAT_XRGB8888, &p);
    uint32_t i;

    zwlr_layer_surface_v1_ack_configure(l, s);
    for (i = 0; i < w * h; ++i) p[i] = WALL;
    munmap(p, w * h * 4);
    wl_surface_attach(m->surface, b, 0, 0);
    wl_surface_commit(m->surface);
    wl_buffer_destroy(b);
    m->w = w;
}
static void l_closed(void *d, struct zwlr_layer_surface_v1 *l) {}
static const struct zwlr_layer_surface_v1_listener l_listener = {
    l_configure, l_closed
};

static void wallpaper(Monitor *m)
{
    struct zwlr_layer_surface_v1 *l;

    m->surface = wl_compositor_create_surface(compositor);
    l = zwlr_layer_shell_v1_get_layer_surface(layer_shell, m->surface, m->wl,
        ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "wallpaper");
    zwlr_layer_surface_v1_add_listener(l, &l_listener, m);
    zwlr_layer_surface_v1_set_anchor(l, 15);
    zwlr_layer_surface_v1_set_exclusive_zone(l, -1);
    wl_surface_commit(m->surface);
    WAIT(m->w);
    wl_display_roundtrip(dpy);
}

/*! Follows a monitor from its picture to END: how many steps there were
  between them, or -1 if it didn't get there or went back. */
static int fade(const Monitor *m, uint32_t end, int ms)
{
    const uint64_t until = now_ms() + ms;
    const uint32_t start = m->tall ? TALL : WIDE;
    /* the brightest part goes down all the way */
    const int shift = m->tall ? 8 : 0;
    int steps = 0, last = 0xff;

    while (now_ms() < until) {
        const uint32_t c = look(m);
        const int light = c >> shift & 0xff;

        if (c_alike(c, end)) return steps;
        if (light > last + 1) return -1;
        if (!c_alike(c, start) && light < last) ++steps;
        last = light;
    }
    return -1;
}

static void done_frame(void *d, struct wl_callback *c, uint32_t t)
{
    *(int*)d = 1;
}
static const struct wl_callback_listener frame_listener = { done_frame };

static void l_locked(void *d, struct ext_session_lock_v1 *l) { *(int*)d = 1; }
static void l_finished(void *d, struct ext_session_lock_v1 *l) {}
static const struct ext_session_lock_v1_listener lock_listener = {
    l_locked, l_finished
};

/* a session that starts locked, with tests/wayland/locker.c */

static int entered;

static void k_keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd,
                     uint32_t size) { close(fd); }
static void k_enter(void *d, struct wl_keyboard *k, uint32_t s,
                    struct wl_surface *w, struct wl_array *keys)
{
    ++entered;
}
static void k_leave(void *d, struct wl_keyboard *k, uint32_t s,
                    struct wl_surface *w) {}
static void k_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t,
                  uint32_t key, uint32_t st) {}
static void k_modifiers(void *d, struct wl_keyboard *k, uint32_t s,
                        uint32_t a, uint32_t b, uint32_t c, uint32_t e) {}
static void k_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t e) {}
static const struct wl_keyboard_listener k_listener = {
    k_keymap, k_enter, k_leave, k_key, k_modifiers, k_repeat
};

/*! How many times the locker locked. */
static int lockers(void)
{
    FILE *f = fopen("ran", "r");
    int n = 0, c;

    if (!f) return 0;
    while ((c = fgetc(f)) != EOF) n += c == '\n';
    fclose(f);
    return n;
}

static void touch(const char *name)
{
    FILE *f = fopen(name, "w");

    if (f) fclose(f);
}

static void start_locked(void)
{
    struct zwp_virtual_keyboard_v1 *k = keyboard_new();
    uint64_t end;
    bool covered = true;
    int i, n;
    Win w;

    ok(all_show(WIDE, TALL), "each monitor starts with its picture");
    ok(WAIT(lockers() == 1), "the locker is started");
    wl_keyboard_add_listener(wl_seat_get_keyboard(seat), &k_listener, NULL);
    win_open(&w, "under", 0xffffff);
    for (i = 0; i < n_monitors; ++i) wallpaper(&monitors[i]);
    key(k, KEY_A, true);
    key(k, KEY_A, false);
    /* past what it waits for wallpapers */
    run_for(4500);
    ok(all_show(WIDE, TALL), "with windows and wallpapers it stays covered");
    ok(!entered, "and a window has no keyboard");

    touch("die");
    end = now_ms() + 3000;
    while (lockers() < 2 && now_ms() < end)
        covered = all_show(WIDE, TALL) && covered;
    ok(lockers() == 2, "a locker that dies is started again");
    ok(covered && all_show(WIDE, TALL), "and nothing shows meanwhile");

    xdg_toplevel_set_minimized(w.top);
    touch("unlock");
    n = fade(&monitors[0], WALL, 3000);
    printf("# %d steps\n", n);
    ok(n > 1, "once unlocked it fades to the desktop");
    win_open(&w, "after", 0xffffff);
    ok(WAIT(entered), "where windows have the keyboard");
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "";
    int i, n;

    setup();
    wl_registry_add_listener(wl_display_get_registry(dpy), &m_registry, NULL);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);
    if (n_monitors != (strcmp(what, "quiet") ? 3 : 1) || !layer_shell) {
        printf("Bail out! %d monitors\n", n_monitors);
        return 2;
    }

    if (!strcmp(what, "locked") && argc > 2 && !chdir(argv[2])) {
        start_locked();
    } else if (!strcmp(what, "bare") && argc > 2 && !chdir(argv[2])) {
        uint64_t since;

        ok(WAIT(lockers() == 1), "the locker is started");
        run_for(4500);
        ok(all_show(WIDE, TALL), "it stays covered");
        since = now_ms();
        touch("unlock");
        while (all_show(WIDE, TALL) && now_ms() - since < 6000) run_for(20);
        ok(now_ms() - since < 2000, "and fades as soon as it is unlocked");
    } else if (!strcmp(what, "covered")) {
        for (i = 0; i < n_monitors; ++i) wallpaper(&monitors[i]);
        run_for(300);
        ok(all_show(BLACK, BLACK), "without a picture the cover is black");
    } else if (!strcmp(what, "none")) {
        ok(all_show(BLACK, BLACK), "without a picture nothing is over all");
    } else if (!strcmp(what, "alone")) {
        ok(all_show(WIDE, TALL), "each monitor starts with its picture");
        n = fade(&monitors[0], BLACK, 8000);
        printf("# %d steps\n", n);
        ok(n > 1, "it fades without a wallpaper too");
        run_for(200);
        ok(all_show(BLACK, BLACK), "on all of them");
    } else if (!strcmp(what, "quiet")) {
        /* looking has the monitor drawn: run.sh counts the steps instead */
        for (i = 0; i < n_monitors; ++i) wallpaper(&monitors[i]);
        run_for(800);
        ok(all_show(WALL, WALL), "the picture is gone in time");
    } else if (!strcmp(what, "lock")) {
        struct ext_session_lock_v1 *l;
        int locked = 0;

        ok(all_show(WIDE, TALL), "each monitor starts with its picture");
        l = ext_session_lock_manager_v1_lock(locks);
        ext_session_lock_v1_add_listener(l, &lock_listener, &locked);
        ok(WAIT(locked), "the screen can be locked");
        ok(all_show(BLACK, BLACK), "the lock is over the picture");
        ext_session_lock_v1_unlock_and_destroy(l);
        wl_display_roundtrip(dpy);
    } else {
        Win w;
        int drawn = 0;

        ok(all_show(WIDE, TALL), "each monitor starts with its picture");
        win_open(&w, "under", 0xffffff);
        wl_callback_add_listener(wl_surface_frame(w.surface), &frame_listener,
                                 &drawn);
        win_paint(&w);
        ok(WAIT(drawn), "a window under it is told to draw");
        ok(all_show(WIDE, TALL), "and isn't seen");
        /* out of the way of what is looked at below */
        wl_surface_attach(w.surface, NULL, 0, 0);
        wl_surface_commit(w.surface);

        for (i = 0; i < n_monitors - 1; ++i) wallpaper(&monitors[i]);
        run_for(300);
        ok(all_show(WIDE, TALL), "it waits for the last wallpaper");
        wallpaper(&monitors[i]);
        n = fade(&monitors[0], WALL, 2000);
        printf("# %d steps\n", n);
        ok(n > 1, "then it fades to it");
        run_for(200);
        ok(all_show(WALL, WALL), "on all of them");
    }
    printf("1..%d\n", tests);
    return failed;
}
