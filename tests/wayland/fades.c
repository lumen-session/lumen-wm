/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   What windows and popups look like, frame by frame, as they come and go: with
   the rules that run.sh writes to picom.conf, windows and popups fade, the
   start menu sinks and other windows turn to dust, and a window without the
   focus is darker. "fades still" is for no OpenGL and "fades other" for rules
   of another sort of window: all shows as it is from its first frame.
   Prints TAP. */

#define _GNU_SOURCE
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_output *output;
static struct xdg_wm_base *wm;
static struct zwlr_screencopy_manager_v1 *screencopy;
static struct wl_buffer *buffer;
static uint32_t *pixel;
static int tests, failed, done;

typedef struct {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    struct xdg_popup *popup;
    bool configured;
} Win;

/* what a pixel was in the frames since */
typedef struct { int seen[256], n; } Film;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

static void f_buffer(void *d, struct zwlr_screencopy_frame_v1 *f,
                     uint32_t format, uint32_t w, uint32_t h, uint32_t stride)
{
    if (!buffer) {
        const int fd = memfd_create("pixel", MFD_CLOEXEC);
        struct wl_shm_pool *pool;

        if (fd < 0 || ftruncate(fd, stride * h)) return;
        pixel = mmap(NULL, stride * h, PROT_READ, MAP_SHARED, fd, 0);
        pool = wl_shm_create_pool(shm, fd, stride * h);
        buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, format);
        wl_shm_pool_destroy(pool);
        close(fd);
    }
    zwlr_screencopy_frame_v1_copy(f, buffer);
}
static void f_flags(void *d, struct zwlr_screencopy_frame_v1 *f,
                    uint32_t flags) {}
static void f_ready(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t hi,
                    uint32_t lo, uint32_t ns) { done = 1; }
static void f_failed(void *d, struct zwlr_screencopy_frame_v1 *f)
{
    done = -1;
}
static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
    .buffer = f_buffer, .flags = f_flags, .ready = f_ready,
    .failed = f_failed
};

/*! How light a pixel is; all here is grey. */
static int look(int x, int y)
{
    struct zwlr_screencopy_frame_v1 *f =
        zwlr_screencopy_manager_v1_capture_output_region(screencopy, 0,
                                                         output, x, y, 1, 1);

    done = 0;
    zwlr_screencopy_frame_v1_add_listener(f, &frame_listener, NULL);
    while (!done && wl_display_dispatch(dpy) != -1);
    zwlr_screencopy_frame_v1_destroy(f);
    return done > 0 && pixel ? (int)(*pixel >> 8 & 0xff) : -1;
}

static double now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void film(Film *f, int x, int y, double seconds)
{
    const double end = now() + seconds;

    f->n = 0;
    while (now() < end && f->n < 256) f->seen[f->n++] = look(x, y);
}

static bool near(int a, int b)
{
    return a >= b - 3 && a <= b + 3;
}

/*! How many frames were neither. */
static int between(const Film *f, int a, int b)
{
    int i, n = 0;

    for (i = 0; i < f->n; ++i) n += !near(f->seen[i], a) && !near(f->seen[i], b);
    return n;
}

