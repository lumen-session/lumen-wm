/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   What several clients of tests/wayland share: a connection, windows of one
   colour, a virtual keyboard, what lumen_state_v1 says of a window, and TAP.
   One file includes it per program. */

#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-session-lock-v1-client-protocol.h"
#include "lumen-state-v1-client-protocol.h"
#include "primary-selection-unstable-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

typedef struct {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    uint32_t color;
    int w, h;                   /* as it was told, or else its own */
    bool activated, maximized;  /* the last configure said so */
    int configures;
    bool mute;                  /* it answers no configure */
} Win;

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_output *output;
static struct xdg_wm_base *wm;
static struct zxdg_decoration_manager_v1 *decorations;
static struct ext_session_lock_manager_v1 *locks;
static struct zwp_virtual_keyboard_manager_v1 *vkbds;
static struct zwp_primary_selection_device_manager_v1 *primaries;
static struct zwlr_screencopy_manager_v1 *screencopy;
static struct lumen_state_v1 *state;
static int tests, failed;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    fflush(stdout);
    if (!pass) failed = 1;
}

static uint64_t now_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000ull + t.tv_nsec / 1000000;
}

static void pump(void)
{
    struct pollfd p = { wl_display_get_fd(dpy), POLLIN, 0 };

    wl_display_dispatch_pending(dpy);
    wl_display_flush(dpy);
    if (poll(&p, 1, 20) > 0 && wl_display_dispatch(dpy) < 0) {
        printf("Bail out! lost the compositor: error %d\n",
               wl_display_get_error(dpy));
        exit(2);
    }
}

/*! Runs the events until COND, a few seconds at most. */
#define WAIT(cond) ({                                       \
    uint64_t end_ = now_ms() + 3000;                        \
    while (!(cond) && now_ms() < end_) pump();              \
    (cond); })

static inline void run_for(int ms)
{
    const uint64_t end = now_ms() + ms;

    while (now_ms() < end) pump();
}

static void c_ping(void *d, struct xdg_wm_base *b, uint32_t s)
{
    xdg_wm_base_pong(b, s);
}
static const struct xdg_wm_base_listener c_wm_listener = { c_ping };

