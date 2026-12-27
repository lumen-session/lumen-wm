/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The screen lock (ext-session-lock): while it is locked nothing of the
   session shows on any output and no input reaches it, whatever the outputs,
   the session's clients and the lock's own client do. Prints TAP.

   Several clients take part, each on a connection of its own: the
   session's, a tool that types, clicks and watches every frame of every
   output, and the lockers. At the end, what a lock does to a captured
   pointer, and what monitors that come and go do to both. Everything the
   session draws is neither black nor BLUE, so any other colour in a frame
   of the locked screen is a leak. */

#define _GNU_SOURCE
#include <linux/input-event-codes.h>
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
#include <xkbcommon/xkbcommon.h>

#include "ext-session-lock-v1-client-protocol.h"
#include "lumen-state-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define RED    0xffc02020       /* the session's windows */
#define GREEN  0xff20c020       /* what it opens while locked */
#define YELLOW 0xffe0e000       /* its cursor */
#define BLUE   0xff2020c0       /* the lock */

#define MOD_ALT  (1 << 3)
#define MOD_LOGO (1 << 6)

#define MAX_OUTPUTS 4
#define MAX_CONNS 8

typedef struct {
    struct wl_display *dpy;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;
    struct xdg_wm_base *wm;
    struct xdg_activation_v1 *activation;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct ext_session_lock_manager_v1 *locks;
    struct zwlr_screencopy_manager_v1 *screencopy;
    struct zwlr_output_manager_v1 *monitors;
    struct zwp_virtual_keyboard_manager_v1 *vkbds;
    struct zwlr_virtual_pointer_manager_v1 *vptrs;
    struct lumen_state_v1 *state;
    struct zwp_relative_pointer_manager_v1 *relative;
    struct zwp_pointer_constraints_v1 *constraints;
    /* the ones that are on; HEADLESS-1 is the first */
    struct { struct wl_output *wl; uint32_t name; } outputs[MAX_OUTPUTS];

    /* what its keyboard and pointer heard */
    struct wl_surface *focus, *under;
    int presses, releases, buttons, unbuttons, motions, scrolls, relatives;
    uint32_t last_key, serial, enter_serial;
    int entered_keys;           /* held keys the last enter told of */
    bool no_keymap;             /* told of a keyboard without a keymap */
    struct wl_surface *cursor;  /* shown on enter; NULL: none */
} Conn;

typedef struct {
    Conn *c;
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    struct xdg_popup *popup;
    struct zwlr_layer_surface_v1 *layer;
    struct ext_session_lock_surface_v1 *lock;
    uint32_t color;
    int w, h;                   /* what it shows with */
    int configures;
    bool hold;                  /* a lock surface that is slow to draw */
    bool done;                  /* a popup told to go */
} Win;

typedef struct {
    Conn *c;
    struct ext_session_lock_v1 *lock;
    bool locked, finished;
    uint64_t when;              /* it was locked */
    Win win[MAX_OUTPUTS];
} Lock;

/* every frame of one output, as screencopy sees it */
typedef struct {
    int output;
    struct wl_output *wl;
    struct zwlr_screencopy_frame_v1 *frame;
    struct wl_buffer *buffer;
    uint32_t *data;
    int w, h, stride;
    uint32_t format;            /* the renderer's choice */
    int frames;
    int foreign;                /* pixels of the session in the last one */
    uint32_t center;
    uint64_t when;
    int leaks;                  /* frames with any, while SECURE */
} Watch;

static Conn *conns[MAX_CONNS];
static Conn *app, *tool;
static Watch watches[MAX_OUTPUTS];
static uint64_t secure;         /* frames since then must be clean */
static int pointer_x, pointer_y, layout_w, layout_h;
static struct zwp_virtual_keyboard_v1 *vkbd;
static struct zwlr_virtual_pointer_v1 *vptr;
static int tests, failed;

/* lumen_state_v1 */
static bool state_done;
static unsigned desktop, popups;
static int frame_x, frame_y, nth_window;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    fflush(stdout);
    if (!pass) failed = 1;
}

static uint64_t now_ns(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ull + t.tv_nsec;
}

static uint32_t now_ms(void)
{
    return now_ns() / 1000000;
}

static struct wl_buffer *buffer_new(Conn *c, int w, int h, int stride,
                                    uint32_t format, uint32_t **data)
{
    int fd = memfd_create("lock", 0);
    struct wl_shm_pool *pool;
    struct wl_buffer *b;

    if (fd < 0 || ftruncate(fd, stride * h) < 0) exit(2);
    *data = mmap(NULL, stride * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    pool = wl_shm_create_pool(c->shm, fd, stride * h);
    b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

/*! Shows a colour on a surface. */
static void paint(Conn *c, struct wl_surface *s, int w, int h, uint32_t color)
{
    uint32_t *data;
    struct wl_buffer *b = buffer_new(c, w, h, w * 4, WL_SHM_FORMAT_XRGB8888,
                                     &data);

    for (int i = 0; i < w * h; ++i) data[i] = color;
    munmap(data, w * h * 4);
    wl_surface_attach(s, b, 0, 0);
    wl_surface_damage(s, 0, 0, w, h);
    wl_surface_commit(s);
    wl_buffer_destroy(b);
}

/* input */

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd,
                      uint32_t size)
{
    close(fd);
    if (f == WL_KEYBOARD_KEYMAP_FORMAT_NO_KEYMAP) ((Conn*)d)->no_keymap = true;
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t serial,
                     struct wl_surface *s, struct wl_array *keys)
{
    Conn *c = d;
    c->focus = s;
    c->serial = serial;
    c->entered_keys = keys->size / sizeof(uint32_t);
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t serial,
                     struct wl_surface *s)
{
    ((Conn*)d)->focus = NULL;
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial,
                   uint32_t time, uint32_t key, uint32_t state)
{
    Conn *c = d;
    c->serial = serial;
    if (state) { ++c->presses; c->last_key = key; }
    else ++c->releases;
}
static void kb_modifiers(void *d, struct wl_keyboard *k, uint32_t serial,
                         uint32_t dep, uint32_t lat, uint32_t lock,
                         uint32_t group) {}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t e) {}
static const struct wl_keyboard_listener kb_listener = {
    kb_keymap, kb_enter, kb_leave, kb_key, kb_modifiers, kb_repeat
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
    Conn *c = d;
    c->under = s;
    wl_pointer_set_cursor(p, serial, c->cursor, 0, 0);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *s)
{
    ((Conn*)d)->under = NULL;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t,
                       wl_fixed_t x, wl_fixed_t y)
{
    ++((Conn*)d)->motions;
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial,
                       uint32_t t, uint32_t b, uint32_t state)
{
    Conn *c = d;
    c->serial = serial;
    if (state) ++c->buttons;
    else ++c->unbuttons;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a,
                     wl_fixed_t v)
{
    ++((Conn*)d)->scrolls;
}
static const struct wl_pointer_listener ptr_listener = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
    .button = ptr_button, .axis = ptr_axis
};