static int last(const Film *f)
{
    return f->n ? f->seen[f->n - 1] : -1;
}

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    if (!strcmp(i, wl_compositor_interface.name))
        compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(i, wl_shm_interface.name))
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(i, wl_output_interface.name) && !output)
        output = wl_registry_bind(r, name, &wl_output_interface, 1);
    else if (!strcmp(i, xdg_wm_base_interface.name))
        wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 2);
    else if (!strcmp(i, zwlr_screencopy_manager_v1_interface.name))
        screencopy = wl_registry_bind(r, name,
            &zwlr_screencopy_manager_v1_interface, 1);
}
static void global_remove(void *data, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static void ping(void *data, struct xdg_wm_base *b, uint32_t serial)
{
    xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wm_listener = { ping };

static void xdg_configure(void *data, struct xdg_surface *x, uint32_t serial)
{
    ((Win*)data)->configured = true;
    xdg_surface_ack_configure(x, serial);
}
static const struct xdg_surface_listener xdg_listener = { xdg_configure };
static void top_configure(void *data, struct xdg_toplevel *t, int32_t w,
                          int32_t h, struct wl_array *states) {}
static void top_close(void *data, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener top_listener = {
    top_configure, top_close
};
static void popup_configure(void *data, struct xdg_popup *p, int32_t x,
                            int32_t y, int32_t w, int32_t h) {}
static void popup_done(void *data, struct xdg_popup *p) {}
static const struct xdg_popup_listener popup_listener = {
    popup_configure, popup_done
};

static void draw(Win *w, int width, int height, int grey)
{
    const int size = width * height * 4, fd = memfd_create("fades", 0);
    struct wl_shm_pool *pool;
    uint32_t *p;
    int i;

    if (ftruncate(fd, size) < 0) return;
    p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (i = 0; i < width * height; ++i) p[i] = grey * 0x10101;
    munmap(p, size);
    pool = wl_shm_create_pool(shm, fd, size);
    wl_surface_attach(w->surface,
                      wl_shm_pool_create_buffer(pool, 0, width, height,
                                                width * 4,
                                                WL_SHM_FORMAT_XRGB8888), 0, 0);
    wl_surface_damage(w->surface, 0, 0, width, height);
    wl_surface_commit(w->surface);
    wl_shm_pool_destroy(pool);
    close(fd);
}

/*! A window on another, or a popup of it at 50, 50. */
static void show(Win *w, const char *app, Win *parent, int width, int height,
                 int grey)
{
    memset(w, 0, sizeof(*w));
    w->surface = wl_compositor_create_surface(compositor);
    w->xdg = xdg_wm_base_get_xdg_surface(wm, w->surface);
    xdg_surface_add_listener(w->xdg, &xdg_listener, w);
    if (parent) {
        struct xdg_positioner *p = xdg_wm_base_create_positioner(wm);

        xdg_positioner_set_size(p, width, height);
        xdg_positioner_set_anchor_rect(p, 50, 50, 1, 1);
        xdg_positioner_set_anchor(p, XDG_POSITIONER_ANCHOR_TOP_LEFT);
        xdg_positioner_set_gravity(p, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        w->popup = xdg_surface_get_popup(w->xdg, parent->xdg, p);
        xdg_popup_add_listener(w->popup, &popup_listener, w);
        xdg_positioner_destroy(p);
    } else {
        w->top = xdg_surface_get_toplevel(w->xdg);
        xdg_toplevel_add_listener(w->top, &top_listener, w);
        xdg_toplevel_set_app_id(w->top, app);
    }
    wl_surface_commit(w->surface);
    while (!w->configured && wl_display_dispatch(dpy) != -1);
    draw(w, width, height, grey);
    wl_display_flush(dpy);
}

static void go(Win *w)
{
    if (w->popup) xdg_popup_destroy(w->popup);
    if (w->top) xdg_toplevel_destroy(w->top);
    xdg_surface_destroy(w->xdg);
    wl_surface_destroy(w->surface);
    wl_display_flush(dpy);
}

int main(int argc, char **argv)
{
    /* the middle of the screen, where all of them show */
    const int x = 640, y = 360;
    const bool moves = argc < 2;
    struct wl_registry *r;
    Win first, second, popup;
    Film f;
    int back;

    if (!(dpy = wl_display_connect(NULL))) return 1;
    r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!compositor || !shm || !output || !wm || !screencopy) {
        printf("Bail out! a global is missing\n");
        return 1;
    }
    xdg_wm_base_add_listener(wm, &wm_listener, NULL);
    back = look(x, y);
    /* OpenGL's programs are made as the first one is drawn */
    show(&first, "none", NULL, 200, 150, 240);
    film(&f, x, y, 0.8);
    go(&first);
    sleep(2);

    show(&first, "one", NULL, 1200, 660, 240);
    film(&f, x, y, 0.6);
    ok(last(&f) == 240, "a window shows");
    ok(moves == (between(&f, back, 240) >= 3), moves ?
       "after it faded in" : "at once");

    show(&popup, NULL, &first, 1000, 500, 100);
    film(&f, x, y, 0.5);
    ok(last(&f) == 100, "a popup shows");
    ok(moves == (between(&f, 240, 100) >= 2), moves ?
       "after it faded in" : "at once");
    go(&popup);
    film(&f, x, y, 0.5);
    ok(last(&f) == 240, "it goes");
    ok(moves == (between(&f, 240, 100) >= 2), moves ?
       "after it faded out" : "at once");

    /* one that comes and goes over and over leaves nothing */
    for (int i = 0; i < 6; ++i) {
        show(&popup, NULL, &first, 1000, 500, 100);
        look(x, y);
        go(&popup);
    }
    film(&f, x, y, 0.5);
    ok(last(&f) == 240, "popups in a hurry leave nothing");

    show(&second, "two", NULL, 200, 150, 128);
    film(&f, 60, 360, 0.6);
    ok(moves ? near(last(&f), 216) : last(&f) == 240, moves ?
       "a window is darker without the focus" : "and none is darker");
    ok(!between(&f, 240, 216), "which it is at once");
    go(&second);
    film(&f, 60, 360, 0.6);
    ok(last(&f) == 240, "and no more once it has it again");
    go(&first);
    /* its right side goes last */
    film(&f, 1150, y, 0.3);
    ok(moves == (last(&f) == 240), moves ? "a window is still going, as dust" :
       "a window goes at once");
    sleep(2);

    show(&first, "lumen-start", NULL, 1200, 660, 240);
    film(&f, x, y, 0.6);
    ok(last(&f) == 240, "the start menu shows");
    ok(moves == (between(&f, back, 240) >= 3), moves ?
       "after it rose" : "at once");
    go(&first);
    film(&f, x, y, 0.5);
    ok(last(&f) == back, "it goes, and not as dust");
    ok(moves == (between(&f, back, 240) >= 3), moves ? "it sank" : "at once");
    printf("1..%d\n", tests);
    return failed;
}