static void c_global(void *d, struct wl_registry *r, uint32_t name,
                     const char *i, uint32_t version)
{
#define BIND(var, iface, v) \
    if (!strcmp(i, iface.name)) var = wl_registry_bind(r, name, &iface, v)
    BIND(compositor, wl_compositor_interface, 4);
    BIND(shm, wl_shm_interface, 1);
    BIND(seat, wl_seat_interface, 4);
    BIND(wm, xdg_wm_base_interface, 1);
    BIND(decorations, zxdg_decoration_manager_v1_interface, 1);
    BIND(locks, ext_session_lock_manager_v1_interface, 1);
    BIND(vkbds, zwp_virtual_keyboard_manager_v1_interface, 1);
    BIND(primaries, zwp_primary_selection_device_manager_v1_interface, 1);
    BIND(screencopy, zwlr_screencopy_manager_v1_interface, 1);
    BIND(state, lumen_state_v1_interface, 1);
    if (!output) BIND(output, wl_output_interface, 1);
#undef BIND
}
static void c_global_remove(void *d, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener c_registry_listener = {
    c_global, c_global_remove
};

static void setup(void)
{
    if ((dpy = wl_display_connect(NULL))) {
        wl_registry_add_listener(wl_display_get_registry(dpy),
                                 &c_registry_listener, NULL);
        wl_display_roundtrip(dpy);
    }
    if (!dpy || !compositor || !shm || !seat || !output || !wm ||
        !decorations || !locks || !vkbds || !screencopy || !state)
    {
        printf("Bail out! no compositor, or a global is missing\n");
        exit(2);
    }
    xdg_wm_base_add_listener(wm, &c_wm_listener, NULL);
}

/* windows */

static struct wl_buffer *shm_buffer(int w, int h, int stride, uint32_t format,
                                    uint32_t **pixels)
{
    const int fd = memfd_create("client", MFD_CLOEXEC);
    struct wl_shm_pool *pool;
    struct wl_buffer *b;

    if (fd < 0 || ftruncate(fd, stride * h) < 0) exit(2);
    *pixels = mmap(NULL, stride * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                   0);
    pool = wl_shm_create_pool(shm, fd, stride * h);
    b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

static void win_paint(Win *w)
{
    uint32_t *p;
    struct wl_buffer *b = shm_buffer(w->w, w->h, w->w * 4,
                                     WL_SHM_FORMAT_XRGB8888, &p);
    int i;

    for (i = 0; i < w->w * w->h; ++i) p[i] = w->color;
    munmap(p, w->w * w->h * 4);
    wl_surface_attach(w->surface, b, 0, 0);
    wl_surface_damage(w->surface, 0, 0, w->w, w->h);
    wl_surface_commit(w->surface);
    wl_buffer_destroy(b);
}

static void c_xdg_configure(void *d, struct xdg_surface *x, uint32_t s)
{
    Win *w = d;

    ++w->configures;
    if (w->mute) return;
    xdg_surface_ack_configure(x, s);
    win_paint(w);
}
static const struct xdg_surface_listener c_xdg_listener = { c_xdg_configure };

static void c_top_configure(void *d, struct xdg_toplevel *t, int32_t w,
                            int32_t h, struct wl_array *states)
{
    Win *win = d;
    uint32_t *s;

    if (w > 0 && h > 0) {
        win->w = w;
        win->h = h;
    }
    win->activated = win->maximized = false;
    wl_array_for_each(s, states) {
        if (*s == XDG_TOPLEVEL_STATE_ACTIVATED) win->activated = true;
        if (*s == XDG_TOPLEVEL_STATE_MAXIMIZED) win->maximized = true;
    }
}
static void c_top_close(void *d, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener c_top_listener = {
    .configure = c_top_configure, .close = c_top_close
};

/*! A window that Lumen decorates, shown. */
static inline void win_open(Win *w, const char *app_id, uint32_t color)
{
    memset(w, 0, sizeof(*w));
    w->color = color;
    w->w = 300;
    w->h = 200;
    w->surface = wl_compositor_create_surface(compositor);
    w->xdg = xdg_wm_base_get_xdg_surface(wm, w->surface);
    xdg_surface_add_listener(w->xdg, &c_xdg_listener, w);
    w->top = xdg_surface_get_toplevel(w->xdg);
    xdg_toplevel_add_listener(w->top, &c_top_listener, w);
    xdg_toplevel_set_app_id(w->top, app_id);
    zxdg_toplevel_decoration_v1_set_mode(
        zxdg_decoration_manager_v1_get_toplevel_decoration(decorations,
                                                           w->top),
        ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    wl_surface_commit(w->surface);
    WAIT(w->configures);
    run_for(300);
}

/* a keyboard */

static uint32_t c_time;

static inline struct zwp_virtual_keyboard_v1 *keyboard_new(void)
{
    static const char map[] = "xkb_keymap {\n"
        "xkb_keycodes { include \"evdev+aliases(qwerty)\" };\n"
        "xkb_types { include \"complete\" };\n"
        "xkb_compat { include \"complete\" };\n"
        "xkb_symbols { include \"pc+us+inet(evdev)\" };\n};\n";
    const int fd = memfd_create("keymap", MFD_CLOEXEC);
    struct zwp_virtual_keyboard_v1 *k;

    if (write(fd, map, sizeof(map)) < 0) exit(2);
    k = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(vkbds, seat);
    zwp_virtual_keyboard_v1_keymap(k, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                                   sizeof(map));
    wl_display_roundtrip(dpy);
    close(fd);
    return k;
}

static inline void key(struct zwp_virtual_keyboard_v1 *k, uint32_t code,
                       bool down)
{
    zwp_virtual_keyboard_v1_key(k, c_time += 10, code, down);
    wl_display_roundtrip(dpy);
}

/*! The modifiers that are down: 1 << 2 is Control, 1 << 6 is Super. */
static inline void mods(struct zwp_virtual_keyboard_v1 *k, uint32_t held)
{
    zwp_virtual_keyboard_v1_modifiers(k, held, 0, 0, 0);
    wl_display_roundtrip(dpy);
}

/* what the output shows */

typedef struct {
    struct wl_buffer *buffer;
    uint32_t *pixels;
    uint32_t w, h, stride;
    int done;
} Shot;

static void c_shot_buffer(void *d, struct zwlr_screencopy_frame_v1 *f,
                          uint32_t format, uint32_t w, uint32_t h,
                          uint32_t stride)
{
    Shot *s = d;

    s->w = w;
    s->h = h;
    s->stride = stride;
    s->buffer = shm_buffer(w, h, stride, format, &s->pixels);
    zwlr_screencopy_frame_v1_copy(f, s->buffer);
}
static void c_shot_flags(void *d, struct zwlr_screencopy_frame_v1 *f,
                         uint32_t flags) {}
static void c_shot_ready(void *d, struct zwlr_screencopy_frame_v1 *f,
                         uint32_t hi, uint32_t lo, uint32_t ns)
{
    ((Shot*)d)->done = 1;
}
static void c_shot_failed(void *d, struct zwlr_screencopy_frame_v1 *f)
{
    ((Shot*)d)->done = -1;
}
static const struct zwlr_screencopy_frame_v1_listener c_shot_listener = {
    .buffer = c_shot_buffer, .flags = c_shot_flags, .ready = c_shot_ready,
    .failed = c_shot_failed
};

/*! Whether two colours are the same, but for what drawing one with an alpha
  channel rounds off. */
static inline bool c_alike(uint32_t a, uint32_t b)
{
    int i;

    for (i = 0; i < 24; i += 8)
        if (abs((int)(a >> i & 0xff) - (int)(b >> i & 0xff)) > 4)
            return false;
    return true;
}

/*! How many pixels of a colour the output shows from y FROM to TO, which
  count from its bottom when negative. The colour's red and blue have to be
  the same, as the order of the bytes isn't looked at, which may be three or
  four for a pixel. */
static inline int shown(uint32_t color, int from, int to)
{
    struct zwlr_screencopy_frame_v1 *f =
        zwlr_screencopy_manager_v1_capture_output(screencopy, 0, output);
    Shot s = { 0 };
    int n = 0, y;
    uint32_t x;

    zwlr_screencopy_frame_v1_add_listener(f, &c_shot_listener, &s);
    WAIT(s.done);
    zwlr_screencopy_frame_v1_destroy(f);
    if (s.done == 1) {
        if (from < 0) from += s.h;
        if (to <= 0) to += s.h;
        for (y = from; y < to; ++y)
            for (x = 0; x < s.w; ++x) {
                const uint8_t *p = (uint8_t*)s.pixels + y * s.stride +
                    x * (s.stride / s.w);

                n += c_alike(p[0] | p[1] << 8 | p[2] << 16, color);
            }
    }
    if (s.pixels) munmap(s.pixels, s.stride * s.h);
    if (s.buffer) wl_buffer_destroy(s.buffer);
    return n;
}