static void rel_motion(void *d, struct zwp_relative_pointer_v1 *r,
                       uint32_t hi, uint32_t lo, wl_fixed_t dx, wl_fixed_t dy,
                       wl_fixed_t rdx, wl_fixed_t rdy)
{
    ++((Conn*)d)->relatives;
}
static const struct zwp_relative_pointer_v1_listener rel_listener = {
    rel_motion
};

/* what Lumen says of its windows */

static void st_screen(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                      int32_t w, int32_t h)
{
    layout_w = w;
    layout_h = h;
    nth_window = 0;
}
static void st_workarea(void *d, struct lumen_state_v1 *s, int32_t x,
                        int32_t y, int32_t w, int32_t h) {}
static void st_desktops(void *d, struct lumen_state_v1 *s, uint32_t count,
                        uint32_t current)
{
    desktop = current;
}
static void st_focus(void *d, struct lumen_state_v1 *s, uint32_t nothing) {}
static void st_popups(void *d, struct lumen_state_v1 *s, uint32_t count)
{
    popups = count;
}
static void st_window(void *d, struct lumen_state_v1 *s,
                      struct wl_surface *w, uint32_t states, int32_t desk,
                      int32_t stack, const char *title) {}
static void st_frame(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                     int32_t w, int32_t h)
{
    /* the first window is the only one asked about */
    if (nth_window++) return;
    frame_x = x;
    frame_y = y;
}
static void st_client(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                      int32_t w, int32_t h) {}
static void st_done(void *d, struct lumen_state_v1 *s) { state_done = true; }
static const struct lumen_state_v1_listener state_listener = {
    st_screen, st_workarea, st_desktops, st_focus, st_popups, st_window,
    st_frame, st_client, st_done
};

/* connections */

static void ping(void *d, struct xdg_wm_base *b, uint32_t serial)
{
    xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wm_listener = { ping };

typedef struct { Conn *c; uint32_t name; } NewOutput;

static void out_name(void *d, struct wl_output *o, const char *s)
{
    NewOutput *new = d;
    int n;

    if (sscanf(s, "HEADLESS-%d", &n) != 1 || n > MAX_OUTPUTS) exit(2);
    new->c->outputs[n - 1].wl = o;
    new->c->outputs[n - 1].name = new->name;
}
static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y,
                         int32_t w, int32_t h, int32_t subpixel,
                         const char *make, const char *model, int32_t t) {}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w,
                     int32_t h, int32_t refresh) {}
static void out_done(void *d, struct wl_output *o) {}
static void out_scale(void *d, struct wl_output *o, int32_t s) {}
static void out_text(void *d, struct wl_output *o, const char *s) {}
static const struct wl_output_listener out_listener = {
    out_geometry, out_mode, out_done, out_scale, out_name, out_text
};

static void global(void *d, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    Conn *c = d;

#define BIND(field, iface, v) \
    if (!strcmp(i, iface.name)) c->field = wl_registry_bind(r, name, &iface, v)
    BIND(compositor, wl_compositor_interface, 4);
    BIND(shm, wl_shm_interface, 1);
    BIND(seat, wl_seat_interface, 4);
    BIND(wm, xdg_wm_base_interface, 2);
    BIND(activation, xdg_activation_v1_interface, 1);
    BIND(layer_shell, zwlr_layer_shell_v1_interface, 1);
    BIND(locks, ext_session_lock_manager_v1_interface, 1);
    BIND(screencopy, zwlr_screencopy_manager_v1_interface, 2);
    BIND(monitors, zwlr_output_manager_v1_interface, 1);
    BIND(relative, zwp_relative_pointer_manager_v1_interface, 1);
    BIND(constraints, zwp_pointer_constraints_v1_interface, 1);
    BIND(vkbds, zwp_virtual_keyboard_manager_v1_interface, 1);
    BIND(vptrs, zwlr_virtual_pointer_manager_v1_interface, 1);
    BIND(state, lumen_state_v1_interface, 1);
#undef BIND
    if (!strcmp(i, wl_output_interface.name)) {
        NewOutput *new = malloc(sizeof(*new));

        *new = (NewOutput){ c, name };
        wl_output_add_listener(
            wl_registry_bind(r, name, &wl_output_interface, 4),
            &out_listener, new);
    }
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name)
{
    Conn *c = d;

    for (int o = 0; o < MAX_OUTPUTS; ++o)
        if (c->outputs[o].wl && c->outputs[o].name == name) {
            wl_output_destroy(c->outputs[o].wl);
            c->outputs[o].wl = NULL;
        }
}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static const struct zwlr_output_manager_v1_listener monitors_listener;

static Conn *conn_new(void)
{
    Conn *c = calloc(1, sizeof(*c));

    if (!(c->dpy = wl_display_connect(NULL))) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        exit(2);
    }
    wl_registry_add_listener(wl_display_get_registry(c->dpy),
                             &registry_listener, c);
    wl_display_roundtrip(c->dpy);
    /* the first is the tool */
    if (!tool && c->monitors)
        zwlr_output_manager_v1_add_listener(c->monitors, &monitors_listener,
                                            NULL);
    /* the outputs' names */
    wl_display_roundtrip(c->dpy);
    if (!c->compositor || !c->shm || !c->seat || !c->wm || !c->layer_shell ||
        !c->locks || !c->screencopy || !c->monitors || !c->vkbds ||
        !c->vptrs || !c->state ||
        !c->activation || !c->relative || !c->constraints)
    {
        printf("Bail out! a global is missing%s\n",
               c->locks ? "" : ": ext_session_lock_manager_v1");
        exit(2);
    }
    xdg_wm_base_add_listener(c->wm, &wm_listener, NULL);
    lumen_state_v1_add_listener(c->state, &state_listener, NULL);
    for (int i = 0; i < MAX_CONNS; ++i)
        if (!conns[i]) {
            conns[i] = c;
            break;
        }
    return c;
}

/*! Listens to the seat; after the tool made its keyboard. */
static void conn_listen(Conn *c)
{
    c->keyboard = wl_seat_get_keyboard(c->seat);
    wl_keyboard_add_listener(c->keyboard, &kb_listener, c);
    c->pointer = wl_seat_get_pointer(c->seat);
    wl_pointer_add_listener(c->pointer, &ptr_listener, c);
    zwp_relative_pointer_v1_add_listener(
        zwp_relative_pointer_manager_v1_get_relative_pointer(c->relative,
                                                             c->pointer),
        &rel_listener, c);
    wl_display_roundtrip(c->dpy);
}

