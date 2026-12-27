/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Pointer capture, as games do it: relative motion, and locking and
   confining the pointer. The pointer moves through a virtual one, as in the
   contract tests, and lumen_state_v1 says where the windows are.
   At the end, what the pointer and the keys do to Lumen's own menu and window
   switcher. Prints TAP.

   "pointer --die" locks the pointer and goes away without a word, for the
   test of that. */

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
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "lumen-state-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define PERSISTENT ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT
#define ONESHOT ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_subcompositor *subcompositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct xdg_wm_base *wm;
static struct zwp_relative_pointer_manager_v1 *relative_manager;
static struct zwp_pointer_constraints_v1 *constraints;
static struct zwlr_virtual_pointer_manager_v1 *vptr_manager;
static struct zwlr_virtual_pointer_v1 *vptr;
static struct zwp_virtual_keyboard_manager_v1 *vkbd_manager;
static struct zwp_virtual_keyboard_v1 *vkbd;
static struct lumen_state_v1 *state;
static struct xkb_keymap *keymap;
static struct xkb_state *xkb_state;
static int tests, failed;

typedef struct Win {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    bool configured;
    uint32_t states;
    int x, y, w, h;             /* where its window geometry is on screen */
    struct Win *next;
} Win;
static Win *windows, *last;

/* what the pointer did */
static struct wl_surface *over;
static double px, py;           /* in over */
static int enters, leaves, motions, presses, releases, axes;
static int rel_events;
static double rel_dx, rel_dy, raw_dx, raw_dy;
static uint64_t rel_time;
static int screen_w, screen_h, desktop;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

/* drawing */

static void show(struct wl_surface *s, int width, int height)
{
    int size = width * height * 4, fd = memfd_create("pointer", 0);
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

/* events */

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

static void p_enter(void *data, struct wl_pointer *p, uint32_t serial,
                    struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
    over = s;
    px = wl_fixed_to_double(x);
    py = wl_fixed_to_double(y);
    ++enters;
}
static void p_leave(void *data, struct wl_pointer *p, uint32_t serial,
                    struct wl_surface *s)
{
    over = NULL;
    ++leaves;
}
static void p_motion(void *data, struct wl_pointer *p, uint32_t t,
                     wl_fixed_t x, wl_fixed_t y)
{
    px = wl_fixed_to_double(x);
    py = wl_fixed_to_double(y);
    ++motions;
}
static uint32_t press_serial;
static void p_button(void *data, struct wl_pointer *p, uint32_t serial,
                     uint32_t t, uint32_t b, uint32_t st)
{
    if (st) press_serial = serial;
    if (st) ++presses;
    else ++releases;
}
static void p_axis(void *data, struct wl_pointer *p, uint32_t t, uint32_t a,
                   wl_fixed_t v)
{
    ++axes;
}
static const struct wl_pointer_listener pointer_listener = {
    .enter = p_enter, .leave = p_leave, .motion = p_motion,
    .button = p_button, .axis = p_axis
};

static void rel_motion(void *data, struct zwp_relative_pointer_v1 *r,
                       uint32_t hi, uint32_t lo, wl_fixed_t dx, wl_fixed_t dy,
                       wl_fixed_t rdx, wl_fixed_t rdy)
{
    ++rel_events;
    rel_time = (uint64_t)hi << 32 | lo;
    rel_dx += wl_fixed_to_double(dx);
    rel_dy += wl_fixed_to_double(dy);
    raw_dx += wl_fixed_to_double(rdx);
    raw_dy += wl_fixed_to_double(rdy);
}
static const struct zwp_relative_pointer_v1_listener rel_listener = {
    rel_motion
};

/*! A constraint's events: how often it began and ended. */
typedef struct {
    struct zwp_locked_pointer_v1 *lock;
    struct zwp_confined_pointer_v1 *confine;
    int on, off;
} Hold;

static void locked(void *data, struct zwp_locked_pointer_v1 *l)
{
    ++((Hold*)data)->on;
}
static void unlocked(void *data, struct zwp_locked_pointer_v1 *l)
{
    ++((Hold*)data)->off;
}
static const struct zwp_locked_pointer_v1_listener lock_listener = {
    locked, unlocked
};
static void confined(void *data, struct zwp_confined_pointer_v1 *l)
{
    ++((Hold*)data)->on;
}
static void unconfined(void *data, struct zwp_confined_pointer_v1 *l)
{
    ++((Hold*)data)->off;
}
static const struct zwp_confined_pointer_v1_listener confine_listener = {
    confined, unconfined
};

/* lumen_state_v1 */

static void st_screen(void *data, struct lumen_state_v1 *s, int32_t x,
                      int32_t y, int32_t w, int32_t h)
{
    screen_w = w;
    screen_h = h;
}
static void st_rect(void *data, struct lumen_state_v1 *s, int32_t x,
                    int32_t y, int32_t w, int32_t h) {}
static void st_desktops(void *data, struct lumen_state_v1 *s, uint32_t n,
                        uint32_t current)
{
    desktop = current;
}
static void st_uint(void *data, struct lumen_state_v1 *s, uint32_t n) {}
static void st_window(void *data, struct lumen_state_v1 *s,
                      struct wl_surface *surface, uint32_t states, int32_t d,
                      int32_t stack, const char *title)
{
    for (last = windows; last && last->surface != surface; last = last->next);
    if (last) last->states = states;
}
static void st_client(void *data, struct lumen_state_v1 *s, int32_t x,
                      int32_t y, int32_t w, int32_t h)
{
    if (!last) return;
    last->x = x; last->y = y; last->w = w; last->h = h;
}
static void st_done(void *data, struct lumen_state_v1 *s) {}
static const struct lumen_state_v1_listener state_listener = {
    .screen = st_screen, .workarea = st_rect, .desktops = st_desktops,
    .focus = st_uint, .popups = st_uint, .window = st_window,
    .frame = st_rect, .client = st_client, .done = st_done
};

/*! Let Lumen handle what was sent, and hear what came of it. */
static void sync_all(void)
{
    if (state) lumen_state_v1_refresh(state);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);
}

