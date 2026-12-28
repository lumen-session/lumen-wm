/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   A client that draws all the time, as a browser with something moving in it:
   told a size, it still shows a few frames of the one before. They aren't it
   asking for that size back, or both go on for ever; one it picks once it has
   answered is. Prints TAP. */

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include "lumen-state-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct lumen_state_v1 *state;
static struct wl_surface *surface;
static struct xdg_surface *xdg;
static int screen_w, screen_h, client_w, client_h, tests, failed;
static int told_w, told_h, told;    /* the last size it was told, how many */
static uint32_t serial;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

static void s_screen(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                     int32_t w, int32_t h) { screen_w = w; screen_h = h; }
static void s_workarea(void *d, struct lumen_state_v1 *s, int32_t x,
                       int32_t y, int32_t w, int32_t h) {}
static void s_desktops(void *d, struct lumen_state_v1 *s, uint32_t n,
                       uint32_t c) {}
static void s_number(void *d, struct lumen_state_v1 *s, uint32_t n) {}
static void s_window(void *d, struct lumen_state_v1 *s, struct wl_surface *w,
                     uint32_t st, int32_t desk, int32_t stack,
                     const char *title) {}
static void s_frame(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                    int32_t w, int32_t h) {}
static void s_client(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                     int32_t w, int32_t h) { client_w = w; client_h = h; }
static void s_done(void *d, struct lumen_state_v1 *s) {}
static const struct lumen_state_v1_listener state_listener = {
    .screen = s_screen, .workarea = s_workarea, .desktops = s_desktops,
    .focus = s_number, .popups = s_number, .window = s_window,
    .frame = s_frame, .client = s_client, .done = s_done
};

static void wm_ping(void *d, struct xdg_wm_base *w, uint32_t s)
{
    xdg_wm_base_pong(w, s);
}
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void x_configure(void *d, struct xdg_surface *x, uint32_t s)
{
    serial = s;
}
static const struct xdg_surface_listener xdg_listener = { x_configure };

static void t_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h,
                        struct wl_array *states)
{
    if (!w || !h || (w == told_w && h == told_h)) return;
    told_w = w;
    told_h = h;
    ++told;
}
static void t_close(void *d, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = t_configure, .close = t_close
};

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    if (!strcmp(i, wl_compositor_interface.name))
        compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(i, wl_shm_interface.name))
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(i, xdg_wm_base_interface.name)) {
        wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(wm, &wm_listener, NULL);
    } else if (!strcmp(i, lumen_state_v1_interface.name)) {
        state = wl_registry_bind(r, name, &lumen_state_v1_interface, 1);
        lumen_state_v1_add_listener(state, &state_listener, NULL);
    }
}
static void global_remove(void *data, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static void frame(int w, int h)
{
    const int size = w * h * 4, fd = memfd_create("late", MFD_CLOEXEC);
    struct wl_shm_pool *pool;

    if (fd < 0 || ftruncate(fd, size)) return;
    pool = wl_shm_create_pool(shm, fd, size);
    wl_surface_attach(surface,
        wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
                                  WL_SHM_FORMAT_XRGB8888), 0, 0);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_damage(surface, 0, 0, w, h);
    wl_surface_commit(surface);
}

static void settle(void)
{
    int i;

    for (i = 0; i < 5; ++i) {
        wl_display_roundtrip(dpy);
        usleep(20000);
    }
}

int main(void)
{
    struct wl_registry *r;
    struct xdg_toplevel *top;
    int w, h, i;

    if (!(dpy = wl_display_connect(NULL))) return 1;
    r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!compositor || !shm || !wm || !state) {
        printf("Bail out! a global is missing\n");
        return 1;
    }
    lumen_state_v1_refresh(state);
    wl_display_roundtrip(dpy);

    surface = wl_compositor_create_surface(compositor);
    xdg = xdg_wm_base_get_xdg_surface(wm, surface);
    xdg_surface_add_listener(xdg, &xdg_listener, NULL);
    top = xdg_surface_get_toplevel(xdg);
    xdg_toplevel_add_listener(top, &toplevel_listener, NULL);
    xdg_toplevel_set_title(top, "late");
    wl_surface_commit(surface);
    wl_display_roundtrip(dpy);
    xdg_surface_ack_configure(xdg, serial);

    /* it fits, then is made as large as the screen's free part */
    w = screen_w / 2;
    h = screen_h / 2;
    frame(w, h);
    settle();
    told = 0;
    xdg_toplevel_set_maximized(top);
    settle();
    ok(told == 1, "it is told a size");
    xdg_surface_ack_configure(xdg, serial);
    frame(told_w, told_h);
    settle();
    w = told_w;
    h = told_h;
    told = 0;
    xdg_toplevel_unset_maximized(top);
    settle();
    ok(told == 1 && (told_w != w || told_h != h), "and another");
    for (i = 0; i < 6; ++i) {
        frame(w, h);
        settle();
    }
    ok(told == 1, "frames from before it answers don't ask for the old one");
    xdg_surface_ack_configure(xdg, serial);
    frame(told_w, told_h);
    settle();
    ok(told == 1, "nor is it told again once it has it");

    frame(told_w - 40, told_h - 30);
    w = told_w - 40;
    h = told_h - 30;
    settle();
    lumen_state_v1_refresh(state);
    wl_display_roundtrip(dpy);
    ok(client_w == w && client_h == h, "a size it picks after that is its");
    printf("1..%d\n", tests);
    return failed;
}
