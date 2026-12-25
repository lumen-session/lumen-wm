/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Clients that go away: decorated windows whose decoration, toplevel, xdg
   surface and surface are destroyed in every order, up to any point, with the
   connection closed after. Lumen has to live through all of it, and forget
   the windows. Prints TAP.

   Lumen destroys what a dead client leaves by object id, lowest first, so the
   ids are chosen too (conn_open()). A client that shut down the side it reads
   from is one that Lumen finds dead as soon as it writes to it, in the middle
   of whatever it is doing.

   teardown kill: the core kills a client itself. Lumen runs with no-pid.so,
   and Alt+Escape bound to Kill and then to more on the same window. */

#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "lumen-state-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define MAX_WINDOWS 3
#define MOD_ALT 8

/* what a window is made of, in the order it is made */
enum { SURFACE, XDG, TOPLEVEL, DECORATION, KINDS };
static const char letters[KINDS + 1] = "sxtd";

typedef struct {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    struct zxdg_toplevel_decoration_v1 *deco;
    bool configured;
    /* what Lumen says of it */
    bool managed;
    uint32_t states;
    int stack;
} Win;

typedef struct {
    struct wl_display *dpy;
    struct { uint32_t compositor, shm, seat, wm, deco, state, vkbds, layers; } names;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct xdg_wm_base *wm;
    struct zxdg_decoration_manager_v1 *decos;
    struct zwp_virtual_keyboard_manager_v1 *vkbds;
    struct zwlr_layer_shell_v1 *layers;
    struct lumen_state_v1 *state;
    bool state_done;
    Win win[MAX_WINDOWS];
    int n;
} Conn;

/* what the windows are doing when they go */
typedef enum {
    PLAIN, MAXIMIZED, FULLSCREEN, ICONIC, MOVING, ELSEWHERE, TRANSIENT, POPUP,
    BAR, UNMAPPED, NUM_DOING
} Doing;
static const char *const doings[NUM_DOING] = {
    "plain", "maximized", "fullscreen", "iconified", "being moved",
    "on another desktop", "transient", "with a popup",
    "next to a bar", "unmapped"
};

static int tests, failed;
static Conn *witness;
static char doing_now[200];     /* the case, for when it goes wrong */

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    fflush(stdout);
    if (!pass) failed = 1;
}

static void bail(const char *why)
{
    printf("Bail out! %s: %s\n", why, doing_now);
    exit(2);
}

/* the protocol errors are part of it */
static void quiet(const char *fmt, va_list args) {}

/* listeners */

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    Conn *c = data;

    if (!strcmp(i, wl_compositor_interface.name)) c->names.compositor = name;
    else if (!strcmp(i, wl_shm_interface.name)) c->names.shm = name;
    else if (!strcmp(i, wl_seat_interface.name)) c->names.seat = name;
    else if (!strcmp(i, xdg_wm_base_interface.name)) c->names.wm = name;
    else if (!strcmp(i, zxdg_decoration_manager_v1_interface.name))
        c->names.deco = name;
    else if (!strcmp(i, lumen_state_v1_interface.name)) c->names.state = name;
    else if (!strcmp(i, zwp_virtual_keyboard_manager_v1_interface.name))
        c->names.vkbds = name;
    else if (!strcmp(i, zwlr_layer_shell_v1_interface.name))
        c->names.layers = name;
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

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *l,
                            uint32_t serial, uint32_t w, uint32_t h)
{
    zwlr_layer_surface_v1_ack_configure(l, serial);
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *l) {}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
    layer_configure, layer_closed
};

static void st_screen(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                      int32_t w, int32_t h) {}
static void st_workarea(void *d, struct lumen_state_v1 *s, int32_t x,
                        int32_t y, int32_t w, int32_t h) {}
static void st_desktops(void *d, struct lumen_state_v1 *s, uint32_t count,
                        uint32_t current) {}
static void st_focus(void *d, struct lumen_state_v1 *s, uint32_t nothing) {}
static void st_popups(void *d, struct lumen_state_v1 *s, uint32_t count) {}
static void st_window(void *d, struct lumen_state_v1 *s,
                      struct wl_surface *w, uint32_t states, int32_t desk,
                      int32_t stack, const char *title)
{
    Conn *c = d;

    for (int i = 0; i < c->n; ++i)
        if (c->win[i].surface == w) {
            c->win[i].managed = true;
            c->win[i].states = states;
            c->win[i].stack = stack;
        }
}
static void st_frame(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                     int32_t w, int32_t h) {}
static void st_client(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                      int32_t w, int32_t h) {}
static void st_done(void *d, struct lumen_state_v1 *s)
{
    ((Conn*)d)->state_done = true;
}
static const struct lumen_state_v1_listener state_listener = {
    st_screen, st_workarea, st_desktops, st_focus, st_popups, st_window,
    st_frame, st_client, st_done
};

