/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Position, rotation, mode, scale and on/off of monitors, as wlr-randr and
   kanshi set them (zwlr_output_manager_v1), and what windows, layer surfaces
   and the pointer do about it. Prints TAP.

     outputs setup      three headless outputs nothing is remembered about;
                        leaves them set up as "restored" wants them
     outputs restored   Lumen started again: it remembers
     outputs defaults   it could not use what it remembered
     outputs repaired   the monitor on the right was off, and what is
                        remembered of it is no good
     outputs hotplug    with fake-monitors.so in the Lumen of LUMEN_PID */

#define _GNU_SOURCE
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "lumen-state-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

/* xrandr's "left" turns the picture counterclockwise, as 90 does here */
#define NORMAL WL_OUTPUT_TRANSFORM_NORMAL
#define LEFT WL_OUTPUT_TRANSFORM_90
#define RIGHT WL_OUTPUT_TRANSFORM_270

#define MAX 8

typedef struct { int x, y, w, h; } Box;

/* a monitor, as zwlr_output_manager_v1 tells it */
typedef struct {
    struct zwlr_output_head_v1 *proxy;
    char name[32];
    bool enabled;
    int x, y, transform;
    struct zwlr_output_mode_v1 *mode;
} Head;

typedef struct {
    struct zwlr_output_mode_v1 *proxy;
    int w, h, refresh;
} Mode;

/* the same, as every client sees it while it is on */
typedef struct {
    uint32_t global;
    struct wl_output *proxy;
    struct zxdg_output_v1 *xdg;
    char name[32];
    int transform;
    Box box;
} Out;

/* what to ask for; the size and position are left alone when w is 0 */
typedef struct {
    const char *name;
    bool off;
    int w, h, x, y, transform;
    double scale;
} Want;

typedef struct {
    struct wl_surface *surface;
    bool configured, closed;
    int w, h;
} Win;

enum { WAITING, SUCCEEDED, FAILED, CANCELLED };

static struct wl_display *dpy;
static struct wl_registry *registry;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct xdg_wm_base *wm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct zwlr_output_manager_v1 *manager;
static struct zxdg_output_manager_v1 *xdg_outputs;
static struct zwlr_virtual_pointer_manager_v1 *pointers;
static struct lumen_state_v1 *state;

static Head heads[MAX];
static Mode modes[256];
static Out outs[MAX];
static int n_heads, n_modes, n_outs;
static uint32_t serial;

static struct wl_surface *watched;  /* the window lumen_state_v1 tells of */
static bool in_watched, state_done;
static Box frame, client, screen;

static struct wl_surface *under;    /* the pointer */
static double under_x;

static int tests, failed;

static bool ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    fflush(stdout);
    if (!pass) failed = 1;
    return pass;
}

static void note(const char *what, Box b)
{
    printf("#   %s %dx%d+%d+%d\n", what, b.w, b.h, b.x, b.y);
}

/* the monitors */

static Mode *mode_of(struct zwlr_output_mode_v1 *m)
{
    int i;

    for (i = 0; i < n_modes; ++i)
        if (modes[i].proxy == m) return &modes[i];
    return NULL;
}

static void mode_size(void *data, struct zwlr_output_mode_v1 *m, int32_t w,
                      int32_t h)
{
    mode_of(m)->w = w;
    mode_of(m)->h = h;
}
static void mode_refresh(void *data, struct zwlr_output_mode_v1 *m, int32_t r)
{
    mode_of(m)->refresh = r;
}
static void mode_preferred(void *data, struct zwlr_output_mode_v1 *m) {}
static void mode_finished(void *data, struct zwlr_output_mode_v1 *m) {}
static const struct zwlr_output_mode_v1_listener mode_listener = {
    mode_size, mode_refresh, mode_preferred, mode_finished
};

static Head *head_of(struct zwlr_output_head_v1 *h)
{
    int i;

    for (i = 0; i < n_heads; ++i)
        if (heads[i].proxy == h) return &heads[i];
    return NULL;
}

static void head_name(void *d, struct zwlr_output_head_v1 *h, const char *s)
{
    snprintf(head_of(h)->name, sizeof(heads[0].name), "%s", s);
}
static void head_text(void *d, struct zwlr_output_head_v1 *h, const char *s) {}
static void head_size(void *d, struct zwlr_output_head_v1 *h, int32_t w,
                      int32_t hh) {}
