/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The popups of clients (menus, tooltips): one on a window and one on a
   layer surface are configured, so they can show, and stay on the output.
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

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct zwlr_layer_shell_v1 *layer_shell;
static int tests, failed;

typedef struct {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_popup *popup;
    bool configured, placed;
    int x, y, w, h;
} Win;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    if (!strcmp(i, wl_compositor_interface.name))
        compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(i, wl_shm_interface.name))
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(i, xdg_wm_base_interface.name))
        wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 2);
    else if (!strcmp(i, zwlr_layer_shell_v1_interface.name))
        layer_shell = wl_registry_bind(r, name,
                                       &zwlr_layer_shell_v1_interface, 1);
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

static void popup_configure(void *data, struct xdg_popup *p, int32_t x,
                            int32_t y, int32_t w, int32_t h)
{
    Win *win = data;
    win->placed = true;
    win->x = x; win->y = y; win->w = w; win->h = h;
}
static void popup_done(void *data, struct xdg_popup *p) {}
static void popup_repositioned(void *data, struct xdg_popup *p, uint32_t t) {}
static const struct xdg_popup_listener popup_listener = {
    popup_configure, popup_done, popup_repositioned
};

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *l,
                            uint32_t serial, uint32_t w, uint32_t h)
{
    ((Win*)data)->configured = true;
    zwlr_layer_surface_v1_ack_configure(l, serial);
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *l) {}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
    layer_configure, layer_closed
};

/*! Runs the events until *FLAG, a few seconds at most. */
static bool wait_for(const bool *flag)
{
    time_t end = time(NULL) + 3;

    while (!*flag && time(NULL) < end) {
        struct pollfd p = { wl_display_get_fd(dpy), POLLIN, 0 };

        if (wl_display_flush(dpy) < 0) return false;
        if (poll(&p, 1, 100) > 0 && wl_display_dispatch(dpy) < 0)
            return false;
    }
    return *flag;
}

static void show(Win *w, int width, int height)
{
    int size = width * height * 4, fd = memfd_create("popups", 0);
    struct wl_shm_pool *pool;

    if (ftruncate(fd, size) < 0) return;
    pool = wl_shm_create_pool(shm, fd, size);
    wl_surface_attach(w->surface,
                      wl_shm_pool_create_buffer(pool, 0, width, height,
                                                width * 4,
                                                WL_SHM_FORMAT_XRGB8888),
                      0, 0);
    wl_surface_damage(w->surface, 0, 0, width, height);
    wl_surface_commit(w->surface);
    wl_shm_pool_destroy(pool);
    close(fd);
}

static void window(Win *w)
{
    memset(w, 0, sizeof(*w));
    w->surface = wl_compositor_create_surface(compositor);
}

/*! A 200x100 popup at X, Y of PARENT (NULL: a layer surface takes it). */
static void popup(Win *w, struct xdg_surface *parent, int x, int y)
{
    struct xdg_positioner *p = xdg_wm_base_create_positioner(wm);

    window(w);
    xdg_positioner_set_size(p, 200, 100);
    xdg_positioner_set_anchor_rect(p, x, y, 1, 1);
    xdg_positioner_set_anchor(p, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(p, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(p,
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
    w->xdg = xdg_wm_base_get_xdg_surface(wm, w->surface);
    xdg_surface_add_listener(w->xdg, &xdg_listener, w);
    w->popup = xdg_surface_get_popup(w->xdg, parent, p);
    xdg_popup_add_listener(w->popup, &popup_listener, w);
    xdg_positioner_destroy(p);
}

static void popup_free(Win *w)
{
    xdg_popup_destroy(w->popup);
    xdg_surface_destroy(w->xdg);
    wl_surface_destroy(w->surface);
}

int main(void)
{
    struct xdg_toplevel *top;
    struct zwlr_layer_surface_v1 *layer;
    Win w, menu, sub, far, bar;

    if (!(dpy = wl_display_connect(NULL))) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        return 2;
    }
    wl_registry_add_listener(wl_display_get_registry(dpy),
                             &registry_listener, NULL);
    if (wl_display_roundtrip(dpy) < 0 || !compositor || !shm || !wm ||
        !layer_shell)
    {
        printf("Bail out! a global is missing\n");
        return 2;
    }
    xdg_wm_base_add_listener(wm, &wm_listener, NULL);

    window(&w);
    w.xdg = xdg_wm_base_get_xdg_surface(wm, w.surface);
    xdg_surface_add_listener(w.xdg, &xdg_listener, &w);
    top = xdg_surface_get_toplevel(w.xdg);
    wl_surface_commit(w.surface);
    ok(wait_for(&w.configured), "a window is configured");
    show(&w, 300, 200);
    wl_display_roundtrip(dpy);

    popup(&menu, w.xdg, 10, 20);
    wl_surface_commit(menu.surface);
    ok(wait_for(&menu.configured), "a window's popup is configured");
    ok(menu.placed && menu.x == 10 && menu.y == 20 && menu.w == 200 &&
       menu.h == 100, "it goes where it asked");
    show(&menu, 200, 100);

    popup(&sub, menu.xdg, 5, 5);
    wl_surface_commit(sub.surface);
    ok(wait_for(&sub.configured), "a popup's popup is configured");
    popup_free(&sub);
    popup_free(&menu);

    popup(&far, w.xdg, 100000, 10);
    wl_surface_commit(far.surface);
    ok(wait_for(&far.configured) && far.x < 100000,
       "a popup past the edge is moved back");
    popup_free(&far);

    window(&bar);
    layer = zwlr_layer_shell_v1_get_layer_surface(layer_shell, bar.surface,
        NULL, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "popups");
    zwlr_layer_surface_v1_add_listener(layer, &layer_listener, &bar);
    zwlr_layer_surface_v1_set_size(layer, 300, 30);
    wl_surface_commit(bar.surface);
    ok(wait_for(&bar.configured), "a layer surface is configured");
    show(&bar, 300, 30);
    popup(&menu, NULL, 10, 10);
    zwlr_layer_surface_v1_get_popup(layer, menu.popup);
    wl_surface_commit(menu.surface);
    ok(wait_for(&menu.configured), "a layer surface's popup is configured");
    popup_free(&menu);

    /* the window goes before its xdg surface, with a popup still open that
       then gets one of its own */
    popup(&menu, w.xdg, 10, 20);
    wl_surface_commit(menu.surface);
    wait_for(&menu.configured);
    show(&menu, 200, 100);
    xdg_toplevel_destroy(top);
    wl_display_roundtrip(dpy);
    popup(&sub, menu.xdg, 5, 5);
    wl_surface_commit(sub.surface);
    wl_display_roundtrip(dpy);
    popup_free(&sub);
    popup_free(&menu);
    xdg_surface_destroy(w.xdg);
    wl_surface_destroy(w.surface);
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
