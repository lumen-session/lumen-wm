/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   What Lumen has to live through that takes a run of its own. Prints TAP.

   survive hung      a window that is asked to close and no longer answers:
                     the dialog about it shows, stays, and can be dismissed
   survive held      Lumen ($LUMEN_PID) is told to exit with a virtual
                     keyboard's key down and no window
   survive xwayland  an X11 client comes, and Xwayland ($WLR_XWAYLAND, see
                     fake-xwayland.c) does not start */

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
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "lumen-state-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

/*! A client with a window. */
typedef struct {
    struct wl_display *dpy;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct xdg_wm_base *wm;
    struct zwp_virtual_keyboard_manager_v1 *vkbds;
    struct lumen_state_v1 *state;
    struct wl_surface *surface;
    bool configured, managed, focused, state_done;
    int stack;
} Client;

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

static void ping(void *d, struct xdg_wm_base *b, uint32_t serial)
{
    xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wm_listener = { ping };

static void st_rect(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                    int32_t w, int32_t h) {}
static void st_desktops(void *d, struct lumen_state_v1 *s, uint32_t count,
                        uint32_t current) {}
static void st_number(void *d, struct lumen_state_v1 *s, uint32_t n) {}
static void st_window(void *d, struct lumen_state_v1 *s,
                      struct wl_surface *w, uint32_t states, int32_t desk,
                      int32_t stack, const char *title)
{
    ((Client*)d)->managed = true;
    ((Client*)d)->stack = stack;
    ((Client*)d)->focused = states & LUMEN_STATE_V1_STATE_FOCUSED;
}
static void st_done(void *d, struct lumen_state_v1 *s)
{
    ((Client*)d)->state_done = true;
}
static const struct lumen_state_v1_listener state_listener = {
    st_rect, st_rect, st_desktops, st_number, st_number, st_window, st_rect,
    st_rect, st_done
};

static void global(void *d, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    Client *c = d;

#define BIND(var, iface, v) \
    if (!strcmp(i, iface.name)) c->var = wl_registry_bind(r, name, &iface, v)
    BIND(compositor, wl_compositor_interface, 4);
    BIND(shm, wl_shm_interface, 1);
    BIND(seat, wl_seat_interface, 4);
    BIND(wm, xdg_wm_base_interface, 1);
    BIND(vkbds, zwp_virtual_keyboard_manager_v1_interface, 1);
    BIND(state, lumen_state_v1_interface, 1);
#undef BIND
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static Client *client(void)
{
    Client *c = calloc(1, sizeof(*c));

    if (!(c->dpy = wl_display_connect(NULL))) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        exit(2);
    }
    wl_registry_add_listener(wl_display_get_registry(c->dpy),
                             &registry_listener, c);
    wl_display_roundtrip(c->dpy);
    if (!c->compositor || !c->shm || !c->seat || !c->wm || !c->vkbds ||
        !c->state)
    {
        printf("Bail out! a global is missing\n");
        exit(2);
    }
    xdg_wm_base_add_listener(c->wm, &wm_listener, NULL);
    lumen_state_v1_add_listener(c->state, &state_listener, c);
    return c;
}

/*! Whether Lumen still runs; brings what it says of C's window up to date. */
static bool refresh(Client *c)
{
    c->managed = c->focused = c->state_done = false;
    lumen_state_v1_refresh(c->state);
    while (!c->state_done)
        if (wl_display_roundtrip(c->dpy) < 0) return false;
    return true;
}

/*! Waits for COND of C's window, or for Lumen to go. */
#define WAIT(c, cond, ms) ({                                        \
    uint64_t end_ = now_ms() + (ms);                                \
    bool there_;                                                    \
    while ((there_ = refresh(c)) && !(cond) && now_ms() < end_)     \
        usleep(20000);                                              \
    there_ && (cond); })

static void configure(void *d, struct xdg_surface *x, uint32_t serial)
{
    ((Client*)d)->configured = true;
    xdg_surface_ack_configure(x, serial);
}
static const struct xdg_surface_listener xdg_listener = { configure };