static void head_mode(void *d, struct zwlr_output_head_v1 *h,
                      struct zwlr_output_mode_v1 *m)
{
    if (n_modes == 256) abort();
    memset(&modes[n_modes], 0, sizeof(Mode));
    modes[n_modes++].proxy = m;
    zwlr_output_mode_v1_add_listener(m, &mode_listener, NULL);
}
static void head_enabled(void *d, struct zwlr_output_head_v1 *h, int32_t on)
{
    head_of(h)->enabled = on;
}
static void head_current(void *d, struct zwlr_output_head_v1 *h,
                         struct zwlr_output_mode_v1 *m)
{
    head_of(h)->mode = m;
}
static void head_position(void *d, struct zwlr_output_head_v1 *h, int32_t x,
                          int32_t y)
{
    head_of(h)->x = x;
    head_of(h)->y = y;
}
static void head_transform(void *d, struct zwlr_output_head_v1 *h, int32_t t)
{
    head_of(h)->transform = t;
}
static void head_scale(void *d, struct zwlr_output_head_v1 *h, wl_fixed_t s) {}
static void head_finished(void *d, struct zwlr_output_head_v1 *h)
{
    Head *head = head_of(h);

    *head = heads[--n_heads];
}
static void head_sync(void *d, struct zwlr_output_head_v1 *h, uint32_t s) {}
static const struct zwlr_output_head_v1_listener head_listener = {
    head_name, head_text, head_size, head_mode, head_enabled, head_current,
    head_position, head_transform, head_scale, head_finished, head_text,
    head_text, head_text, head_sync
};

static void manager_head(void *data, struct zwlr_output_manager_v1 *m,
                         struct zwlr_output_head_v1 *h)
{
    if (n_heads == MAX) abort();
    memset(&heads[n_heads], 0, sizeof(Head));
    heads[n_heads++].proxy = h;
    zwlr_output_head_v1_add_listener(h, &head_listener, NULL);
}
static void manager_done(void *data, struct zwlr_output_manager_v1 *m,
                         uint32_t s)
{
    serial = s;
}
static void manager_finished(void *data, struct zwlr_output_manager_v1 *m) {}
static const struct zwlr_output_manager_v1_listener manager_listener = {
    manager_head, manager_done, manager_finished
};

static Out *out_of(struct wl_output *o)
{
    int i;

    for (i = 0; i < n_outs; ++i)
        if (outs[i].proxy == o) return &outs[i];
    return NULL;
}

static void out_geometry(void *data, struct wl_output *o, int32_t x,
                         int32_t y, int32_t pw, int32_t ph, int32_t subpixel,
                         const char *make, const char *model, int32_t t)
{
    out_of(o)->transform = t;
}
static void out_mode(void *data, struct wl_output *o, uint32_t flags,
                     int32_t w, int32_t h, int32_t refresh) {}
static void out_done(void *data, struct wl_output *o) {}
static void out_scale(void *data, struct wl_output *o, int32_t s) {}
static void out_name(void *data, struct wl_output *o, const char *name)
{
    snprintf(out_of(o)->name, sizeof(outs[0].name), "%s", name);
}
static void out_description(void *data, struct wl_output *o, const char *s) {}
static const struct wl_output_listener out_listener = {
    out_geometry, out_mode, out_done, out_scale, out_name, out_description
};

static Out *out_of_xdg(struct zxdg_output_v1 *x)
{
    int i;

    for (i = 0; i < n_outs; ++i)
        if (outs[i].xdg == x) return &outs[i];
    return NULL;
}

static void xdg_out_position(void *data, struct zxdg_output_v1 *o, int32_t x,
                             int32_t y)
{
    out_of_xdg(o)->box.x = x;
    out_of_xdg(o)->box.y = y;
}
static void xdg_out_size(void *data, struct zxdg_output_v1 *o, int32_t w,
                         int32_t h)
{
    out_of_xdg(o)->box.w = w;
    out_of_xdg(o)->box.h = h;
}
static void xdg_out_done(void *data, struct zxdg_output_v1 *o) {}
static void xdg_out_text(void *data, struct zxdg_output_v1 *o,
                         const char *s) {}
static const struct zxdg_output_v1_listener xdg_out_listener = {
    xdg_out_position, xdg_out_size, xdg_out_done, xdg_out_text, xdg_out_text
};

/* the window and the pointer */

static void st_screen(void *data, struct lumen_state_v1 *s, int32_t x,
                      int32_t y, int32_t w, int32_t h)
{
    screen = (Box){ x, y, w, h };
}
static void st_workarea(void *data, struct lumen_state_v1 *s, int32_t x,
                        int32_t y, int32_t w, int32_t h) {}
static void st_desktops(void *data, struct lumen_state_v1 *s, uint32_t n,
                        uint32_t current) {}