/*! Goes away without a word, as one that is killed. */
static void conn_die(Conn *c)
{
    for (int i = 0; i < MAX_CONNS; ++i)
        if (conns[i] == c) conns[i] = NULL;
    wl_display_disconnect(c->dpy);
    free(c);
}

/*! Takes what came for any of them, waiting a little for it. */
static void pump(void)
{
    struct pollfd p[MAX_CONNS];
    int n = 0;

    for (int i = 0; i < MAX_CONNS; ++i) {
        if (!conns[i]) continue;
        wl_display_dispatch_pending(conns[i]->dpy);
        wl_display_flush(conns[i]->dpy);
        p[n].fd = wl_display_get_fd(conns[i]->dpy);
        p[n++].events = POLLIN;
    }
    if (poll(p, n, 20) <= 0) return;
    n = 0;
    for (int i = 0; i < MAX_CONNS; ++i) {
        if (!conns[i]) continue;
        if (p[n++].revents && wl_display_dispatch(conns[i]->dpy) < 0) {
            printf("Bail out! client %d lost the compositor: error %d\n", i,
                   wl_display_get_error(conns[i]->dpy));
            exit(2);
        }
    }
}

/*! Runs the events until COND, a few seconds at most. */
#define WAIT(cond) ({                                       \
    uint64_t end_ = now_ns() + 3000000000ull;               \
    while (!(cond) && now_ns() < end_) pump();              \
    (cond); })

/*! Everything asked so far is done, and everyone heard about it. */
static void settle(void)
{
    /* what one does makes Lumen tell the others, some of it from an idle
       callback */
    for (int n = 0; n < 3; ++n)
        for (int i = 0; i < MAX_CONNS; ++i)
            if (conns[i]) wl_display_roundtrip(conns[i]->dpy);
}

static void refresh(void)
{
    state_done = false;
    lumen_state_v1_refresh(app->state);
    WAIT(state_done);
}

/* watching */

static void watch_next(Watch *w);

/*! A pixel of the last frame as 0xrrggbb, whatever the format is: OpenGL may
  give red first, and three bytes for each. */
static uint32_t pixel(const Watch *w, int x, int y)
{
    const uint8_t *row = (const uint8_t*)w->data + y * w->stride, *p;

    switch (w->format) {
    case WL_SHM_FORMAT_ARGB8888:
    case WL_SHM_FORMAT_XRGB8888:
        p = row + x * 4;
        return p[2] << 16 | p[1] << 8 | p[0];
    case WL_SHM_FORMAT_ABGR8888:
    case WL_SHM_FORMAT_XBGR8888:
        p = row + x * 4;
        return p[0] << 16 | p[1] << 8 | p[2];
    case WL_SHM_FORMAT_RGB888:
        p = row + x * 3;
        return p[2] << 16 | p[1] << 8 | p[0];
    case WL_SHM_FORMAT_BGR888:
        p = row + x * 3;
        return p[0] << 16 | p[1] << 8 | p[2];
    }
    printf("Bail out! screenshots in the format %#x\n", w->format);
    exit(2);
}

static void frame_buffer(void *d, struct zwlr_screencopy_frame_v1 *f,
                         uint32_t format, uint32_t width, uint32_t height,
                         uint32_t stride)
{
    Watch *w = d;

    if (w->buffer && (w->w != (int)width || w->h != (int)height ||
                      w->stride != (int)stride || w->format != format)) {
        wl_buffer_destroy(w->buffer);
        munmap(w->data, w->stride * w->h);
        w->buffer = NULL;
    }
    if (!w->buffer) {
        w->w = width;
        w->h = height;
        w->stride = stride;
        w->format = format;
        w->buffer = buffer_new(tool, width, height, stride, format, &w->data);
    }
    /* the next frame that differs from the last one seen */
    zwlr_screencopy_frame_v1_copy_with_damage(f, w->buffer);
}
static void frame_flags(void *d, struct zwlr_screencopy_frame_v1 *f,
                        uint32_t flags) {}
static void frame_damage(void *d, struct zwlr_screencopy_frame_v1 *f,
                         uint32_t x, uint32_t y, uint32_t w, uint32_t h) {}
static void frame_ready(void *d, struct zwlr_screencopy_frame_v1 *f,
                        uint32_t hi, uint32_t lo, uint32_t nsec)
{
    Watch *w = d;

    int at_x = 0, at_y = 0;     /* the last of them */
    int left = 0;               /* the monitors are in a row */
    uint32_t what = 0;

    for (int o = 0; o < w->output; ++o)
        if (tool->outputs[o].wl) left += watches[o].w;

    w->foreign = 0;
    for (int y = 0; y < w->h; ++y) {
        for (int x = 0; x < w->w; ++x) {
            uint32_t p = pixel(w, x, y);
            if (!p || p == (BLUE & 0xffffff)) continue;
            /* the compositor's own cursor may show; the session's not */
            if (p != (YELLOW & 0xffffff) &&
                abs(left + x - pointer_x) < 32 && abs(y - pointer_y) < 32)
                continue;
            ++w->foreign;
            at_x = x, at_y = y, what = p;
        }
    }
    w->center = pixel(w, w->w / 2, w->h / 2) | 0xff000000;
    w->when = (((uint64_t)hi << 32) | lo) * 1000000000ull + nsec;
    ++w->frames;
    if (secure && w->when >= secure && w->foreign) {
        if (!w->leaks++)
            printf("# %d pixels of the session on output %d, one %06x at "
                   "%d,%d with the pointer at %d,%d\n", w->foreign, w->output, what,
                   at_x, at_y, pointer_x, pointer_y);
    }
    watch_next(w);
}
static void frame_failed(void *d, struct zwlr_screencopy_frame_v1 *f)
{
    Watch *w = d;

    zwlr_screencopy_frame_v1_destroy(w->frame);
    w->frame = NULL;
}
static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
    frame_buffer, frame_flags, frame_ready, frame_failed, frame_damage
};

static void watch_next(Watch *w)
{
    if (w->frame) zwlr_screencopy_frame_v1_destroy(w->frame);
    w->frame = NULL;
    /* it went off */
    if (!tool->outputs[w->output].wl) return;
    w->frame = zwlr_screencopy_manager_v1_capture_output(tool->screencopy, 0,
        tool->outputs[w->output].wl);
    zwlr_screencopy_frame_v1_add_listener(w->frame, &frame_listener, w);
}

/*! Watches the outputs there are now, from the start. */
static void watch_all(void)
{
    settle();
    for (int i = 0; i < MAX_OUTPUTS; ++i) {
        watches[i].output = i;
        if (watches[i].frame)
            zwlr_screencopy_frame_v1_destroy(watches[i].frame);
        watches[i].frame = NULL;
        watches[i].frames = 0;
        if (tool->outputs[i].wl) watch_next(&watches[i]);
    }
    for (int i = 0; i < MAX_OUTPUTS; ++i)
        if (watches[i].frame) WAIT(watches[i].frames > 0 || !watches[i].frame);
}