/* windows */

static void paint(Conn *c, struct wl_surface *s, int w, int h)
{
    int fd = memfd_create("teardown", 0);
    struct wl_shm_pool *pool;
    struct wl_buffer *b;

    if (fd < 0 || ftruncate(fd, w * h * 4) < 0) exit(2);
    pool = wl_shm_create_pool(c->shm, fd, w * h * 4);
    b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
                                  WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(s, b, 0, 0);
    wl_surface_damage(s, 0, 0, w, h);
    wl_surface_commit(s);
    wl_buffer_destroy(b);
}

static void make(Conn *c, Win *w, int kind)
{
    switch (kind) {
    case SURFACE:
        w->surface = wl_compositor_create_surface(c->compositor);
        break;
    case XDG:
        w->xdg = xdg_wm_base_get_xdg_surface(c->wm, w->surface);
        xdg_surface_add_listener(w->xdg, &xdg_listener, w);
        break;
    case TOPLEVEL:
        w->top = xdg_surface_get_toplevel(w->xdg);
        xdg_toplevel_set_title(w->top, "teardown");
        break;
    case DECORATION:
        w->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(
            c->decos, w->top);
        zxdg_toplevel_decoration_v1_set_mode(w->deco,
            ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
        break;
    }
}

static struct wl_proxy *object(Win *w, int kind)
{
    switch (kind) {
    case SURFACE: return (struct wl_proxy*)w->surface;
    case XDG: return (struct wl_proxy*)w->xdg;
    case TOPLEVEL: return (struct wl_proxy*)w->top;
    default: return (struct wl_proxy*)w->deco;
    }
}

static void unmake(Win *w, int kind)
{
    switch (kind) {
    case SURFACE: wl_surface_destroy(w->surface); break;
    case XDG: xdg_surface_destroy(w->xdg); break;
    case TOPLEVEL: xdg_toplevel_destroy(w->top); break;
    case DECORATION: zxdg_toplevel_decoration_v1_destroy(w->deco); break;
    }
}

static void show(Conn *c)
{
    for (int i = 0; i < c->n; ++i) wl_surface_commit(c->win[i].surface);
    wl_display_roundtrip(c->dpy);
    for (int i = 0; i < c->n; ++i) {
        if (!c->win[i].configured) bail("a window is not configured");
        paint(c, c->win[i].surface, 200, 100);
    }
    wl_display_roundtrip(c->dpy);
}

static void refresh(Conn *c)
{
    for (int i = 0; i < c->n; ++i) c->win[i].managed = false;
    c->state_done = false;
    lumen_state_v1_refresh(c->state);
    while (!c->state_done)
        if (wl_display_dispatch(c->dpy) < 0) bail("Lumen went away");
}

/*! A client with N windows on screen. The ids of a window's objects go in the
  order of IDS, all of one kind together for KINDWISE and all of one window
  otherwise. With LAST those of xdg_wm_base and the decoration manager come
  after them. */
static Conn *conn_open(int n, const int *ids, bool kindwise, bool last)
{
    Conn *c = calloc(1, sizeof(*c));
    struct wl_registry *r;
    struct wl_region *reserved[MAX_WINDOWS * KINDS];
    uint32_t id[MAX_WINDOWS * KINDS];

    c->n = n;
    if (!(c->dpy = wl_display_connect(NULL))) bail("no compositor");
    r = wl_display_get_registry(c->dpy);
    wl_registry_add_listener(r, &registry_listener, c);
    if (wl_display_roundtrip(c->dpy) < 0 || !c->names.compositor ||
        !c->names.shm || !c->names.seat || !c->names.wm || !c->names.deco ||
        !c->names.state || !c->names.vkbds || !c->names.layers)
        bail("a global is missing");
#define BIND(name, iface, v) wl_registry_bind(r, c->names.name, &iface, v)
    c->compositor = BIND(compositor, wl_compositor_interface, 4);
    c->shm = BIND(shm, wl_shm_interface, 1);
    c->seat = BIND(seat, wl_seat_interface, 4);
    for (int late = 0; late < 2; ++late) {
        if (late == last) {
            c->wm = BIND(wm, xdg_wm_base_interface, 2);
            c->decos = BIND(deco, zxdg_decoration_manager_v1_interface, 1);
        }
        if (!late)
            for (int i = 0; i < n * KINDS; ++i) {
                reserved[i] = wl_compositor_create_region(c->compositor);
                id[i] = wl_proxy_get_id((struct wl_proxy*)reserved[i]);
            }
    }
    c->state = BIND(state, lumen_state_v1_interface, 1);
    c->vkbds = BIND(vkbds, zwp_virtual_keyboard_manager_v1_interface, 1);
    c->layers = BIND(layers, zwlr_layer_shell_v1_interface, 1);
#undef BIND
    xdg_wm_base_add_listener(c->wm, &wm_listener, NULL);
    lumen_state_v1_add_listener(c->state, &state_listener, c);

    /* the id freed last is the first to be used again */
    for (int i = n * KINDS - 1; i >= 0; --i) {
        int w = i / KINDS, k = i % KINDS;
        wl_region_destroy(reserved[kindwise ? ids[k] * n + w :
                                   w * KINDS + ids[k]]);
    }
    wl_display_roundtrip(c->dpy);
    for (int i = 0; i < n * KINDS; ++i) {
        int w = i / KINDS, k = i % KINDS;
        uint32_t want = id[kindwise ? ids[k] * n + w : w * KINDS + ids[k]];

        make(c, &c->win[w], k);
        if (!i && wl_proxy_get_id(object(&c->win[w], k)) != want)
            /* the roundtrip's own was freed after them */
            make(c, &c->win[w], k);
        if (wl_proxy_get_id(object(&c->win[w], k)) != want)
            bail("the ids are not the ones wanted");
    }
    show(c);
    return c;
}

static void conn_close(Conn *c)
{
    wl_display_disconnect(c->dpy);
    free(c);
}

/*! The dead client's windows are gone, and the other's is as it was. */
static void check(void)
{
    struct timespec ms = { 0, 1000000 };

    /* a client's end is not told; the windows above stand in for it */
    for (int i = 0; i < 2000; ++i) {
        refresh(witness);
        if (!witness->win[0].managed) bail("the other window went too");
        if (witness->win[0].stack == 0) return;
        nanosleep(&ms, NULL);
    }
    bail("the windows are still there");
}

static void start_doing(Conn *c, Doing what)
{
    static const uint32_t states[NUM_DOING] = {
        [MAXIMIZED] = LUMEN_STATE_V1_STATE_MAXIMIZED,
        [FULLSCREEN] = LUMEN_STATE_V1_STATE_FULLSCREEN,
        [ICONIC] = LUMEN_STATE_V1_STATE_ICONIC
    };

    for (int i = 0; i < c->n; ++i) {
        Win *w = &c->win[i];

        if (states[what])
            lumen_state_v1_set_state(c->state, w->surface, states[what],
                                     LUMEN_STATE_V1_ACTION_ADD);
        switch (what) {
        case MOVING:
            if (!i) lumen_state_v1_keyboard_move(c->state, w->surface);
            break;
        case ELSEWHERE:
            lumen_state_v1_window_desktop(c->state, w->surface, 1);
            break;
        case TRANSIENT:
            if (i) xdg_toplevel_set_parent(w->top, c->win[i - 1].top);
            break;
        case POPUP: {
            static Win menus[MAX_WINDOWS];
            struct xdg_positioner *p = xdg_wm_base_create_positioner(c->wm);

            memset(&menus[i], 0, sizeof(menus[i]));
            make(c, &menus[i], SURFACE);
            make(c, &menus[i], XDG);
            xdg_positioner_set_size(p, 50, 50);
            xdg_positioner_set_anchor_rect(p, 5, 5, 1, 1);
            xdg_surface_get_popup(menus[i].xdg, w->xdg, p);
            wl_surface_commit(menus[i].surface);
            wl_display_roundtrip(c->dpy);
            paint(c, menus[i].surface, 50, 50);
            break;
        }
        case BAR: {
            /* one each: it moves the windows and takes the keyboard */
            struct wl_surface *s =
                wl_compositor_create_surface(c->compositor);
            struct zwlr_layer_surface_v1 *l =
                zwlr_layer_shell_v1_get_layer_surface(c->layers, s, NULL,
                    ZWLR_LAYER_SHELL_V1_LAYER_TOP, "teardown");

            zwlr_layer_surface_v1_add_listener(l, &layer_listener, NULL);
            zwlr_layer_surface_v1_set_size(l, 200, 20);
            zwlr_layer_surface_v1_set_anchor(l,
                ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
            zwlr_layer_surface_v1_set_exclusive_zone(l, 20);
            zwlr_layer_surface_v1_set_keyboard_interactivity(l, 1);
            wl_surface_commit(s);
            wl_display_roundtrip(c->dpy);
            paint(c, s, 200, 20);
            break;
        }
        case UNMAPPED:
            wl_surface_attach(w->surface, NULL, 0, 0);
            wl_surface_commit(w->surface);
            break;
        default:
            break;
        }
    }
    if (wl_display_roundtrip(c->dpy) < 0) bail("a client was refused");
}

/*! Destroys the first COUNT kinds of ORDER of every window, and closes. With
  DEAF Lumen can't write to it any more by then. */
static void take_down(Conn *c, const int *order, int count, bool kindwise,
                      bool deaf)
{
    if (deaf) {
        shutdown(wl_display_get_fd(c->dpy), SHUT_RD);
        /* the answer is what can't be written */
        wl_display_sync(c->dpy);
    }
    for (int i = 0; i < c->n * count; ++i) {
        int w = kindwise ? i % c->n : i / count;
        int k = kindwise ? i / c->n : i % count;

        unmake(&c->win[w], order[k]);
    }
    wl_display_flush(c->dpy);
    /* some orders are protocol errors */
    if (!deaf) wl_display_roundtrip(c->dpy);
    /* it reads what was asked before it finds it gone */
    else refresh(witness);
    conn_close(c);
    check();
}

static void next_order(int *o)
{
    int i = KINDS - 2, j = KINDS - 1, t;

    while (i >= 0 && o[i] > o[i + 1]) --i;
    if (i < 0) return;
    while (o[j] < o[i]) --j;
    t = o[i]; o[i] = o[j]; o[j] = t;
    for (++i, j = KINDS - 1; i < j; ++i, --j) {
        t = o[i]; o[i] = o[j]; o[j] = t;
    }
}
#define ORDERS 24

static const int in_order[KINDS] = { SURFACE, XDG, TOPLEVEL, DECORATION };

static void name_case(const char *what, Doing doing, int n, const int *order,
                      int count, bool kindwise, bool other)
{
    int at = snprintf(doing_now, sizeof(doing_now), "%s, %s, %d windows, ",
                      what, doings[doing], n);

    for (int i = 0; i < count; ++i) doing_now[at++] = letters[order[i]];
    snprintf(doing_now + at, sizeof(doing_now) - at, "%s%s",
             kindwise ? ", kind by kind" : "", other ? ", other" : "");
}

/*! The connection closes with everything still there. */
static void test_disconnect(Doing doing, int n)
{
    int ids[KINDS];

    memcpy(ids, in_order, sizeof(ids));
    for (int i = 0; i < ORDERS; ++i, next_order(ids))
        for (int v = 0; v < 4; ++v) {
            Conn *c;

            name_case("disconnect", doing, n, ids, KINDS, v & 1, v & 2);
            c = conn_open(n, ids, v & 1, v & 2);
            start_doing(c, doing);
            conn_close(c);
            check();
        }
}

/*! It destroys some first, or all. */
static void test_requests(Doing doing, int n, bool deaf)
{
    int order[KINDS];

    memcpy(order, in_order, sizeof(order));
    for (int i = 0; i < ORDERS; ++i, next_order(order))
        for (int count = 1; count <= KINDS; ++count) {
            /* the same beginning as another order's */
            bool again = false;

            for (int k = count; k < KINDS - 1; ++k)
                if (order[k] > order[k + 1]) again = true;
            if (again) continue;
            for (int kindwise = 0; kindwise < 2; ++kindwise) {
                Conn *c;

                name_case(deaf ? "deaf" : "requests", doing, n, order, count,
                          kindwise, false);
                c = conn_open(n, in_order, false, false);
                start_doing(c, doing);
                take_down(c, order, count, kindwise, deaf);
            }
        }
}

/*! A window without its toplevel gets another one. */
static void test_again(void)
{
    Conn *c;

    snprintf(doing_now, sizeof(doing_now), "a second toplevel");
    c = conn_open(2, in_order, false, false);
    unmake(&c->win[0], DECORATION);
    unmake(&c->win[0], TOPLEVEL);
    c->win[0].configured = false;
    refresh(c);
    ok(!c->win[0].managed && c->win[1].managed,
       "a window without its toplevel is gone, and the other is not");
    make(c, &c->win[0], TOPLEVEL);
    /* a decoration is refused while there is a buffer */
    wl_surface_attach(c->win[0].surface, NULL, 0, 0);
    wl_surface_commit(c->win[0].surface);
    make(c, &c->win[0], DECORATION);
    show(c);
    refresh(c);
    ok(c->win[0].managed && c->win[1].managed, "it comes back with another");
    conn_close(c);
    check();
}

/*! Has another process send requests of C's without an end. */
static pid_t flood(Conn *c)
{
    struct pollfd p = { wl_display_get_fd(c->dpy), POLLOUT, 0 };
    pid_t pid = fork();

    if (pid < 0) bail("no process to flood from");
    if (pid) return pid;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    while (!wl_display_get_error(c->dpy)) {
        for (int i = 0; i < 100; ++i)
            wl_surface_damage(c->win[0].surface, 0, 0, 1, 1);
        if (wl_display_flush(c->dpy) < 0) poll(&p, 1, -1);
    }
    _exit(0);
}

/*! The core kills the client of its focused window, and goes on with it. */
static void test_kill(void)
{
    struct xkb_context *ctx = xkb_context_new(0);
    struct xkb_keymap *map = xkb_keymap_new_from_names(ctx, NULL, 0);
    char *text = xkb_keymap_get_as_string(map, XKB_KEYMAP_FORMAT_TEXT_V1);
    struct zwp_virtual_keyboard_v1 *kbd;
    int fd = memfd_create("keymap", 0);
    size_t size = strlen(text) + 1;

    if (write(fd, text, size) != (ssize_t)size) exit(2);
    kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
        witness->vkbds, witness->seat);
    zwp_virtual_keyboard_v1_keymap(kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                                   size);
    close(fd);
    for (int i = 1; i <= MAX_WINDOWS + 1; ++i) {
        /* the last one never lets Lumen rest */
        const bool busy = i > MAX_WINDOWS;
        const int n = busy ? 1 : i;
        Conn *c;
        time_t end;
        pid_t pid[4];

        snprintf(doing_now, sizeof(doing_now), "killed, %d windows%s", n,
                 busy ? ", flooding" : "");
        c = conn_open(n, in_order, false, false);
        refresh(c);
        if (!(c->win[n - 1].states & LUMEN_STATE_V1_STATE_FOCUSED))
            bail("the new window has no focus");
        for (int j = 0; busy && j < 4; ++j) pid[j] = flood(c);
        if (busy) usleep(100000);
        end = time(NULL) + (busy ? 2 : 5);
        zwp_virtual_keyboard_v1_modifiers(kbd, MOD_ALT, 0, 0, 0);
        zwp_virtual_keyboard_v1_key(kbd, 0, KEY_ESC, 1);
        zwp_virtual_keyboard_v1_key(kbd, 0, KEY_ESC, 0);
        zwp_virtual_keyboard_v1_modifiers(kbd, 0, 0, 0, 0);
        refresh(witness);
        while (time(NULL) < end) {
            struct pollfd p = { wl_display_get_fd(c->dpy), POLLIN, 0 };
            if (poll(&p, 1, 100) > 0 && wl_display_dispatch(c->dpy) < 0)
                break;
        }
        for (int j = 0; busy && j < 4; ++j) {
            kill(pid[j], SIGKILL);
            waitpid(pid[j], NULL, 0);
        }
        if (!wl_display_get_error(c->dpy)) bail("it was not killed");
        check();
        conn_close(c);
    }
    ok(true, "clients the core kills");
}

int main(int argc, char **argv)
{
    static const int counts[] = { 1, 2, MAX_WINDOWS };

    wl_log_set_handler_client(quiet);
    /* it stays above, so its place says how many windows there are */
    witness = conn_open(1, in_order, false, false);
    lumen_state_v1_set_state(witness->state, witness->win[0].surface,
                             LUMEN_STATE_V1_STATE_ABOVE,
                             LUMEN_STATE_V1_ACTION_ADD);
    check();

    if (argc > 1 && !strcmp(argv[1], "kill"))
        test_kill();
    else {
        for (int i = 0; i < 3; ++i) test_disconnect(PLAIN, counts[i]);
        ok(true, "disconnecting, whatever goes first");
        for (int i = 0; i < 3; ++i) test_requests(PLAIN, counts[i], false);
        ok(true, "destroying in every order");
        for (int i = 0; i < 3; ++i) test_requests(PLAIN, counts[i], true);
        ok(true, "the same of a client that is found dead meanwhile");
        for (Doing d = PLAIN + 1; d < NUM_DOING; ++d) {
            char what[100];

            test_disconnect(d, 2);
            test_requests(d, 2, false);
            test_requests(d, 2, true);
            snprintf(what, sizeof(what), "the same of windows %s", doings[d]);
            ok(true, what);
        }
        test_again();
    }
    conn_close(witness);
    printf("1..%d\n", tests);
    return failed;
}