/*! Runs the events until COND, a few seconds at most. */
#define WAIT(cond) \
    for (time_t end = time(NULL) + 3; !(cond) && time(NULL) < end; ) \
        sync_all()

/* input */

static uint32_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void move_to(int x, int y)
{
    zwlr_virtual_pointer_v1_motion_absolute(vptr, now_ms(), x, y, screen_w,
                                            screen_h);
    zwlr_virtual_pointer_v1_frame(vptr);
    sync_all();
}

/*! To X, Y of a window's surface. The geometry of the windows here starts
  at 10, 20 of the surface, as with shadows around it. */
static void move_in(Win *w, int x, int y)
{
    sync_all();
    move_to(w->x - 10 + x, w->y - 20 + y);
}

static uint32_t move_by(double dx, double dy)
{
    uint32_t t = now_ms();

    zwlr_virtual_pointer_v1_motion(vptr, t, wl_fixed_from_double(dx),
                                   wl_fixed_from_double(dy));
    zwlr_virtual_pointer_v1_frame(vptr);
    sync_all();
    return t;
}

static void press(uint32_t button, bool down)
{
    zwlr_virtual_pointer_v1_button(vptr, now_ms(), button, down);
    zwlr_virtual_pointer_v1_frame(vptr);
    sync_all();
}

static void key(uint32_t code, bool down)
{
    zwp_virtual_keyboard_v1_key(vkbd, now_ms(), code, down);
    if (xkb_state_update_key(xkb_state, code + 8,
                             down ? XKB_KEY_DOWN : XKB_KEY_UP))
        zwp_virtual_keyboard_v1_modifiers(vkbd,
            xkb_state_serialize_mods(xkb_state, XKB_STATE_MODS_DEPRESSED),
            xkb_state_serialize_mods(xkb_state, XKB_STATE_MODS_LATCHED),
            xkb_state_serialize_mods(xkb_state, XKB_STATE_MODS_LOCKED), 0);
    sync_all();
}