static void window(Client *c, const char *title)
{
    const int w = 200, h = 100;
    int fd = memfd_create("survive", 0);
    struct wl_shm_pool *pool;
    struct xdg_surface *x;

    c->surface = wl_compositor_create_surface(c->compositor);
    x = xdg_wm_base_get_xdg_surface(c->wm, c->surface);
    xdg_surface_add_listener(x, &xdg_listener, c);
    xdg_toplevel_set_title(xdg_surface_get_toplevel(x), title);
    wl_surface_commit(c->surface);
    while (!c->configured)
        if (wl_display_dispatch(c->dpy) < 0) return;
    if (ftruncate(fd, w * h * 4) < 0) exit(2);
    pool = wl_shm_create_pool(c->shm, fd, w * h * 4);
    wl_surface_attach(c->surface, wl_shm_pool_create_buffer(pool, 0, w, h,
        w * 4, WL_SHM_FORMAT_XRGB8888), 0, 0);
    wl_surface_commit(c->surface);
    close(fd);
}

static struct zwp_virtual_keyboard_v1 *keyboard(Client *c)
{
    struct xkb_rule_names names = { .layout = "us" };
    char *map = xkb_keymap_get_as_string(
        xkb_keymap_new_from_names(xkb_context_new(0), &names, 0),
        XKB_KEYMAP_FORMAT_TEXT_V1);
    int fd = memfd_create("keymap", 0);
    struct zwp_virtual_keyboard_v1 *k;

    if (write(fd, map, strlen(map) + 1) < 0) exit(2);
    k = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(c->vkbds,
                                                                c->seat);
    zwp_virtual_keyboard_v1_keymap(k, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                                   strlen(map) + 1);
    wl_display_roundtrip(c->dpy);
    close(fd);
    free(map);
    return k;
}

/*! How many windows there are beside C's, of any client or Lumen's own. */
static int others(Client *c)
{
    lumen_state_v1_raise(c->state, c->surface);
    return refresh(c) ? c->stack : -1;
}

static void test_hung(void)
{
    Client *hung = client(), *c = client();
    struct zwp_virtual_keyboard_v1 *k = keyboard(c);
    uint64_t asked;

    window(c, "other");
    WAIT(c, c->focused, 3000);
    window(hung, "hung");
    ok(WAIT(hung, hung->focused, 3000) && others(c) == 1,
       "a window has the focus");
    /* that is read from no more */
    lumen_state_v1_close(hung->state, hung->surface);
    wl_display_flush(hung->dpy);
    asked = now_ms();
    ok(WAIT(c, others(c) == 2, 9000),
       "a dialog shows as it does not close or answer");
    /* wlroots gives up on a ping after ten seconds, which isn't an answer
       either when Lumen is late and has more to do at once */
    WAIT(c, others(c) != 2 || now_ms() > asked + 9970, 15000);
    kill(atoi(getenv("LUMEN_PID")), SIGSTOP);
    usleep(400000);
    kill(atoi(getenv("LUMEN_PID")), SIGCONT);
    WAIT(c, others(c) != 2 || now_ms() > asked + 14000, 15000);
    ok(others(c) == 2, "and stays while it does not answer");
    zwp_virtual_keyboard_v1_key(k, 1, KEY_ESC, 1);
    zwp_virtual_keyboard_v1_key(k, 2, KEY_ESC, 0);
    ok(WAIT(c, others(c) == 1, 3000), "Escape dismisses it");
    wl_display_disconnect(hung->dpy);
    ok(WAIT(c, others(c) == 0, 3000), "and the window goes");
}

static void test_held(void)
{
    Client *c = client();
    struct zwp_virtual_keyboard_v1 *k = keyboard(c);
    const char *pid = getenv("LUMEN_PID");
    struct pollfd p = { wl_display_get_fd(c->dpy), 0, 0 };

    zwp_virtual_keyboard_v1_key(k, 1, KEY_A, 1);
    ok(wl_display_roundtrip(c->dpy) >= 0, "a key is down as Lumen exits");
    /* the connection stays until Lumen ends it */
    if (!pid || kill(atoi(pid), SIGTERM) < 0) exit(2);
    ok(poll(&p, 1, 5000) > 0, "Lumen hangs up");
}

static void test_xwayland(void)
{
    const char *x = getenv("DISPLAY");
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    Client *c = client();

    snprintf(a.sun_path, sizeof(a.sun_path), "/tmp/.X11-unix/X%s",
             x && *x ? x + 1 : "");
    ok(!connect(fd, (struct sockaddr*)&a, sizeof(a)), "an X11 client comes");
    window(c, "wayland");
    WAIT(c, false, 1000);
    ok(refresh(c) && c->managed, "Lumen goes on without Xwayland");
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "";

    signal(SIGPIPE, SIG_IGN);
    if (!strcmp(what, "hung")) test_hung();
    else if (!strcmp(what, "held")) test_held();
    else if (!strcmp(what, "xwayland")) test_xwayland();
    else return 2;
    printf("1..%d\n", tests);
    return failed;
}