static void st_focus(void *data, struct lumen_state_v1 *s, uint32_t n) {}
static void st_popups(void *data, struct lumen_state_v1 *s, uint32_t n) {}
static void st_window(void *data, struct lumen_state_v1 *s,
                      struct wl_surface *surface, uint32_t states,
                      int32_t desktop, int32_t stack, const char *title)
{
    in_watched = surface && surface == watched;
}
static void st_frame(void *data, struct lumen_state_v1 *s, int32_t x,
                     int32_t y, int32_t w, int32_t h)
{
    if (in_watched) frame = (Box){ x, y, w, h };
}
static void st_client(void *data, struct lumen_state_v1 *s, int32_t x,
                      int32_t y, int32_t w, int32_t h)
{
    if (in_watched) client = (Box){ x, y, w, h };
}
static void st_done(void *data, struct lumen_state_v1 *s)
{
    state_done = true;
}
static const struct lumen_state_v1_listener state_listener = {
    st_screen, st_workarea, st_desktops, st_focus, st_popups, st_window,
    st_frame, st_client, st_done
};

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t s,
                      struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y)
{
    under = surface;
    under_x = wl_fixed_to_double(x);
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t s,
                      struct wl_surface *surface)
{
    under = NULL;
}
static void ptr_motion(void *data, struct wl_pointer *p, uint32_t t,
                       wl_fixed_t x, wl_fixed_t y)
{
    under_x = wl_fixed_to_double(x);
}
static void ptr_button(void *data, struct wl_pointer *p, uint32_t s,
                       uint32_t t, uint32_t b, uint32_t st) {}
static void ptr_axis(void *data, struct wl_pointer *p, uint32_t t, uint32_t a,
                     wl_fixed_t v) {}
static const struct wl_pointer_listener ptr_listener = {
    ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis
};

static void ping(void *data, struct xdg_wm_base *b, uint32_t s)
{
    xdg_wm_base_pong(b, s);
}
static const struct xdg_wm_base_listener wm_listener = { ping };

static void add_out(uint32_t name)
{
    Out *o = &outs[n_outs++];

    if (n_outs > MAX) abort();
    memset(o, 0, sizeof(*o));
    o->global = name;
    o->proxy = wl_registry_bind(registry, name, &wl_output_interface, 4);
    wl_output_add_listener(o->proxy, &out_listener, NULL);
    o->xdg = zxdg_output_manager_v1_get_xdg_output(xdg_outputs, o->proxy);
    zxdg_output_v1_add_listener(o->xdg, &xdg_out_listener, NULL);
}

static uint32_t early[MAX];     /* outputs from before xdg_outputs */
static int n_early;

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
#define BIND(var, type, v) \
    else if (!strcmp(i, type##_interface.name)) \
        var = wl_registry_bind(r, name, &type##_interface, v)
    if (!strcmp(i, wl_output_interface.name)) {
        if (xdg_outputs) add_out(name);
        else if (n_early < MAX) early[n_early++] = name;
    }
    BIND(compositor, wl_compositor, 4);
    BIND(shm, wl_shm, 1);
    BIND(seat, wl_seat, 1);
    BIND(wm, xdg_wm_base, 2);
    BIND(layer_shell, zwlr_layer_shell_v1, 1);
    BIND(manager, zwlr_output_manager_v1, 4);
    BIND(xdg_outputs, zxdg_output_manager_v1, 3);
    BIND(pointers, zwlr_virtual_pointer_manager_v1, 1);
    BIND(state, lumen_state_v1, 1);
#undef BIND
}
static void global_remove(void *data, struct wl_registry *r, uint32_t name)
{
    int i;

    for (i = 0; i < n_outs; ++i)
        if (outs[i].global == name) {
            zxdg_output_v1_destroy(outs[i].xdg);
            wl_output_destroy(outs[i].proxy);
            outs[i] = outs[--n_outs];
            return;
        }
}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

/* waiting */

static bool pump(void)
{
    struct pollfd p = { wl_display_get_fd(dpy), POLLIN, 0 };

    if (wl_display_flush(dpy) < 0) return false;
    return poll(&p, 1, 50) <= 0 || wl_display_dispatch(dpy) >= 0;
}

/*! Runs the events until COND is so, a few seconds at most. */
#define WAIT_FOR(cond) ({ \
    time_t end_ = time(NULL) + 3; \
    while (!(cond) && time(NULL) < end_ && pump()); \
    (cond); \
})

static void sync_state(void)
{
    state_done = false;
    lumen_state_v1_refresh(state);
    WAIT_FOR(state_done);
}