static void keyboard_open(void)
{
    struct xkb_rule_names names = { .layout = "us" };
    char *map;
    int fd = memfd_create("keymap", 0);
    size_t size;

    keymap = xkb_keymap_new_from_names(xkb_context_new(0), &names, 0);
    xkb_state = xkb_state_new(keymap);
    map = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    size = strlen(map) + 1;
    if (write(fd, map, size) != (ssize_t)size) exit(2);
    vkbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
        vkbd_manager, seat);
    zwp_virtual_keyboard_v1_keymap(vkbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                                   fd, size);
    free(map);
    close(fd);
}

/* windows and constraints */

/*! A window of W by H at X, Y, that has the focus. */
static void window(Win *w, int x, int y, int width, int height)
{
    memset(w, 0, sizeof(*w));
    w->next = windows;
    windows = w;
    w->surface = wl_compositor_create_surface(compositor);
    w->xdg = xdg_wm_base_get_xdg_surface(wm, w->surface);
    xdg_surface_add_listener(w->xdg, &xdg_listener, w);
    w->top = xdg_surface_get_toplevel(w->xdg);
    wl_surface_commit(w->surface);
    WAIT(w->configured);
    xdg_surface_set_window_geometry(w->xdg, 10, 20, width, height);
    show(w->surface, width + 20, height + 40);
    WAIT(w->states & LUMEN_STATE_V1_STATE_FOCUSED);
    lumen_state_v1_move_resize(state, w->surface, x, y, width, height);
    WAIT(w->x == x);
}

static void window_free(Win *w)
{
    Win **p;

    for (p = &windows; *p != w; p = &(*p)->next);
    *p = w->next;
    xdg_toplevel_destroy(w->top);
    xdg_surface_destroy(w->xdg);
    wl_surface_destroy(w->surface);
}

static struct wl_region *region(int x, int y, int w, int h)
{
    struct wl_region *r = wl_compositor_create_region(compositor);

    wl_region_add(r, x, y, w, h);
    return r;
}

static void lock(Hold *h, struct wl_surface *s, struct wl_region *r,
                 uint32_t lifetime)
{
    memset(h, 0, sizeof(*h));
    h->lock = zwp_pointer_constraints_v1_lock_pointer(constraints, s,
        pointer, r, lifetime);
    zwp_locked_pointer_v1_add_listener(h->lock, &lock_listener, h);
    if (r) wl_region_destroy(r);
    sync_all();
}

static void confine(Hold *h, struct wl_surface *s, struct wl_region *r)
{
    memset(h, 0, sizeof(*h));
    h->confine = zwp_pointer_constraints_v1_confine_pointer(constraints, s,
        pointer, r, PERSISTENT);
    zwp_confined_pointer_v1_add_listener(h->confine, &confine_listener, h);
    if (r) wl_region_destroy(r);
    sync_all();
}

static void unhold(Hold *h)
{
    if (h->lock) zwp_locked_pointer_v1_destroy(h->lock);
    if (h->confine) zwp_confined_pointer_v1_destroy(h->confine);
    memset(h, 0, sizeof(*h));
    sync_all();
}

static bool at(double x, double y)
{
    return px > x - 1.01 && px < x + 1.01 && py > y - 1.01 && py < y + 1.01;
}

static bool on(const Hold *h) { return h->on == h->off + 1; }

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
#define BIND(var, interface, v) \
    if (!strcmp(i, interface.name)) \
        var = wl_registry_bind(r, name, &interface, v)
    BIND(compositor, wl_compositor_interface, 4);
    BIND(subcompositor, wl_subcompositor_interface, 1);
    BIND(shm, wl_shm_interface, 1);
    BIND(seat, wl_seat_interface, 3);
    BIND(wm, xdg_wm_base_interface, 2);
    BIND(relative_manager, zwp_relative_pointer_manager_v1_interface, 1);
    BIND(constraints, zwp_pointer_constraints_v1_interface, 1);
    BIND(vptr_manager, zwlr_virtual_pointer_manager_v1_interface, 1);
    BIND(vkbd_manager, zwp_virtual_keyboard_manager_v1_interface, 1);
    BIND(state, lumen_state_v1_interface, 1);