static bool clean(void)
{
    bool all = true;

    for (int i = 0; i < MAX_OUTPUTS; ++i)
        if (watches[i].leaks || (watches[i].frame && watches[i].foreign))
            all = false;
    return all;
}

static bool shows(int output, uint32_t color)
{
    return WAIT(watches[output].center == color);
}

/* the monitors, as wlr-randr sets them; HEADLESS-1 is the first */

static struct { struct zwlr_output_head_v1 *head; bool on; }
    monitors[MAX_OUTPUTS];
static uint32_t monitors_serial;
static int answer;              /* 1: it was done, -1: it was not */

static void head_name(void *d, struct zwlr_output_head_v1 *h, const char *s)
{
    int n;

    if (sscanf(s, "HEADLESS-%d", &n) != 1 || n > MAX_OUTPUTS) exit(2);
    monitors[n - 1].head = h;
}
static void head_enabled(void *d, struct zwlr_output_head_v1 *h, int32_t on)
{
    for (int i = 0; i < MAX_OUTPUTS; ++i)
        if (monitors[i].head == h) monitors[i].on = on;
}
static void head_finished(void *d, struct zwlr_output_head_v1 *h)
{
    for (int i = 0; i < MAX_OUTPUTS; ++i)
        if (monitors[i].head == h) monitors[i].head = NULL;
}
static void head_text(void *d, struct zwlr_output_head_v1 *h, const char *s) {}
static void head_two(void *d, struct zwlr_output_head_v1 *h, int32_t x,
                     int32_t y) {}
static void head_mode(void *d, struct zwlr_output_head_v1 *h,
                      struct zwlr_output_mode_v1 *m) {}
static void head_transform(void *d, struct zwlr_output_head_v1 *h, int32_t t)
{
}
static void head_scale(void *d, struct zwlr_output_head_v1 *h, wl_fixed_t s)
{
}
static const struct zwlr_output_head_v1_listener head_listener = {
    .name = head_name, .description = head_text, .physical_size = head_two,
    .mode = head_mode, .enabled = head_enabled, .current_mode = head_mode,
    .position = head_two, .transform = head_transform, .scale = head_scale,
    .finished = head_finished
};

static void monitors_head(void *d, struct zwlr_output_manager_v1 *m,
                          struct zwlr_output_head_v1 *h)
{
    zwlr_output_head_v1_add_listener(h, &head_listener, NULL);
}
static void monitors_done(void *d, struct zwlr_output_manager_v1 *m,
                          uint32_t serial)
{
    monitors_serial = serial;
}
static void monitors_finished(void *d, struct zwlr_output_manager_v1 *m) {}
static const struct zwlr_output_manager_v1_listener monitors_listener = {
    monitors_head, monitors_done, monitors_finished
};

static void config_done(void *d, struct zwlr_output_configuration_v1 *c)
{
    answer = 1;
}
static void config_not_done(void *d, struct zwlr_output_configuration_v1 *c)
{
    answer = -1;
}
static const struct zwlr_output_configuration_v1_listener config_listener = {
    config_done, config_not_done, config_not_done
};

static struct zwlr_output_configuration_v1 *ask_monitor(int n, int w, int h,
                                                        int transform)
{
    struct zwlr_output_configuration_v1 *c;

    c = zwlr_output_manager_v1_create_configuration(tool->monitors,
                                                    monitors_serial);
    zwlr_output_configuration_v1_add_listener(c, &config_listener, NULL);
    for (int i = 0; i < MAX_OUTPUTS; ++i) {
        struct zwlr_output_head_v1 *head = monitors[i].head;
        struct zwlr_output_configuration_head_v1 *ch;

        if (!head) continue;
        if (i == n - 1 ? !w : !monitors[i].on) {
            zwlr_output_configuration_v1_disable_head(c, head);
            continue;
        }
        ch = zwlr_output_configuration_v1_enable_head(c, head);
        if (i != n - 1) continue;
        zwlr_output_configuration_head_v1_set_custom_mode(ch, w, h, 0);
        zwlr_output_configuration_head_v1_set_transform(ch, transform);
    }
    answer = 0;
    zwlr_output_configuration_v1_apply(c);
    return c;
}

/*! Sets the Nth monitor to W by H, turned by TRANSFORM, or off for a W of 0.
  The others stay as they are. */
static void set_monitor(int n, int w, int h, int transform)
{
    struct zwlr_output_configuration_v1 *c;

    settle();
    c = ask_monitor(n, w, h, transform);
    if (!WAIT(answer) || answer < 0 || !monitors[n - 1].head) {
        printf("Bail out! monitor %d could not be set\n", n);
        exit(2);
    }
    zwlr_output_configuration_v1_destroy(c);
    settle();
}

/* typing and clicking */

static void keyboard_new(void)
{
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *map = xkb_keymap_new_from_names(ctx, NULL, 0);
    char *text = xkb_keymap_get_as_string(map, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t size = strlen(text) + 1;
    int fd = memfd_create("keymap", 0);

    if (write(fd, text, size) != (ssize_t)size) exit(2);
    vkbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
        tool->vkbds, tool->seat);
    zwp_virtual_keyboard_v1_keymap(vkbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                                   fd, size);
    wl_display_roundtrip(tool->dpy);
    close(fd);
    free(text);
    xkb_keymap_unref(map);
    xkb_context_unref(ctx);
}

static void key(uint32_t k, bool press)
{
    zwp_virtual_keyboard_v1_key(vkbd, now_ms(), k, press);
    settle();
}

static void type(uint32_t mods, uint32_t k)
{
    zwp_virtual_keyboard_v1_modifiers(vkbd, mods, 0, 0, 0);
    key(k, true);
    key(k, false);
    zwp_virtual_keyboard_v1_modifiers(vkbd, 0, 0, 0, 0);
    settle();
}