static bool same(Box a, Box b)
{
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

/*! Waits for the window's frame to fill B, but for the same margin around it
  that maximized windows leave. */
static bool frame_fills(Box b)
{
    time_t end = time(NULL) + 3;
    bool fills;

    do {
        int m;

        sync_state();
        m = frame.x - b.x;
        fills = m >= 0 && m < 20 &&
            same(frame, (Box){ b.x + m, b.y + m, b.w - 2*m, b.h - 2*m });
    } while (!fills && time(NULL) < end);
    if (!fills) note("the window is", frame);
    return fills;
}

static bool layout_now(const Want *want, int n)
{
    int i, j, on = 0;

    for (i = 0; i < n; ++i) {
        const Want *w = &want[i];
        Head *h = NULL;
        Out *o = NULL;

        for (j = 0; j < n_heads; ++j)
            if (!strcmp(heads[j].name, w->name)) h = &heads[j];
        for (j = 0; j < n_outs; ++j)
            if (!strcmp(outs[j].name, w->name)) o = &outs[j];
        if (!h || h->enabled == w->off || !o != w->off) return false;
        if (w->off) continue;
        ++on;
        if (h->x != w->x || h->y != w->y || h->transform != w->transform ||
            o->transform != w->transform ||
            !same(o->box, (Box){ w->x, w->y, w->w, w->h }))
            return false;
    }
    return n_heads == n && n_outs == on;
}

/*! Whether the monitors are WANT; w and h are their size in the layout. */
static bool layout_is(const Want *want, int n)
{
    int i;

    if (WAIT_FOR(layout_now(want, n))) return true;
    for (i = 0; i < n_heads; ++i)
        printf("#   head %s: %s at %d,%d, transform %d\n", heads[i].name,
               heads[i].enabled ? "on" : "off", heads[i].x, heads[i].y,
               heads[i].transform);
    for (i = 0; i < n_outs; ++i) note(outs[i].name, outs[i].box);
    return false;
}

/* asking */

static void config_succeeded(void *data, struct zwlr_output_configuration_v1 *c)
{
    *(int*)data = SUCCEEDED;
}
static void config_failed(void *data, struct zwlr_output_configuration_v1 *c)
{
    *(int*)data = FAILED;
}
static void config_cancelled(void *data, struct zwlr_output_configuration_v1 *c)
{
    *(int*)data = CANCELLED;
}
static const struct zwlr_output_configuration_v1_listener config_listener = {
    config_succeeded, config_failed, config_cancelled
};

/*! Asks for WANT, or whether it would do; returns the answer. */
static int configure(const Want *want, int n, bool test)
{
    struct zwlr_output_configuration_v1 *c;
    int i, j, answer = WAITING;

    c = zwlr_output_manager_v1_create_configuration(manager, serial);
    zwlr_output_configuration_v1_add_listener(c, &config_listener, &answer);
    for (i = 0; i < n; ++i) {
        const Want *w = &want[i];
        struct zwlr_output_configuration_head_v1 *ch;

        for (j = 0; j < n_heads && strcmp(heads[j].name, w->name); ++j);
        if (j == n_heads) return WAITING;
        if (w->off) {
            zwlr_output_configuration_v1_disable_head(c, heads[j].proxy);
            continue;
        }
        ch = zwlr_output_configuration_v1_enable_head(c, heads[j].proxy);
        if (!w->w) continue;
        zwlr_output_configuration_head_v1_set_custom_mode(ch, w->w, w->h, 0);
        zwlr_output_configuration_head_v1_set_position(ch, w->x, w->y);
        zwlr_output_configuration_head_v1_set_transform(ch, w->transform);
        zwlr_output_configuration_head_v1_set_scale(ch,
            wl_fixed_from_double(w->scale ? w->scale : 1));
    }
    if (test) zwlr_output_configuration_v1_test(c);
    else zwlr_output_configuration_v1_apply(c);
    WAIT_FOR(answer != WAITING);
    zwlr_output_configuration_v1_destroy(c);
    wl_display_roundtrip(dpy);
    return answer;
}

/* windows */

static void show(struct wl_surface *s, int width, int height)
{
    int size = width * height * 4, fd = memfd_create("outputs", 0);
    struct wl_shm_pool *pool;

    if (ftruncate(fd, size) < 0) return;
    pool = wl_shm_create_pool(shm, fd, size);
    wl_surface_attach(s, wl_shm_pool_create_buffer(pool, 0, width, height,
                                                   width * 4,
                                                   WL_SHM_FORMAT_XRGB8888),
                      0, 0);
    wl_surface_damage(s, 0, 0, width, height);
    wl_surface_commit(s);
    wl_shm_pool_destroy(pool);
    close(fd);
}

static void xdg_configure(void *data, struct xdg_surface *x, uint32_t s)
{
    Win *w = data;

    w->configured = true;
    xdg_surface_ack_configure(x, s);
    show(w->surface, w->w ? w->w : 300, w->h ? w->h : 200);
}
static const struct xdg_surface_listener xdg_listener = { xdg_configure };

static void top_configure(void *data, struct xdg_toplevel *t, int32_t w,
                          int32_t h, struct wl_array *states)
{
    ((Win*)data)->w = w;
    ((Win*)data)->h = h;
}
static void top_close(void *data, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener top_listener = {
    top_configure, top_close
};

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *l,
                            uint32_t s, uint32_t w, uint32_t h)
{
    Win *win = data;

    win->configured = true;
    win->w = w;
    win->h = h;
    zwlr_layer_surface_v1_ack_configure(l, s);
    show(win->surface, w, h);
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *l)
{
    ((Win*)data)->closed = true;
}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
    layer_configure, layer_closed
};