#undef BIND
}
static void global_remove(void *data, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static bool client_open(void)
{
    if (!(dpy = wl_display_connect(NULL))) return false;
    wl_registry_add_listener(wl_display_get_registry(dpy),
                             &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!compositor || !subcompositor || !shm || !seat || !wm ||
        !vptr_manager || !vkbd_manager || !state)
        return false;
    xdg_wm_base_add_listener(wm, &wm_listener, NULL);
    lumen_state_v1_add_listener(state, &state_listener, NULL);
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(
        vptr_manager, seat);
    pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(pointer, &pointer_listener, NULL);
    sync_all();
    return true;
}

static int die(void)
{
    Win w;
    Hold h;

    if (!client_open()) return 2;
    window(&w, 300, 300, 200, 200);
    move_in(&w, 100, 100);
    lock(&h, w.surface, NULL, PERSISTENT);
    zwp_locked_pointer_v1_set_cursor_position_hint(h.lock,
        wl_fixed_from_int(50), wl_fixed_from_int(50));
    wl_surface_commit(w.surface);
    WAIT(on(&h));
    _exit(on(&h) ? 0 : 1);
}

static void test_relative(Win *a)
{
    uint32_t t;

    move_in(a, 100, 100);
    WAIT(over == a->surface);
    rel_events = 0;
    rel_dx = rel_dy = raw_dx = raw_dy = 0;
    t = move_by(5.5, -3);
    ok(rel_events == 1 && rel_dx == 5.5 && rel_dy == -3 && raw_dx == 5.5 &&
       raw_dy == -3, "relative motion reaches the client under the pointer");
    ok(rel_time == (uint64_t)t * 1000, "its time is in microseconds");
    ok(at(105.5, 97), "and the pointer moves");
    /* a press of Lumen's own, that a drag may follow */
    key(KEY_LEFTALT, true);
    press(BTN_LEFT, true);
    move_by(1, 0);
    press(BTN_LEFT, false);
    key(KEY_LEFTALT, false);
    ok(rel_events == 1, "no relative motion during a press for Lumen");
    lumen_state_v1_keyboard_move(state, a->surface);
    WAIT(!over);
    move_by(4, 4);
    ok(!over && rel_events == 1,
       "no relative motion while Lumen has the pointer");
    key(KEY_ESC, true);
    key(KEY_ESC, false);
    WAIT(over == a->surface);

    /* tablets, and the pointers of virtual machines */
    move_in(a, 100, 100);
    rel_events = 0;
    rel_dx = rel_dy = 0;
    move_in(a, 130, 90);
    ok(rel_events == 1 && rel_dx == 30 && rel_dy == -10,
       "absolute motion is told as relative motion too");
}

static void test_lock(Win *a)
{
    Hold h;
    int e, l, m;

    move_in(a, 100, 100);
    lock(&h, a->surface, region(200, 100, 50, 50), PERSISTENT);
    ok(!h.on, "a lock waits for the pointer to be in its region");
    move_in(a, 220, 120);
    ok(on(&h), "and begins when it gets there");

    e = enters; l = leaves; m = motions;
    rel_events = 0;
    rel_dx = 0;
    move_by(500, 0);
    move_by(-20, 0);
    ok(rel_events == 2 && rel_dx == 480,
       "a locked client hears relative motion");
    move_to(1, 1);
    move_to(a->x + 5, a->y + 5);
    ok(motions == m && enters == e && leaves == l,
       "the pointer stays where it is, also for absolute motion");
    rel_events = 0;
    rel_dx = rel_dy = 0;
    move_to(a->x + 25, a->y + 10);
    move_to(a->x + 25, a->y + 10);
    ok(rel_dx == 20 && rel_dy == 5,
       "which tells how far the device moved, not how far it is");
    presses = releases = axes = 0;
    press(BTN_LEFT, true);
    press(BTN_LEFT, false);
    zwlr_virtual_pointer_v1_axis(vptr, now_ms(), 0, wl_fixed_from_int(10));
    zwlr_virtual_pointer_v1_frame(vptr);
    sync_all();
    ok(presses == 1 && releases == 1 && axes == 1,
       "buttons and the wheel reach a locked client");
    ok(h.on == 1 && !h.off && enters == e && leaves == l,
       "and don't interrupt the lock");

    zwp_locked_pointer_v1_set_cursor_position_hint(h.lock,
        wl_fixed_from_int(60), wl_fixed_from_int(70));
    wl_surface_commit(a->surface);
    unhold(&h);
    ok(at(60, 70) && over == a->surface,
       "unlocking puts the pointer where the client says");

    lock(&h, a->surface, NULL, PERSISTENT);
    ok(on(&h), "a lock without a region begins at once");
    zwp_locked_pointer_v1_set_cursor_position_hint(h.lock,
        wl_fixed_from_int(5000), wl_fixed_from_int(70));
    wl_surface_commit(a->surface);
    unhold(&h);
    move_by(1, 0);
    ok(at(61, 70), "but not outside its surface");
}

static void test_confine(Win *a)
{
    struct wl_region *r;
    struct wl_surface *sub;
    struct wl_subsurface *role;
    Hold h;
    int l;

    /* an L: across the top and down the left */
    r = region(50, 50, 200, 40);
    wl_region_add(r, 50, 90, 40, 100);
    move_in(a, 240, 60);
    confine(&h, a->surface, r);
    ok(on(&h), "a confinement begins");
    l = leaves;
    move_by(900, 5);
    ok(over == a->surface && px >= 249 && px < 250,
       "the pointer stays in its region");
    move_in(a, 230, 180);
    ok(py < 90, "in the corner of an L too");
    move_in(a, 70, 60);
    move_in(a, 70, 180);
    ok(at(70, 180), "and moves from one of its rectangles to another");
    move_by(0, 900);
    ok(py >= 189 && py < 190 && leaves == l, "to its end");

    rel_events = 0;
    r = region(100, 100, 20, 20);
    zwp_confined_pointer_v1_set_region(h.confine, r);
    wl_region_destroy(r);
    sync_all();
    ok(py >= 189, "a new region waits for the surface's commit");
    wl_surface_commit(a->surface);
    sync_all();
    ok(px >= 100 && px < 120 && py >= 100 && py < 120 && !rel_events && on(&h),
       "which moves the pointer into it, with no relative motion");
    press(BTN_LEFT, true);
    press(BTN_LEFT, false);
    ok(h.on == 1 && !h.off, "a click doesn't end it");
    unhold(&h);
    move_in(a, 200, 200);
    ok(at(200, 200), "the pointer is free after it");

    /* a slit one pixel wide, where wlr_region_confine() of wlroots 0.18
       never comes back from this very motion */
    {
        static const int slit[][4] = {
            { 15, 28, 11, 14 }, { 29, 24, 2, 3 }, { 29, 18, 2, 6 },
            { 15, 18, 13, 6 }, { 15, 17, 23, 1 }, { 29, 12, 2, 5 },
            { 15, 12, 13, 5 }, { 29, 11, 2, 1 }
        };

        r = wl_compositor_create_region(compositor);
        for (int i = 0; i < 8; ++i)
            wl_region_add(r, slit[i][0], slit[i][1], slit[i][2], slit[i][3]);
        move_in(a, 30, 18);
        move_by(149 / 256.0, 121 / 256.0);
        confine(&h, a->surface, r);
        ok(on(&h), "a region with a slit confines");
        move_by(-594 / 256.0, -535 / 256.0);
        ok(over == a->surface && px >= 15 && px < 31 && py >= 11 && py < 19,
           "and the pointer slides along it");
        unhold(&h);
    }

    /* a subsurface, off its window's corner */
    sub = wl_compositor_create_surface(compositor);
    role = wl_subcompositor_get_subsurface(subcompositor, sub, a->surface);
    wl_subsurface_set_position(role, 150, 150);
    wl_subsurface_set_desync(role);
    show(sub, 80, 60);
    wl_surface_commit(a->surface);
    sync_all();
    move_in(a, 160, 160);
    WAIT(over == sub);
    confine(&h, sub, NULL);
    ok(on(&h), "a subsurface of the focused window can confine");
    move_by(-900, -900);
    ok(over == sub && at(0, 0), "to its own top left");
    move_by(900, 900);
    ok(over == sub && at(79.5, 59.5), "and bottom right");
    /* the surface goes first, and then what held it */
    wl_subsurface_destroy(role);
    wl_surface_destroy(sub);
    sync_all();
    unhold(&h);
    move_in(a, 200, 200);
    ok(over == a->surface && at(200, 200),
       "a confinement goes with its surface");
}

static void test_core(Win *a, Win *b)
{
    Hold h;
    int m;

    lumen_state_v1_activate(state, a->surface);
    WAIT(a->states & LUMEN_STATE_V1_STATE_FOCUSED);
    move_in(a, 100, 100);
    lock(&h, a->surface, NULL, PERSISTENT);
    /* used only where the client gives the pointer back itself */
    zwp_locked_pointer_v1_set_cursor_position_hint(h.lock,
        wl_fixed_from_int(30), wl_fixed_from_int(30));
    wl_surface_commit(a->surface);
    WAIT(on(&h));

    key(KEY_LEFTALT, true);
    key(KEY_TAB, true);
    key(KEY_TAB, false);
    WAIT(h.off == 1);
    ok(h.off == 1, "switching windows with the keys ends a lock");
    key(KEY_LEFTALT, false);
    WAIT(b->states & LUMEN_STATE_V1_STATE_FOCUSED);
    ok((b->states & LUMEN_STATE_V1_STATE_FOCUSED) && h.on == 1,
       "and another window gets the focus, with the pointer free");
    m = motions;
    move_by(1, 0);
    ok(motions == m + 1 && at(101, 100), "from where it was");
    lumen_state_v1_activate(state, a->surface);
    WAIT(h.on == 2);
    ok(on(&h) && h.on == 2, "the lock comes back with the focus");

    lumen_state_v1_desktop(state, 1);
    WAIT(h.off == 2 && desktop == 1);
    ok(h.off == 2, "another desktop ends it");
    lumen_state_v1_desktop(state, 0);
    WAIT(h.on == 3);
    ok(on(&h) && h.on == 3, "and it comes back with its own");

    lumen_state_v1_keyboard_move(state, a->surface);
    WAIT(h.off == 3);
    ok(h.off == 3, "moving the window ends it");
    key(KEY_ESC, true);
    key(KEY_ESC, false);
    WAIT(h.on == 4);
    ok(on(&h) && h.on == 4, "until the window is let go");

    {
        /* Alt and the left button drag the window by its frame's binding */
        int x = a->x, y = a->y;

        key(KEY_LEFTALT, true);
        press(BTN_LEFT, true);
        for (int i = 0; i < 10; ++i) move_by(3, 2);
        press(BTN_LEFT, false);
        key(KEY_LEFTALT, false);
        WAIT(h.on == 5);
        ok(h.off == 4 && a->x == x + 30 && a->y == y + 20,
           "a locked window can be dragged with the pointer");
        ok(on(&h) && h.on == 5, "and is locked again after");
    }

    lumen_state_v1_set_state(state, a->surface, LUMEN_STATE_V1_STATE_ICONIC,
                             LUMEN_STATE_V1_ACTION_ADD);
    WAIT(h.off == 5);
    ok(h.off == 5, "minimizing the window ends it");
    lumen_state_v1_activate(state, a->surface);
    WAIT(h.on == 6);
    ok(on(&h), "and it comes back with the window");
    unhold(&h);

    lock(&h, a->surface, NULL, ONESHOT);
    ok(on(&h), "a oneshot lock begins");
    lumen_state_v1_activate(state, b->surface);
    WAIT(h.off == 1);
    lumen_state_v1_activate(state, a->surface);
    WAIT(a->states & LUMEN_STATE_V1_STATE_FOCUSED);
    move_by(1, 0);
    ok(h.on == 1 && h.off == 1, "and doesn't come back");
    unhold(&h);
}

static void test_deaths(Win *a, const char *self)
{
    struct wl_pointer *p;
    Win w;
    Hold h;
    pid_t child;
    int status = -1;

    /* the window goes before the lock */
    window(&w, 300, 300, 200, 200);
    move_in(&w, 100, 100);
    lock(&h, w.surface, NULL, PERSISTENT);
    ok(on(&h), "a new window locks the pointer");
    zwp_locked_pointer_v1_set_cursor_position_hint(h.lock,
        wl_fixed_from_int(50), wl_fixed_from_int(50));
    wl_surface_commit(w.surface);
    window_free(&w);
    sync_all();
    unhold(&h);

    /* unmapped, and shown again */
    window(&w, 300, 300, 200, 200);
    move_in(&w, 100, 100);
    lock(&h, w.surface, NULL, PERSISTENT);
    wl_surface_attach(w.surface, NULL, 0, 0);
    wl_surface_commit(w.surface);
    WAIT(h.off == 1);
    ok(h.on == 1 && h.off == 1, "hiding the window unlocks it");
    /* the pointer goes before the lock */
    p = pointer;
    pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(pointer, &pointer_listener, NULL);
    wl_pointer_release(p);
    sync_all();
    window_free(&w);
    unhold(&h);

    wl_display_flush(dpy);
    if (!(child = fork())) {
        execl(self, self, "--die", NULL);
        _exit(127);
    }
    waitpid(child, &status, 0);
    ok(WIFEXITED(status) && WEXITSTATUS(status) == 0,
       "a client goes away with the pointer locked");
    lumen_state_v1_activate(state, a->surface);
    move_in(a, 100, 100);
    WAIT(over == a->surface);
    move_by(10, 10);
    ok(at(110, 110), "and the pointer is free");
}

/*! Lumen's menu and window switcher go away under the pointer. */
static void test_own(Win *a, Win *b)
{
    const char *env = getenv("LUMEN_PID");
    pid_t pid = env ? atoi(env) : 0;

    lumen_state_v1_activate(state, a->surface);
    WAIT(a->states & LUMEN_STATE_V1_STATE_FOCUSED);
    for (int i = 0; i < 12; ++i) {
        key(KEY_LEFTALT, true);
        key(KEY_SPACE, true);
        key(KEY_SPACE, false);
        key(KEY_LEFTALT, false);
        move_to(a->x + 30, a->y + 5 + i * 10);
        key(KEY_ESC, true);
        key(KEY_ESC, false);
        /* longer than an entry waits to open its submenu */
        usleep(120000);
        sync_all();
    }
    move_in(a, 200, 200);
    WAIT(over == a->surface);
    ok(over == a->surface,
       "a menu closes wherever the pointer is on it");

    if (pid <= 0) return;
    key(KEY_LEFTALT, true);
    key(KEY_TAB, true);
    key(KEY_TAB, false);
    WAIT(!over);
    kill(pid, SIGUSR2);
    WAIT(over == a->surface);
    ok(over == a->surface && a->states & LUMEN_STATE_V1_STATE_FOCUSED,
       "reading the configuration again cancels the window switcher");
    key(KEY_LEFTALT, false);
    key(KEY_LEFTALT, true);
    key(KEY_TAB, true);
    key(KEY_TAB, false);
    key(KEY_LEFTALT, false);
    WAIT(b->states & LUMEN_STATE_V1_STATE_FOCUSED);
    ok(b->states & LUMEN_STATE_V1_STATE_FOCUSED, "which works after it");
}

/* A client that draws its own title bar and borders asks to be dragged by
   them: letting go of the button ends it, and the next drag is as good. */
static void test_client_drag(Win *a)
{
    int i, x, y, w, h;

    for (i = 0; i < 2; ++i) {
        sync_all();
        x = a->x; y = a->y;
        move_in(a, 50, 20);
        press(BTN_LEFT, true);
        sync_all();
        xdg_toplevel_move(a->top, seat, press_serial);
        sync_all();
        move_by(40, 30);
        sync_all();
        ok(a->x != x && a->y != y, "a client's title bar drags it");
        press(BTN_LEFT, false);
        sync_all();
        x = a->x; y = a->y;
        move_by(60, 50);
        sync_all();
        ok(a->x == x && a->y == y, "it stays where it was let go");
    }
    w = a->w; h = a->h;
    move_in(a, w - 2, h - 2);
    press(BTN_LEFT, true);
    sync_all();
    xdg_toplevel_resize(a->top, seat, press_serial,
                        XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT);
    sync_all();
    move_by(40, 30);
    press(BTN_LEFT, false);
    sync_all();
    x = a->x; y = a->y;
    move_by(50, 50);
    press(BTN_LEFT, true);
    press(BTN_LEFT, false);
    /* it has the pointer again */
    i = motions;
    move_in(a, 30, 30);
    move_by(5, 5);
    sync_all();
    ok(motions > i, "and a border let go gives the pointer back");
    /* asked when the button is up already */
    x = a->x; y = a->y;
    press(BTN_LEFT, true);
    press(BTN_LEFT, false);
    sync_all();
    xdg_toplevel_move(a->top, seat, press_serial);
    sync_all();
    move_by(20, 20);
    sync_all();
    ok(a->x == x && a->y == y, "asked too late, it is not dragged");
}

/* A button down in a client keeps the pointer there until it is up, wherever
   that is: or it would never hear of it, and miss the next click. */
static void test_held(Win *a, Win *b)
{
    int l, m, p, r;

    move_in(a, 50, 200);
    sync_all();
    l = leaves; p = presses; r = releases;
    press(BTN_LEFT, true);
    m = motions;
    move_in(a, 50, a->h + 60);
    sync_all();
    ok(presses == p + 1 && over == a->surface && leaves == l && motions > m,
       "a button held keeps the pointer in its client");
    ok(px == 50 && py == a->h + 60, "which hears where it is, outside it");
    move_in(b, 40, 200);
    sync_all();
    ok(over == a->surface && leaves == l, "over another client too");
    press(BTN_LEFT, false);
    sync_all();
    ok(releases == r + 1, "it hears the button go up");
    ok(over == b->surface && leaves == l + 1, "and then the other one has it");
}

int main(int argc, char **argv)
{
    Win a, b;

    if (argc > 1) return die();
    if (!client_open()) {
        printf("Bail out! no compositor, or a global is missing\n");
        return 2;
    }
    keyboard_open();
    ok(relative_manager && constraints, "the globals are there");
    if (failed) {
        printf("1..%d\n", tests);
        return 1;
    }
    zwp_relative_pointer_v1_add_listener(
        zwp_relative_pointer_manager_v1_get_relative_pointer(
            relative_manager, pointer), &rel_listener, NULL);

    window(&b, 700, 100, 300, 300);
    window(&a, 100, 100, 400, 300);
    test_relative(&a);
    test_lock(&a);
    test_confine(&a);
    test_core(&a, &b);
    test_deaths(&a, argv[0]);
    test_own(&a, &b);
    test_client_drag(&a);
    test_held(&a, &b);
    window_free(&a);
    window_free(&b);
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