static void move_to(int x, int y)
{
    refresh();
    pointer_x = x;
    pointer_y = y;
    zwlr_virtual_pointer_v1_motion_absolute(vptr, now_ms(), x, y, layout_w,
                                            layout_h);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

static void move_by(int dx, int dy)
{
    pointer_x += dx;
    pointer_y += dy;
    zwlr_virtual_pointer_v1_motion(vptr, now_ms(), wl_fixed_from_int(dx),
                                   wl_fixed_from_int(dy));
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

static void button(uint32_t b, bool press)
{
    zwlr_virtual_pointer_v1_button(vptr, now_ms(), b, press);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

static void scroll(void)
{
    zwlr_virtual_pointer_v1_axis_discrete(vptr, now_ms(),
                                          WL_POINTER_AXIS_VERTICAL_SCROLL,
                                          wl_fixed_from_int(10), 1);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

/*! What a client heard of input so far, to compare. */
static int heard(const Conn *c)
{
    return c->presses + c->releases + c->buttons + c->unbuttons +
        c->motions + c->scrolls;
}

/* windows */

static void xdg_configure(void *d, struct xdg_surface *x, uint32_t serial)
{
    Win *w = d;

    xdg_surface_ack_configure(x, serial);
    if (!w->configures++) paint(w->c, w->surface, w->w, w->h, w->color);
}
static const struct xdg_surface_listener xdg_listener = { xdg_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w,
                          int32_t h, struct wl_array *states) {}
static void top_close(void *d, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener top_listener = {
    top_configure, top_close
};
static void popup_configure(void *d, struct xdg_popup *p, int32_t x,
                            int32_t y, int32_t w, int32_t h) {}
static void popup_done(void *d, struct xdg_popup *p)
{
    ((Win*)d)->done = true;
}
static const struct xdg_popup_listener popup_listener = {
    popup_configure, popup_done
};
static void layer_configure(void *d, struct zwlr_layer_surface_v1 *l,
                            uint32_t serial, uint32_t width, uint32_t height)
{
    Win *w = d;

    zwlr_layer_surface_v1_ack_configure(l, serial);
    if (!w->configures++) paint(w->c, w->surface, w->w, w->h, w->color);
}
static void layer_closed(void *d, struct zwlr_layer_surface_v1 *l) {}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
    layer_configure, layer_closed
};

static void win_init(Win *w, Conn *c, int width, int height, uint32_t color)
{
    memset(w, 0, sizeof(*w));
    w->c = c;
    w->w = width;
    w->h = height;
    w->color = color;
    w->surface = wl_compositor_create_surface(c->compositor);
}

static void window(Win *w, Conn *c, uint32_t color)
{
    win_init(w, c, 400, 300, color);
    w->xdg = xdg_wm_base_get_xdg_surface(c->wm, w->surface);
    xdg_surface_add_listener(w->xdg, &xdg_listener, w);
    w->top = xdg_surface_get_toplevel(w->xdg);
    xdg_toplevel_add_listener(w->top, &top_listener, w);
    wl_surface_commit(w->surface);
    WAIT(w->configures);
    settle();
}

/*! A popup that takes the keyboard and the pointer, as menus do. */
static void popup(Win *w, Win *parent)
{
    struct xdg_positioner *p = xdg_wm_base_create_positioner(parent->c->wm);

    win_init(w, parent->c, 100, 100, GREEN);
    xdg_positioner_set_size(p, 100, 100);
    xdg_positioner_set_anchor_rect(p, 10, 10, 1, 1);
    w->xdg = xdg_wm_base_get_xdg_surface(w->c->wm, w->surface);
    xdg_surface_add_listener(w->xdg, &xdg_listener, w);
    w->popup = xdg_surface_get_popup(w->xdg, parent->xdg, p);
    xdg_popup_add_listener(w->popup, &popup_listener, w);
    xdg_popup_grab(w->popup, w->c->seat, w->c->serial);
    xdg_positioner_destroy(p);
    wl_surface_commit(w->surface);
    WAIT(w->configures);
    settle();
}

static void layer(Win *w, Conn *c)
{
    win_init(w, c, 500, 400, GREEN);
    w->layer = zwlr_layer_shell_v1_get_layer_surface(c->layer_shell,
        w->surface, c->outputs[0].wl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        "lock");
    zwlr_layer_surface_v1_add_listener(w->layer, &layer_listener, w);
    zwlr_layer_surface_v1_set_size(w->layer, w->w, w->h);
    zwlr_layer_surface_v1_set_keyboard_interactivity(w->layer, 1);
    wl_surface_commit(w->surface);
    WAIT(w->configures);
    settle();
}

static void win_free(Win *w)
{
    if (w->popup) xdg_popup_destroy(w->popup);
    if (w->top) xdg_toplevel_destroy(w->top);
    if (w->xdg) xdg_surface_destroy(w->xdg);
    if (w->layer) zwlr_layer_surface_v1_destroy(w->layer);
    if (w->lock) ext_session_lock_surface_v1_destroy(w->lock);
    wl_surface_destroy(w->surface);
    memset(w, 0, sizeof(*w));
    settle();
}

static void token_done(void *d, struct xdg_activation_token_v1 *t,
                       const char *token)
{
    Win *w = d;

    xdg_activation_v1_activate(w->c->activation, token, w->surface);
    w->done = true;
}
static const struct xdg_activation_token_v1_listener token_listener = {
    token_done
};

static void activate(Win *w)
{
    struct xdg_activation_token_v1 *t =
        xdg_activation_v1_get_activation_token(w->c->activation);

    w->done = false;
    xdg_activation_token_v1_add_listener(t, &token_listener, w);
    xdg_activation_token_v1_commit(t);
    WAIT(w->done);
    xdg_activation_token_v1_destroy(t);
    settle();
}

/* locking */

static void lock_configure(void *d, struct ext_session_lock_surface_v1 *s,
                           uint32_t serial, uint32_t width, uint32_t height)
{
    Win *w = d;

    w->w = width;
    w->h = height;
    ++w->configures;
    ext_session_lock_surface_v1_ack_configure(s, serial);
    if (!w->hold) paint(w->c, w->surface, width, height, BLUE);
}
static const struct ext_session_lock_surface_v1_listener surface_listener = {
    lock_configure
};

static void lock_locked(void *d, struct ext_session_lock_v1 *l)
{
    Lock *lock = d;

    lock->locked = true;
    lock->when = now_ns();
    if (!secure) secure = lock->when;
}
static void lock_finished(void *d, struct ext_session_lock_v1 *l)
{
    ((Lock*)d)->finished = true;
}
static const struct ext_session_lock_v1_listener lock_listener = {
    lock_locked, lock_finished
};

static void lock_start(Lock *l, Conn *c)
{
    memset(l, 0, sizeof(*l));
    l->c = c;
    l->lock = ext_session_lock_manager_v1_lock(c->locks);
    ext_session_lock_v1_add_listener(l->lock, &lock_listener, l);
}

static bool lock_surface(Lock *l, int output, bool hold)
{
    Win *w = &l->win[output];

    win_init(w, l->c, 0, 0, BLUE);
    w->hold = hold;
    w->lock = ext_session_lock_v1_get_lock_surface(l->lock, w->surface,
        l->c->outputs[output].wl);
    ext_session_lock_surface_v1_add_listener(w->lock, &surface_listener, w);
    return WAIT(w->configures);
}

static void lock_end(Lock *l)
{
    ext_session_lock_v1_unlock_and_destroy(l->lock);
    secure = 0;
    settle();
    for (int i = 0; i < MAX_OUTPUTS; ++i)
        if (l->win[i].surface) win_free(&l->win[i]);
}

/* capturing the pointer, as games do */

typedef struct {
    struct zwp_locked_pointer_v1 *lock;
    struct zwp_confined_pointer_v1 *confine;
    int on, off;                /* how often it began and ended */
} Hold;

static void hold_on(void *d, struct zwp_locked_pointer_v1 *l)
{
    ++((Hold*)d)->on;
}
static void hold_off(void *d, struct zwp_locked_pointer_v1 *l)
{
    ++((Hold*)d)->off;
}
static const struct zwp_locked_pointer_v1_listener hold_listener = {
    hold_on, hold_off
};
static void confine_on(void *d, struct zwp_confined_pointer_v1 *c)
{
    ++((Hold*)d)->on;
}
static void confine_off(void *d, struct zwp_confined_pointer_v1 *c)
{
    ++((Hold*)d)->off;
}
static const struct zwp_confined_pointer_v1_listener confine_listener = {
    confine_on, confine_off
};

static void hold(Hold *h, Win *w, bool confine, uint32_t lifetime)
{
    memset(h, 0, sizeof(*h));
    if (confine) {
        h->confine = zwp_pointer_constraints_v1_confine_pointer(
            w->c->constraints, w->surface, w->c->pointer, NULL, lifetime);
        zwp_confined_pointer_v1_add_listener(h->confine, &confine_listener,
                                             h);
    } else {
        h->lock = zwp_pointer_constraints_v1_lock_pointer(w->c->constraints,
            w->surface, w->c->pointer, NULL, lifetime);
        zwp_locked_pointer_v1_add_listener(h->lock, &hold_listener, h);
    }
    settle();
}

static void hold_free(Hold *h)
{
    if (h->lock) zwp_locked_pointer_v1_destroy(h->lock);
    if (h->confine) zwp_confined_pointer_v1_destroy(h->confine);
    settle();
}

static bool held(const Hold *h)
{
    return h->on == h->off + 1;
}

/*! Puts a window at X, 100, with the focus and the pointer. */
static void bring(Win *w, int x)
{
    lumen_state_v1_move_resize(w->c->state, w->surface, x, 100, 400, 300);
    lumen_state_v1_activate(w->c->state, w->surface);
    settle();
    move_to(x + 200, 250);
    WAIT(w->c->focus == w->surface && w->c->under == w->surface);
}

/*! The screen is locked while a window holds the pointer. */
static void test_lock_capture(Win *w, Conn *locker)
{
    Lock l;
    Hold h;
    int was;

    bring(w, 100);
    hold(&h, w, false, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    was = app->relatives;
    move_by(5, 5);
    ok(held(&h) && app->relatives == was + 1, "a window captures the pointer");
    lock_start(&l, locker);
    WAIT(l.locked);
    ok(h.on == 1 && h.off == 1, "locking the screen ends that");
    was = app->relatives + locker->relatives;
    move_by(7, 0);
    lock_surface(&l, 0, false);
    settle();
    move_by(-4, 0);
    move_by(-3, 0);
    ok(locker->under == l.win[0].surface && h.on == 1 &&
       app->relatives + locker->relatives == was,
       "the pointer moves, and nobody hears relative motion");
    lock_end(&l);
    ok(WAIT(h.on == 2) && held(&h), "unlocking brings the capture back");
    was = app->relatives;
    move_by(1, 0);
    ok(app->relatives == was + 1, "with its relative motion");
    hold_free(&h);

    hold(&h, w, false, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT);
    was = h.on;
    lock_start(&l, locker);
    WAIT(l.locked);
    ok(was == 1 && h.off == 1, "it ends one that is for once");
    hold_free(&h);
    hold(&h, w, true, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    move_by(1, 0);
    ok(!h.on, "one asked for while locked waits");
    lock_end(&l);
    ok(WAIT(h.on == 1) && held(&h), "until the screen is unlocked");
    hold_free(&h);
}

/*! The monitor of the window that holds the pointer goes off. */
static void test_capture_output(Win *w, bool confine)
{
    Hold h;
    int was;

    bring(w, 1280 + 100);
    hold(&h, w, confine, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    was = h.on;
    set_monitor(3, 0, 0, 0);
    refresh();
    ok(was == 1 && layout_w == 1280 && frame_x >= 0 && frame_x < 1280 &&
       held(&h) == (app->under == w->surface),
       confine ? "a confining window loses its monitor" :
       "a capturing window loses its monitor");
    move_to(frame_x + 200, frame_y + 200);
    was = app->relatives;
    move_by(1, 1);
    ok(held(&h) && app->under == w->surface && app->relatives == was + 1,
       "and captures the pointer where it went");
    set_monitor(1, 0, 0, 0);
    set_monitor(1, 1280, 720, 0);
    refresh();
    move_to(frame_x + 200, frame_y + 200);
    ok(held(&h) && app->under == w->surface,
       "also after every monitor was off");
    set_monitor(3, 1024, 768, 0);
    hold_free(&h);
}

/*! Another monitor takes the place of the one a captured pointer is on. */
static void test_capture_moved(Win *w)
{
    Hold h;

    bring(w, 100);
    hold(&h, w, false, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT);
    set_monitor(1, 0, 0, 0);
    refresh();
    ok(layout_w == 1024 && h.on == 1 && !h.off && app->under == w->surface,
       "a capture goes on when another monitor takes its place");
    set_monitor(1, 1280, 720, 0);
    hold_free(&h);
}

/*! All of it: monitors that go and come while the screen is locked over a
  window that holds the pointer. */
static void test_all(Win *w, Conn *locker)
{
    Lock l;
    Hold h;
    int was;

    bring(w, 1280 + 100);
    hold(&h, w, false, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    was = h.on;
    watch_all();
    lock_start(&l, locker);
    WAIT(l.locked);
    ok(was == 1 && h.off == 1, "the screen is locked over a capture");
    lock_surface(&l, 2, false);
    lock_surface(&l, 0, false);
    set_monitor(1, 0, 0, 0);
    move_to(100, 100);
    ok(locker->under == l.win[2].surface && locker->focus == locker->under,
       "a lock surface moves to where one was whose monitor is off");
    set_monitor(3, 0, 0, 0);
    was = locker->presses;
    type(0, KEY_A);
    ok(locker->presses == was + 1,
       "the lock hears the keys with every monitor off");
    set_monitor(3, 1024, 768, WL_OUTPUT_TRANSFORM_270);
    set_monitor(1, 1280, 720, 0);
    watch_all();
    ok(WAIT(l.win[2].w == 768) && l.win[2].h == 1024 && l.win[0].w == 1280 &&
       shows(0, BLUE) && shows(2, BLUE),
       "and shows on all of them when they are on again");
    move_to(1280 + 100, 100);
    ok(locker->under == l.win[2].surface, "each at its own place");
    lumen_state_v1_remove_output(app->state, app->outputs[2].wl);
    WAIT(!app->outputs[2].wl && !tool->outputs[2].wl);
    settle();
    move_to(100, 100);
    ok(clean() && locker->under == l.win[0].surface && h.on == 1,
       "nothing of the session showed or got the pointer");
    lock_end(&l);
    refresh();
    move_to(frame_x + 200, frame_y + 200);
    ok(WAIT(held(&h)) && app->under == w->surface,
       "the window captures the pointer again on the monitor left");
    hold_free(&h);
}

/*! A client dies while Lumen, that has not heard of it yet, does something
  to its windows: first a monitor changes, then the screen is locked in the
  middle of moving one. */
static void test_dead(Conn *locker)
{
    const char *env = getenv("LUMEN_PID");
    pid_t pid = env ? atoi(env) : 0;

    if (pid <= 0) return;
    for (int locks = 0; locks < 2; ++locks) {
        struct zwlr_output_configuration_v1 *config = NULL;
        Conn *dead = conn_new();
        Win w[3];
        Lock l;

        conn_listen(dead);
        for (int i = 0; i < 3; ++i) window(&w[i], dead, RED);
        if (locks) {
            lumen_state_v1_keyboard_move(dead->state, w[2].surface);
            settle();
            type(0, KEY_RIGHT);
        }
        settle();
        /* it finds both at once, the request first */
        kill(pid, SIGSTOP);
        if (locks) {
            lock_start(&l, locker);
            wl_display_flush(locker->dpy);
        } else {
            config = ask_monitor(1, 500, 400, 0);
            wl_display_flush(tool->dpy);
        }
        conn_die(dead);
        kill(pid, SIGCONT);
        if (locks) {
            ok(WAIT(l.locked), "the screen is locked as a moved window dies");
            lock_end(&l);
        } else {
            ok(WAIT(answer) && answer > 0, "a monitor changes as windows die");
            zwlr_output_configuration_v1_destroy(config);
            set_monitor(1, 1280, 720, 0);
        }
    }
}

int main(void)
{
    Conn *one, *two, *three;
    Lock a, b, c;
    Win w, other, bar, menu;
    int was, was_locker, x, y;
    unsigned shown;             /* popups while no menu is open */

    tool = conn_new();
    keyboard_new();
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(
        tool->vptrs, tool->seat);
    app = conn_new();
    conn_listen(app);
    app->cursor = wl_compositor_create_surface(app->compositor);
    paint(app, app->cursor, 24, 24, YELLOW);
    one = conn_new();
    conn_listen(one);

    /* the session: two outputs and a window with the focus and the pointer */
    lumen_state_v1_add_output(app->state, 800, 600);
    WAIT(app->outputs[1].wl && tool->outputs[1].wl && one->outputs[1].wl);
    window(&w, app, RED);
    refresh();
    x = frame_x;
    y = frame_y;
    move_to(frame_x + 200, frame_y + 200);
    ok(app->focus == w.surface && app->under == w.surface,
       "a window has the keyboard and the pointer");
    watch_all();
    ok(watches[0].foreign > 0, "a screenshot shows the session");
    type(MOD_LOGO, KEY_F2);
    refresh();
    ok(desktop == 1, "a key binding changes the desktop");
    type(MOD_LOGO, KEY_F1);
    refresh();
    shown = popups;
    /* over the desktop, beside the window */
    move_to(x > 640 ? 40 : 1240, 40);
    button(BTN_RIGHT, true);
    button(BTN_RIGHT, false);
    refresh();
    ok(popups > shown, "a click on the desktop opens a menu");
    type(0, KEY_ESC);
    refresh();
    ok(popups == shown, "and Escape closes it");
    move_to(x + 200, y + 200);

    /* locking, with a key, a button and a menu held */
    popup(&menu, &w);
    key(KEY_A, true);
    button(BTN_LEFT, true);
    ok(app->presses > 0 && app->buttons > 0 && !menu.done,
       "a menu of the window takes a key and a button");
    was = heard(app);
    lock_start(&a, one);
    ok(WAIT(a.locked), "the session locks without a lock surface");
    /* the frames up to there were all copied: the last one is the cover */
    settle();
    ok(!watches[0].foreign && !watches[1].foreign &&
       watches[0].when <= a.when && watches[1].when <= a.when,
       "every output showed the cover before the lock was said to hold");
    ok(!app->focus && !app->under, "the window lost keyboard and pointer");
    ok(menu.done, "its menu was told to go");
    win_free(&menu);
    was_locker = heard(one);
    key(KEY_A, false);
    button(BTN_LEFT, false);
    type(0, KEY_B);
    button(BTN_LEFT, true);
    button(BTN_LEFT, false);
    move_to(x > 640 ? 40 : 1240, 40);
    button(BTN_RIGHT, true);
    button(BTN_RIGHT, false);
    scroll();
    ok(heard(app) == was && heard(one) == was_locker,
       "nobody hears the input meanwhile");
    refresh();
    ok(popups == shown, "a click over the desktop opens no menu");
    type(MOD_LOGO, KEY_F2);
    scroll();
    refresh();
    ok(desktop == 0, "key and mouse bindings do nothing");

    /* the lock's surfaces */
    ok(lock_surface(&a, 0, false) && a.win[0].w == 1280 &&
       a.win[0].h == 720, "a lock surface gets its output's size");
    ok(shows(0, BLUE), "it shows");
    ok(WAIT(one->focus == a.win[0].surface) && !one->entered_keys,
       "it gets the keyboard, with no key held");
    ok(lock_surface(&a, 1, true) && a.win[1].w == 800 && a.win[1].h == 600,
       "one that is slow to draw gets its size too");
    ok(shows(1, 0xff000000), "and its output stays covered");
    a.win[1].hold = false;
    paint(one, a.win[1].surface, 800, 600, BLUE);
    ok(shows(1, BLUE), "until it draws");
    was = one->presses;
    type(0, KEY_C);
    ok(one->presses == was + 1 && one->last_key == KEY_C &&
       one->releases >= 1, "the lock hears the keys");
    move_to(pointer_x + 3, pointer_y);
    button(BTN_LEFT, true);
    button(BTN_LEFT, false);
    scroll();
    ok(one->under == a.win[0].surface && one->buttons == 1 &&
       one->unbuttons == 1 && one->scrolls > 0,
       "and the pointer");
    move_to(1280 + 400, 300);
    ok(one->focus == a.win[1].surface && one->under == a.win[1].surface,
       "the lock surface under the pointer has the keyboard");
    move_to(200, 200);

    /* swaylock gives up at a keyboard without a keymap */
    zwp_virtual_keyboard_v1_destroy(
        zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(tool->vkbds,
                                                                tool->seat));
    settle();
    ok(!one->no_keymap, "it never hears of a keyboard not set up yet");

    /* another one */
    two = conn_new();
    conn_listen(two);
    lock_start(&b, two);
    ok(WAIT(b.finished) && !b.locked, "a second lock is refused");
    ext_session_lock_v1_destroy(b.lock);
    ok(clean() && one->focus == a.win[0].surface, "and changes nothing");

    /* the session goes on under it */
    was = heard(app);
    window(&other, app, GREEN);
    activate(&w);
    activate(&other);
    layer(&bar, app);
    popup(&menu, &other);
    type(0, KEY_D);
    lumen_state_v1_keyboard_move(app->state, other.surface);
    type(0, KEY_RIGHT);
    move_to(300, 300);
    ok(heard(app) == was && !app->focus && !app->under &&
       one->focus == a.win[0].surface && one->last_key == KEY_RIGHT,
       "windows, layer surfaces and menus that open get no input");
    ok(clean(), "nor show");
    move_to(1280 + 400, 300);
    type(0, KEY_E);
    ok(one->focus == a.win[1].surface && one->last_key == KEY_E &&
       menu.done, "a menu's grab does not hold the lock's focus");
    move_to(300, 300);
    win_free(&menu);
    win_free(&bar);
    win_free(&other);

    /* outputs that change */
    was = a.win[1].configures;
    a.win[1].hold = true;
    set_monitor(2, 1024, 768, WL_OUTPUT_TRANSFORM_90);
    ok(WAIT(a.win[1].configures > was) && WAIT(a.win[1].w == 768) &&
       a.win[1].h == 1024, "a lock surface follows a turned output");
    a.win[1].hold = false;
    paint(one, a.win[1].surface, 768, 1024, BLUE);
    set_monitor(2, 0, 0, 0);
    set_monitor(2, 640, 480, WL_OUTPUT_TRANSFORM_NORMAL);
    ok(WAIT(a.win[1].w == 640) && a.win[1].h == 480,
       "and one that was off and on");
    lumen_state_v1_add_output(app->state, 1024, 768);
    WAIT(tool->outputs[2].wl && one->outputs[2].wl && app->outputs[2].wl);
    watch_all();
    ok(watches[2].frames > 0 && shows(2, 0xff000000),
       "an output that appears is covered");
    ok(lock_surface(&a, 2, false) && shows(2, BLUE),
       "and takes a lock surface");
    lumen_state_v1_remove_output(app->state, app->outputs[1].wl);
    WAIT(!tool->outputs[1].wl && !one->outputs[1].wl);
    settle();
    ok(clean() && one->focus == a.win[0].surface,
       "nothing of the session showed through all of it");

    /* the lock dies */
    was = heard(app);
    win_free(&w);
    window(&w, app, RED);
    conn_die(one);
    ok(shows(0, 0xff000000) && shows(2, 0xff000000),
       "the screen stays covered when the lock dies");
    type(0, KEY_B);
    type(MOD_LOGO, KEY_F2);
    button(BTN_LEFT, true);
    button(BTN_LEFT, false);
    refresh();
    ok(heard(app) == was && !app->focus && !app->under && desktop == 0,
       "and nobody hears the input");
    lock_start(&c, two);
    ok(WAIT(c.locked), "another lock takes over");
    ok(lock_surface(&c, 0, false) && shows(0, BLUE) &&
       WAIT(two->focus == c.win[0].surface), "and has the keyboard");
    ok(clean(), "nothing of the session showed meanwhile");

    /* unlocking, with the key and the button that did it still down */
    move_to(x + 200, y + 200);
    key(KEY_ENTER, true);
    button(BTN_LEFT, true);
    was = app->presses + app->releases + app->buttons + app->unbuttons;
    lock_end(&c);
    ok(WAIT(app->focus == w.surface) && !app->entered_keys &&
       app->under == w.surface, "unlocking gives the window its focus back");
    key(KEY_ENTER, false);
    button(BTN_LEFT, false);
    ok(app->presses + app->releases + app->buttons + app->unbuttons == was,
       "and nothing of the keys and buttons the lock got");
    ok(WAIT(watches[0].foreign > 0), "the session shows again");
    type(0, KEY_A);
    button(BTN_LEFT, true);
    button(BTN_LEFT, false);
    ok(app->presses + app->releases + app->buttons + app->unbuttons ==
       was + 4, "and hears keys and clicks");
    type(MOD_LOGO, KEY_F2);
    refresh();
    was = desktop;
    type(MOD_LOGO, KEY_F1);
    ok(was == 1, "the key bindings are back");

    /* what the window manager was in the middle of */
    three = conn_new();
    refresh();
    x = frame_x;
    lumen_state_v1_keyboard_move(app->state, w.surface);
    settle();
    type(0, KEY_RIGHT);
    refresh();
    ok(frame_x > x, "a window is moved with the keys");
    lock_start(&a, two);
    WAIT(a.locked);
    refresh();
    ok(frame_x == x, "locking cancels it");
    lock_end(&a);
    was = app->presses;
    type(0, KEY_RIGHT);
    refresh();
    ok(frame_x == x && app->presses == was + 1,
       "and it does not go on afterwards");

    type(MOD_ALT, KEY_SPACE);
    refresh();
    ok(popups > shown, "a menu of the window manager is open");
    lock_start(&a, three);
    WAIT(a.locked);
    refresh();
    ok(popups == shown, "locking closes it");
    lock_end(&a);
    was = app->presses;
    type(0, KEY_ENTER);
    ok(app->presses == was + 1, "and the keys are the window's again");

    window(&other, app, RED);
    was = app->focus == other.surface;
    zwp_virtual_keyboard_v1_modifiers(vkbd, MOD_ALT, 0, 0, 0);
    key(KEY_LEFTALT, true);
    key(KEY_TAB, true);
    lock_start(&a, three);
    WAIT(a.locked);
    key(KEY_TAB, false);
    key(KEY_LEFTALT, false);
    zwp_virtual_keyboard_v1_modifiers(vkbd, 0, 0, 0, 0);
    lock_end(&a);
    ok(was && app->focus == other.surface,
       "locking cancels the window switcher");
    zwp_virtual_keyboard_v1_modifiers(vkbd, MOD_ALT, 0, 0, 0);
    key(KEY_LEFTALT, true);
    type(MOD_ALT, KEY_TAB);
    key(KEY_LEFTALT, false);
    ok(app->focus == w.surface, "which works again after it");
    was = app->presses;
    type(0, KEY_A);
    ok(app->presses == was + 1, "and no key is stuck");

    win_free(&other);
    test_dead(two);
    test_lock_capture(&w, two);
    test_capture_output(&w, false);
    test_capture_output(&w, true);
    test_capture_moved(&w);
    test_all(&w, two);

    ok(wl_display_roundtrip(app->dpy) >= 0, "the compositor is still there");
    for (int i = 0; i < MAX_CONNS; ++i)
        if (conns[i]) conn_die(conns[i]);
    printf("1..%d\n", tests);
    return failed;
}