/*! A layer surface that covers a monitor. */
static struct zwlr_layer_surface_v1 *cover(Win *w, const char *name)
{
    struct zwlr_layer_surface_v1 *l;
    int i;

    memset(w, 0, sizeof(*w));
    for (i = 0; i < n_outs && strcmp(outs[i].name, name); ++i);
    w->surface = wl_compositor_create_surface(compositor);
    l = zwlr_layer_shell_v1_get_layer_surface(layer_shell, w->surface,
        i < n_outs ? outs[i].proxy : NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "outputs");
    zwlr_layer_surface_v1_add_listener(l, &layer_listener, w);
    zwlr_layer_surface_v1_set_anchor(l, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(l, -1);
    wl_surface_commit(w->surface);
    WAIT_FOR(w->configured);
    return l;
}

/* the setup this is for: a wide monitor between two on their sides (the
   headless backend announces its last output first) */
static const Want real_ask[] = {
    { "HEADLESS-3", false, 1600, 900, 0, 0, LEFT },
    { "HEADLESS-2", false, 3440, 1440, 900, 0, NORMAL },
    { "HEADLESS-1", false, 1600, 900, 4340, 0, RIGHT },
};
static const Want real_layout[] = {
    { "HEADLESS-3", false, 900, 1600, 0, 0, LEFT },
    { "HEADLESS-2", false, 3440, 1440, 900, 0, NORMAL },
    { "HEADLESS-1", false, 900, 1600, 4340, 0, RIGHT },
};
static const Want row[] = {
    { "HEADLESS-3", false, 1280, 720, 0, 0, NORMAL },
    { "HEADLESS-2", false, 1280, 720, 1280, 0, NORMAL },
    { "HEADLESS-1", false, 1280, 720, 2560, 0, NORMAL },
};

/*! A window goes with its monitor when another one goes off or comes on. */
static void follow(Win *win)
{
    const Box there = { 4500, 100, 300, 200 }, here = { 3600, 100, 300, 200 };
    Want w[3];
    int i;

    for (i = 0; i < 2; ++i) {
        lumen_state_v1_set_state(state, win->surface,
                                 LUMEN_STATE_V1_STATE_MAXIMIZED,
                                 LUMEN_STATE_V1_ACTION_REMOVE);
        lumen_state_v1_move_resize(state, win->surface, there.x, there.y,
                                   there.w, there.h);
        WAIT_FOR((sync_state(), same(client, there)));
        if (i)
            lumen_state_v1_set_state(state, win->surface,
                                     LUMEN_STATE_V1_STATE_MAXIMIZED,
                                     LUMEN_STATE_V1_ACTION_ADD);
        memcpy(w, real_layout, sizeof(w));
        w[0].off = true;
        w[1].w = w[2].w = 0;
        configure(w, 3, false);
        if (i) {
            ok(frame_fills((Box){ 3440, 0, 900, 1600 }),
               "and so does a maximized one");
            lumen_state_v1_set_state(state, win->surface,
                                     LUMEN_STATE_V1_STATE_MAXIMIZED,
                                     LUMEN_STATE_V1_ACTION_REMOVE);
            ok(WAIT_FOR((sync_state(), same(client, here))),
               "also where it was before");
        } else if (!ok(WAIT_FOR((sync_state(), same(client, here))),
                       "a window goes with its monitor"))
            note("it is", client);
        w[0].off = false;
        w[0].w = 0;
        configure(w, 3, false);
        if (!ok(WAIT_FOR((sync_state(), same(client, there))), "and back"))
            note("it is", client);
    }
}

static void late_global(void *data, struct wl_registry *r, uint32_t name,
                        const char *i, uint32_t version)
{
    if (!strcmp(i, zwlr_output_manager_v1_interface.name))
        *(void**)data = wl_registry_bind(r, name,
                                         &zwlr_output_manager_v1_interface, 4);
}
static const struct wl_registry_listener late_listener = {
    late_global, global_remove
};

/*! Clients that know less of the monitors than others: wlroots 0.18 doesn't
  tell them the mode that comes, and aborts for it. */
static void unaware(void)
{
    struct wl_display *late = wl_display_connect(NULL);
    void *bound = NULL;
    Want w[3];
    int i;

    memcpy(w, real_layout, sizeof(w));
    w[0].w = w[1].w = 0;
    w[2].off = true;
    configure(w, 3, false);
    wl_registry_add_listener(wl_display_get_registry(late), &late_listener,
                             &bound);
    wl_display_roundtrip(late);
    wl_display_roundtrip(late);
    w[2].off = false;
    w[2].w = 0;
    ok(bound && configure(w, 3, false) == SUCCEEDED &&
       layout_is(real_layout, 3) && wl_display_roundtrip(late) >= 0,
       "a client that came while a monitor was off hears that it is on");

    for (i = 0; i < n_modes; ++i) zwlr_output_mode_v1_release(modes[i].proxy);
    n_modes = 0;
    memcpy(w, real_ask, sizeof(w));
    w[2].w = 1500;
    ok(configure(w, 3, false) == SUCCEEDED &&
       configure(real_ask, 3, false) == SUCCEEDED &&
       layout_is(real_layout, 3) && wl_display_roundtrip(late) >= 0,
       "so does one that let go of its modes");
    for (i = 0; i < n_heads; ++i)
        if (!mode_of(heads[i].mode)) break;
    ok(i == 3, "and is told them again");
    wl_display_disconnect(late);
}

static void setup(void)
{
    Want w[3];
    Win win = { 0 }, side, wide;
    struct xdg_surface *xs;
    struct xdg_toplevel *top;
    struct wl_pointer *ptr;
    struct zwlr_virtual_pointer_v1 *vptr;
    int i;

    ok(layout_is(row, 3), "monitors start side by side");

    ok(configure(real_ask, 3, true) == SUCCEEDED, "a layout can be tested");
    ok(layout_is(row, 3), "a test changes nothing");
    memcpy(w, real_ask, sizeof(w));
    w[2].scale = 100;
    ok(configure(w, 3, false) == FAILED, "an absurd scale fails");
    w[2].scale = 1;
    w[2].w = w[2].h = 1000000;
    ok(configure(w, 3, true) == FAILED, "so does the test of an absurd mode");
    ok(configure(w, 3, false) == FAILED, "and that mode");
    ok(layout_is(row, 3), "what fails changes nothing");

    memcpy(w, real_ask, sizeof(w));
    for (i = 0; i < 3; ++i) {
        w[i].x -= 500;
        w[i].y += 300;
    }
    ok(configure(w, 3, false) == SUCCEEDED, "a layout is applied");
    ok(layout_is(real_layout, 3), "rotated, and from 0,0 on");

    win.surface = watched = wl_compositor_create_surface(compositor);
    xs = xdg_wm_base_get_xdg_surface(wm, win.surface);
    xdg_surface_add_listener(xs, &xdg_listener, &win);
    top = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(top, &top_listener, &win);
    wl_surface_commit(win.surface);
    WAIT_FOR(win.configured);
    WAIT_FOR((sync_state(), frame.w > 0));
    lumen_state_v1_move_resize(state, win.surface, 4500, 100, 300, 200);
    lumen_state_v1_set_state(state, win.surface,
                             LUMEN_STATE_V1_STATE_MAXIMIZED,
                             LUMEN_STATE_V1_ACTION_ADD);
    ok(frame_fills((Box){ 4340, 0, 900, 1600 }),
       "a maximized window fills the rotated monitor");
    ok(WAIT_FOR(win.w == client.w && win.h == client.h) && win.h > 1500,
       "and its client is told");
    ok(same(screen, (Box){ 0, 0, 5240, 1600 }), "the layout's size is known");

    zwlr_layer_surface_v1_destroy(cover(&side, "HEADLESS-1"));
    wl_surface_destroy(side.surface);
    ok(side.w == 900 && side.h == 1600,
       "a layer surface covers the rotated monitor");
    cover(&side, "HEADLESS-1");
    cover(&wide, "HEADLESS-2");

    memcpy(w, real_ask, sizeof(w));
    w[2].transform = NORMAL;
    ok(configure(w, 3, false) == SUCCEEDED, "a monitor is turned upright");
    ok(frame_fills((Box){ 4340, 0, 1600, 900 }), "the maximized window follows");
    ok(WAIT_FOR(side.w == 1600 && side.h == 900),
       "the layer surface follows");

    ptr = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(ptr, &ptr_listener, NULL);
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(pointers,
                                                                  seat);
    zwlr_virtual_pointer_v1_motion_absolute(vptr, 0, 5000, 500, 5940, 1600);
    zwlr_virtual_pointer_v1_frame(vptr);
    ok(WAIT_FOR(under == side.surface), "the pointer is on that monitor");
    ok(configure(real_ask, 3, false) == SUCCEEDED &&
       layout_is(real_layout, 3), "and it is turned back");

    memcpy(w, real_layout, sizeof(w));
    w[0].w = w[1].w = 0;
    w[2].off = true;
    ok(configure(w, 3, false) == SUCCEEDED, "a monitor is turned off");
    memcpy(w, real_layout, sizeof(w));
    w[2].off = true;
    ok(layout_is(w, 3), "it leaves the layout");
    ok(WAIT_FOR(side.closed) && !wide.closed,
       "its layer surface is closed, and no other");
    ok(WAIT_FOR(under == wide.surface) && under_x > 3400 && under_x < 3440,
       "the pointer goes to the closest monitor left");
    sync_state();
    ok(frame.x + frame.w <= 4340 && screen.w == 4340,
       "the window comes back into view");

    for (i = 0; i < 3; ++i) { w[i].off = false; w[i].w = 0; }
    ok(configure(w, 3, false) == SUCCEEDED && layout_is(real_layout, 3),
       "turned on again, it is where and how it was");
    memcpy(w, real_layout, sizeof(w));
    w[0].off = true;
    w[1].w = w[2].w = 0;
    i = configure(w, 3, false);
    memcpy(w, real_layout, sizeof(w));
    w[0].off = true;
    w[1].x -= 900;
    w[2].x -= 900;
    ok(i == SUCCEEDED && layout_is(w, 3),
       "without the first, the others start at 0,0");

    sync_state();
    for (i = 0; i < 3; ++i) w[i].off = true;
    ok(configure(w, 3, false) == SUCCEEDED && layout_is(w, 3),
       "all can be off");
    ok(WAIT_FOR(wide.closed), "and their layer surfaces go");
    i = screen.w;
    sync_state();
    ok(i > 0 && screen.w == i, "windows keep a screen meanwhile");
    for (i = 0; i < 3; ++i) { w[i].off = false; w[i].w = 0; }
    ok(configure(w, 3, false) == SUCCEEDED && layout_is(real_layout, 3),
       "and all on again, as they were");
    follow(&win);
    unaware();
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
}

static void repaired(void)
{
    Want w[3];

    memcpy(w, real_layout, sizeof(w));
    w[2].off = true;
    ok(layout_is(w, 3), "the rest of the layout is remembered");
    w[2].off = false;
    w[0].w = w[1].w = w[2].w = 0;
    ok(configure(w, 3, false) == SUCCEEDED, "the monitor can be turned on");
    memcpy(w, real_layout, sizeof(w));
    w[2] = (Want){ "HEADLESS-1", false, 1280, 720, 4340, 0, NORMAL };
    ok(layout_is(w, 3), "as if it were new");
}

/*! Where a new window opens, which is on the main monitor: the first one, as
  the configuration says. */
static int opens_at(void)
{
    Win win = { 0 };
    struct xdg_surface *xs;
    struct xdg_toplevel *top;

    frame = (Box){ 0 };
    win.surface = watched = wl_compositor_create_surface(compositor);
    xs = xdg_wm_base_get_xdg_surface(wm, win.surface);
    xdg_surface_add_listener(xs, &xdg_listener, &win);
    top = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(top, &top_listener, &win);
    wl_surface_commit(win.surface);
    WAIT_FOR(win.configured);
    WAIT_FOR((sync_state(), frame.w > 0));
    xdg_toplevel_destroy(top);
    xdg_surface_destroy(xs);
    wl_surface_destroy(win.surface);
    watched = NULL;
    sync_state();
    note("a new window", frame);
    return frame.w ? frame.x + frame.w / 2 : -1;
}

static void hotplug(void)
{
    static const Want start[] = {
        { "DP-1", false, 1600, 900, 0, 0, NORMAL },
        { "DP-2", false, 1600, 900, 1600, 0, NORMAL },
        { "DP-3", false, 3440, 1440, 3200, 0, NORMAL },
    };
    static const Want ask[] = {
        { "DP-1", false, 1600, 900, 0, 0, LEFT },
        { "DP-2", false, 1600, 900, 4340, 0, RIGHT },
        { "DP-3", false, 3440, 1440, 900, 0, NORMAL },
    };
    static const Want layout[] = {
        { "DP-1", false, 900, 1600, 0, 0, LEFT },
        { "DP-2", false, 900, 1600, 4340, 0, RIGHT },
        { "DP-3", false, 3440, 1440, 900, 0, NORMAL },
    };
    const char *env = getenv("LUMEN_PID");
    pid_t pid = env ? atoi(env) : 0;
    Want w[3];
    int i;

    if (pid <= 0) {
        printf("Bail out! no LUMEN_PID\n");
        exit(2);
    }
    ok(layout_is(start, 3), "monitors start in their preferred modes");

    kill(pid, SIGRTMIN + 7);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);
    ok(configure(ask, 3, false) == FAILED, "a monitor refuses a layout");
    ok(layout_is(start, 3), "all go back to what they were");

    ok(configure(ask, 3, false) == SUCCEEDED && layout_is(layout, 3),
       "it takes the layout now");
    /* the modes wlr-randr offers are the monitor's own */
    for (i = 0; i < n_heads; ++i) {
        Mode *m = mode_of(heads[i].mode);
        if (!m || !m->w) break;
    }
    ok(i == 3, "each tells its mode");

    kill(pid, SIGRTMIN + 3);
    memcpy(w, layout, sizeof(w));
    w[1].x = 900;
    ok(layout_is(w, 2), "unplugging one closes the gap");
    kill(pid, SIGRTMIN + 4);
    ok(layout_is(layout, 3), "plugged in again, the layout comes back");

    /* the twins are told apart by their connector */
    kill(pid, SIGRTMIN + 1);
    memcpy(w, layout + 1, 2 * sizeof(Want));
    w[1].x = 0;
    w[0].x = 3440;
    ok(layout_is(w, 2), "a twin is unplugged");
    kill(pid, SIGRTMIN + 4);
    ok(layout_is(layout, 3), "and finds its place again");
    i = opens_at();
    ok(i >= 0 && i < 900, "it is the main monitor still, though it came last");

    kill(pid, SIGRTMIN + 3);
    ok(WAIT_FOR(n_heads == 2), "unplugged");
    kill(pid, SIGRTMIN + 5);
    memcpy(w, layout, sizeof(w));
    w[2].w = 1280;
    w[2].h = 720;
    w[1].x = 900 + 1280;
    ok(layout_is(w, 3), "a mode it lost falls back to one it has, "
       "with no gap beside it");
    kill(pid, SIGRTMIN + 3);
    WAIT_FOR(n_heads == 2);
    kill(pid, SIGRTMIN + 4);
    ok(layout_is(layout, 3), "without forgetting the layout");

    kill(pid, SIGRTMIN + 6);
    memcpy(w, layout, sizeof(w));
    w[0].w = 1000;
    w[0].h = 1500;
    w[1].x += 100;
    w[2].x += 100;
    ok(layout_is(w, 3), "an output that grows pushes the others");

    memcpy(w, layout, sizeof(w));
    w[0].off = w[1].off = true;
    w[2].w = 0;
    ok(configure(w, 3, false) == SUCCEEDED, "only one is left on");
    kill(pid, SIGRTMIN + 3);
    ok(WAIT_FOR(n_heads == 2 && n_outs == 2),
       "and is unplugged: the others come on");

    kill(pid, SIGRTMIN + 1);
    kill(pid, SIGRTMIN + 2);
    ok(WAIT_FOR(n_heads == 0 && n_outs == 0), "all are unplugged");
    kill(pid, SIGRTMIN + 4);
    ok(WAIT_FOR(n_heads == 1 && n_outs == 1 && outs[0].box.w), "one is back");

    kill(pid, SIGRTMIN + 8);
    memcpy(w, start, sizeof(w));
    w[1].w = 1280;
    w[1].h = 720;
    ok(layout_is(w, 2), "one that refuses its preferred mode takes another");

    kill(pid, SIGRTMIN + 4);
    ok(WAIT_FOR(n_heads == 3), "a third one");
    w[1].x = 0;
    w[1].y = 900;
    w[2].x = 1600;
    ok(configure(w, 3, false) == SUCCEEDED && layout_is(w, 3),
       "one goes below another");
    kill(pid, SIGRTMIN + 3);
    ok(layout_is(w, 2), "and stays there when the third is unplugged");

    kill(pid, SIGRTMIN + 9);
    kill(pid, SIGRTMIN + 4);
    w[2].off = true;
    ok(layout_is(w, 3), "one more than the graphics card drives stays off");
    kill(pid, SIGRTMIN + 1);
    w[1].y = 0;
    w[2].off = false;
    w[2].x = 1280;
    ok(layout_is(w + 1, 2), "until another is unplugged");
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "";
    int i;

    if (!(dpy = wl_display_connect(NULL))) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        return 2;
    }
    registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(dpy) < 0 || !compositor || !shm || !seat ||
        !wm || !layer_shell || !manager || !xdg_outputs || !pointers ||
        !state)
    {
        printf("Bail out! a global is missing\n");
        return 2;
    }
    for (i = 0; i < n_early; ++i) add_out(early[i]);
    xdg_wm_base_add_listener(wm, &wm_listener, NULL);
    zwlr_output_manager_v1_add_listener(manager, &manager_listener, NULL);
    lumen_state_v1_add_listener(state, &state_listener, NULL);
    wl_display_roundtrip(dpy);

    if (!strcmp(what, "setup"))
        setup();
    else if (!strcmp(what, "restored"))
        ok(layout_is(real_layout, 3), "the layout is remembered");
    else if (!strcmp(what, "defaults"))
        ok(layout_is(row, 3), "monitors start side by side");
    else if (!strcmp(what, "repaired"))
        repaired();
    else if (!strcmp(what, "hotplug"))
        hotplug();
    else {
        printf("Bail out! setup, restored, defaults, repaired or hotplug?\n");
        return 2;
    }
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
