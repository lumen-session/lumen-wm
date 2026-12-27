/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Whether somebody is there: ext-idle-notify, idle-inhibit and monitors that
   are turned off to save power. Runs against a Lumen with two monitors.
   Prints TAP.

   idle           on headless outputs
   idle seat      with fake-seat.so: a real keyboard, other consoles, and a
                  monitor that refuses to come on */

#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ext-idle-notify-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "lumen-state-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define MOD_ALT (1 << 3)

#define MAX 4
#define IDLE 300                /* ms */

static struct wl_display *dpy;
static struct wl_registry *registry;
static struct wl_compositor *compositor;
static struct wl_subcompositor *subcompositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct xdg_wm_base *wm;
static struct ext_idle_notifier_v1 *notifier;
static struct zwp_idle_inhibit_manager_v1 *inhibit;
static struct zwlr_output_power_manager_v1 *powers;
static struct ext_session_lock_manager_v1 *locks;
static struct zwlr_screencopy_manager_v1 *screencopy;
static struct zwp_virtual_keyboard_manager_v1 *vkbds;
static struct zwlr_virtual_pointer_manager_v1 *vptrs;
static struct lumen_state_v1 *state;
static struct zwp_virtual_keyboard_v1 *vkbd;
static struct zwlr_virtual_pointer_v1 *vptr;
static int fake = -1;           /* the socket of fake-seat.so */
static int tests, failed;

typedef struct {
    uint32_t name;
    struct wl_output *wl;
    struct zwlr_output_power_v1 *power;
    int mode;                   /* -1: not told */
    bool failed;
} Out;
static Out outs[MAX];

static bool idle;
static int changes;             /* idled and resumed */

static struct wl_surface *surface;
static struct xdg_surface *xdg;
static struct xdg_toplevel *top;
static int width, height, frames;
static bool configured, animate, state_done;
static int fx, fy, fw, fh;      /* the window's frame */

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

#define WAIT_MS(cond, ms) ({                                \
    uint64_t end_ = now_ms() + (ms);                        \
    while (!(cond) && now_ms() < end_) pump();              \
    (cond); })
#define WAIT(cond) WAIT_MS(cond, 3000)

static void settle(void)
{
    /* some of it Lumen does from an idle callback */
    for (int i = 0; i < 3; ++i) wl_display_roundtrip(dpy);
}

/* listeners */

static void power_mode(void *d, struct zwlr_output_power_v1 *p, uint32_t mode)
{
    ((Out*)d)->mode = mode;
}
static void power_failed(void *d, struct zwlr_output_power_v1 *p)
{
    ((Out*)d)->failed = true;
}
static const struct zwlr_output_power_v1_listener power_listener = {
    power_mode, power_failed
};

static void global(void *d, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
#define BIND(field, iface, v) \
    if (!strcmp(i, iface.name)) field = wl_registry_bind(r, name, &iface, v)
    BIND(compositor, wl_compositor_interface, 4);
    BIND(subcompositor, wl_subcompositor_interface, 1);
    BIND(shm, wl_shm_interface, 1);
    BIND(seat, wl_seat_interface, 1);
    BIND(wm, xdg_wm_base_interface, 1);
    BIND(notifier, ext_idle_notifier_v1_interface, 1);
    BIND(inhibit, zwp_idle_inhibit_manager_v1_interface, 1);
    BIND(powers, zwlr_output_power_manager_v1_interface, 1);
    BIND(locks, ext_session_lock_manager_v1_interface, 1);
    BIND(screencopy, zwlr_screencopy_manager_v1_interface, 1);
    BIND(vkbds, zwp_virtual_keyboard_manager_v1_interface, 1);
    BIND(vptrs, zwlr_virtual_pointer_manager_v1_interface, 1);
    BIND(state, lumen_state_v1_interface, 1);
#undef BIND
    if (!strcmp(i, wl_output_interface.name))
        for (int o = 0; o < MAX; ++o)
            if (!outs[o].wl) {
                outs[o].name = name;
                outs[o].mode = -1;
                outs[o].wl = wl_registry_bind(r, name, &wl_output_interface,
                                              1);
                break;
            }
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name)
{
    for (int o = 0; o < MAX; ++o)
        if (outs[o].wl && outs[o].name == name) {
            if (outs[o].power) zwlr_output_power_v1_destroy(outs[o].power);
            wl_output_destroy(outs[o].wl);
            memset(&outs[o], 0, sizeof(Out));
        }
}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static void idled(void *d, struct ext_idle_notification_v1 *n)
{
    idle = true;
    ++changes;
}
static void resumed(void *d, struct ext_idle_notification_v1 *n)
{
    idle = false;
    ++changes;
}
static const struct ext_idle_notification_v1_listener idle_listener = {
    idled, resumed
};

static void ping(void *d, struct xdg_wm_base *b, uint32_t serial)
{
    xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wm_listener = { ping };

static void st_five(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                    int32_t w, int32_t h) {}
static void st_two(void *d, struct lumen_state_v1 *s, uint32_t a, uint32_t b)
{
}
static void st_one(void *d, struct lumen_state_v1 *s, uint32_t a) {}
static void st_window(void *d, struct lumen_state_v1 *s,
                      struct wl_surface *w, uint32_t states, int32_t desk,
                      int32_t stack, const char *title) {}
static void st_frame(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                     int32_t w, int32_t h)
{
    fx = x; fy = y; fw = w; fh = h;
}
static void st_done(void *d, struct lumen_state_v1 *s) { state_done = true; }
static const struct lumen_state_v1_listener state_listener = {
    st_five, st_five, st_two, st_one, st_one, st_window, st_frame, st_five,
    st_done
};

static void refresh(void)
{
    state_done = false;
    lumen_state_v1_refresh(state);
    WAIT(state_done);
}

/* the window */

static struct wl_buffer *buffer_new(int w, int h, int stride, uint32_t format,
                                    uint32_t **data)
{
    int fd = memfd_create("idle", 0);
    struct wl_shm_pool *pool;
    struct wl_buffer *b;

    if (fd < 0 || ftruncate(fd, stride * h) < 0) exit(2);
    *data = mmap(NULL, stride * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    pool = wl_shm_create_pool(shm, fd, stride * h);
    b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

static void paint(struct wl_surface *s, int w, int h, uint32_t color)
{
    uint32_t *data;
    struct wl_buffer *b = buffer_new(w, h, w * 4, WL_SHM_FORMAT_XRGB8888,
                                     &data);

    for (int i = 0; i < w * h; ++i) data[i] = color;
    munmap(data, w * h * 4);
    wl_surface_attach(s, b, 0, 0);
    wl_surface_damage(s, 0, 0, w, h);
    wl_surface_commit(s);
    wl_buffer_destroy(b);
}

static void draw(void);
static void frame_done(void *d, struct wl_callback *c, uint32_t t)
{
    wl_callback_destroy(c);
    ++frames;
    if (animate) draw();
}
static const struct wl_callback_listener frame_listener = { frame_done };

static void draw(void)
{
    wl_callback_add_listener(wl_surface_frame(surface), &frame_listener, NULL);
    paint(surface, width, height, 0xffc02020 + frames % 2);
}

static void xdg_configure(void *d, struct xdg_surface *x, uint32_t serial)
{
    xdg_surface_ack_configure(x, serial);
    if (!configured) paint(surface, width, height, 0xffc02020);
    configured = true;
}
static const struct xdg_surface_listener xdg_listener = { xdg_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w,
                          int32_t h, struct wl_array *states)
{
    if (w) width = w;
    if (h) height = h;
}
static void top_close(void *d, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener top_listener = {
    top_configure, top_close
};

static void window(void)
{
    width = 300;
    height = 200;
    surface = wl_compositor_create_surface(compositor);
    xdg = xdg_wm_base_get_xdg_surface(wm, surface);
    xdg_surface_add_listener(xdg, &xdg_listener, NULL);
    top = xdg_surface_get_toplevel(xdg);
    xdg_toplevel_add_listener(top, &top_listener, NULL);
    wl_surface_commit(surface);
    WAIT(configured);
    settle();
}

/* input */

static void keyboard_new(void)
{
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *map = xkb_keymap_new_from_names(ctx, NULL, 0);
    char *text = xkb_keymap_get_as_string(map, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t size = strlen(text) + 1;
    int fd = memfd_create("keymap", 0);

    if (write(fd, text, size) != (ssize_t)size) exit(2);
    vkbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(vkbds,
                                                                   seat);
    zwp_virtual_keyboard_v1_keymap(vkbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                                   fd, size);
    wl_display_roundtrip(dpy);
    close(fd);
    free(text);
    xkb_keymap_unref(map);
    xkb_context_unref(ctx);
}

static void tap(void)
{
    zwp_virtual_keyboard_v1_key(vkbd, now_ms(), KEY_A, 1);
    zwp_virtual_keyboard_v1_key(vkbd, now_ms(), KEY_A, 0);
    settle();
}

static void move_by(int dx, int dy)
{
    zwlr_virtual_pointer_v1_motion(vptr, now_ms(), wl_fixed_from_int(dx),
                                   wl_fixed_from_int(dy));
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

static void click(void)
{
    zwlr_virtual_pointer_v1_button(vptr, now_ms(), BTN_SIDE, 1);
    zwlr_virtual_pointer_v1_button(vptr, now_ms(), BTN_SIDE, 0);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

static void scroll(void)
{
    zwlr_virtual_pointer_v1_axis_discrete(vptr, now_ms(),
                                          WL_POINTER_AXIS_HORIZONTAL_SCROLL,
                                          wl_fixed_from_int(10), 1);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

/*! Asks fake-seat.so for something. */
static int ask(const char *what)
{
    char text[32];
    ssize_t n;

    if (send(fake, what, strlen(what), MSG_NOSIGNAL) < 0 ||
        (n = recv(fake, text, sizeof(text) - 1, 0)) <= 0)
    {
        printf("Bail out! nobody answers to \"%s\"\n", what);
        exit(2);
    }
    text[n] = '\0';
    settle();
    return atoi(text);
}

/* the monitors' power */

static void power_get(void)
{
    for (int i = 0; i < MAX; ++i)
        if (outs[i].wl && !outs[i].power) {
            outs[i].power =
                zwlr_output_power_manager_v1_get_output_power(powers,
                                                              outs[i].wl);
            zwlr_output_power_v1_add_listener(outs[i].power, &power_listener,
                                              &outs[i]);
        }
    settle();
}

static void power_drop(void)
{
    for (int i = 0; i < MAX; ++i) {
        if (outs[i].power) zwlr_output_power_v1_destroy(outs[i].power);
        outs[i].power = NULL;
        outs[i].mode = -1;
    }
    settle();
}

static int count(void)
{
    int n = 0;

    for (int i = 0; i < MAX; ++i) n += outs[i].wl != NULL;
    return n;
}

/*! Whether all the monitors are on, or off. */
static bool all(int mode)
{
    for (int i = 0; i < MAX; ++i)
        if (outs[i].wl && outs[i].mode != mode) return false;
    return count();
}

static void off(void)
{
    for (int i = 0; i < MAX; ++i)
        if (outs[i].power)
            zwlr_output_power_v1_set_mode(outs[i].power,
                                          ZWLR_OUTPUT_POWER_V1_MODE_OFF);
    settle();
    WAIT(all(0));
}

/* what a monitor shows */

static struct { struct wl_buffer *b; uint32_t *data; int w, h, stride; } shot;
static int shot_state;

static void copy_buffer(void *d, struct zwlr_screencopy_frame_v1 *f,
                        uint32_t format, uint32_t w, uint32_t h, uint32_t s)
{
    shot.b = buffer_new(w, h, s, format, &shot.data);
    shot.w = w;
    shot.h = h;
    shot.stride = s;
    zwlr_screencopy_frame_v1_copy(f, shot.b);
}
static void copy_flags(void *d, struct zwlr_screencopy_frame_v1 *f,
                       uint32_t flags) {}
static void copy_ready(void *d, struct zwlr_screencopy_frame_v1 *f,
                       uint32_t hi, uint32_t lo, uint32_t nsec)
{
    shot_state = 1;
}
static void copy_failed(void *d, struct zwlr_screencopy_frame_v1 *f)
{
    shot_state = -1;
}
static const struct zwlr_screencopy_frame_v1_listener copy_listener = {
    copy_buffer, copy_flags, copy_ready, copy_failed
};

/* more than the pointer's own cursor, that may show over the lock */
#define SOME (32 * 32)

/*! Pixels that aren't black on a monitor. */
static int lit(int o)
{
    struct zwlr_screencopy_frame_v1 *f =
        zwlr_screencopy_manager_v1_capture_output(screencopy, 0, outs[o].wl);
    int n = 1 << 30;

    shot_state = 0;
    zwlr_screencopy_frame_v1_add_listener(f, &copy_listener, NULL);
    if (WAIT(shot_state) && shot_state > 0) {
        n = 0;
        for (int y = 0; y < shot.h; ++y)
            for (int x = 0; x < shot.w; ++x)
                n += (shot.data[y * (shot.stride / 4) + x] & 0xffffff) != 0;
        munmap(shot.data, shot.stride * shot.h);
        wl_buffer_destroy(shot.b);
    }
    zwlr_screencopy_frame_v1_destroy(f);
    return n;
}

/* the lock */

static bool locked;
static void lock_locked(void *d, struct ext_session_lock_v1 *l)
{
    locked = true;
}
static void lock_finished(void *d, struct ext_session_lock_v1 *l) {}
static const struct ext_session_lock_v1_listener lock_listener = {
    lock_locked, lock_finished
};

static struct ext_session_lock_v1 *lock(void)
{
    struct ext_session_lock_v1 *l = ext_session_lock_manager_v1_lock(locks);

    locked = false;
    ext_session_lock_v1_add_listener(l, &lock_listener, NULL);
    WAIT(locked);
    return l;
}

/* the tests */

static void notified(void)
{
    static const struct { void (*f)(void); const char *what; } input[] = {
        { tap, "a key" }, { click, "a button" }, { scroll, "the wheel" }
    };
    struct ext_session_lock_v1 *l;
    char text[80];

    ok(WAIT(idle), "it tells that nobody touched anything for a time");
    move_by(3, 3);
    ok(WAIT_MS(!idle, 200), "moving the pointer ends that");
    ok(WAIT(idle), "and the time starts again");
    for (int i = 0; i < 3; ++i) {
        input[i].f();
        snprintf(text, sizeof(text), "%s ends it too", input[i].what);
        ok(WAIT_MS(!idle, 200) && WAIT(idle), text);
    }
    changes = 0;
    lumen_state_v1_move_resize(state, surface, 30, 40, 400, 300);
    WAIT_MS(false, 500);
    ok(idle && !changes, "a window that moves by itself does not");

    l = lock();
    ok(locked && WAIT(idle), "locked, it tells the same");
    tap();
    ok(WAIT_MS(!idle, 200) && WAIT(idle), "a key ends it while locked");
    move_by(-3, -3);
    ok(WAIT_MS(!idle, 200) && WAIT(idle), "and so does the pointer");
    ext_session_lock_v1_unlock_and_destroy(l);
    settle();
}

static void inhibited(void)
{
    struct zwp_idle_inhibitor_v1 *i;
    struct ext_session_lock_v1 *l;
    struct wl_surface *video;
    struct wl_subsurface *sub;

    i = zwp_idle_inhibit_manager_v1_create_inhibitor(inhibit, surface);
    ok(WAIT(!idle), "a window that asks holds it back");
    changes = 0;
    WAIT_MS(false, 1500);
    ok(!changes, "for as long as it shows");
    lumen_state_v1_set_state(state, surface, LUMEN_STATE_V1_STATE_ICONIC, 1);
    ok(WAIT(idle), "not while it is minimized");
    lumen_state_v1_set_state(state, surface, LUMEN_STATE_V1_STATE_ICONIC, 0);
    ok(WAIT(!idle), "again when it is back");
    lumen_state_v1_desktop(state, 1);
    ok(WAIT(idle), "not on another desktop");
    lumen_state_v1_desktop(state, 0);
    ok(WAIT(!idle), "again on its own");
    l = lock();
    ok(WAIT(idle), "not under the lock");
    ext_session_lock_v1_unlock_and_destroy(l);
    ok(WAIT(!idle), "again once unlocked");

    /* as players do: the picture is a surface of its own over the window */
    video = wl_compositor_create_surface(compositor);
    sub = wl_subcompositor_get_subsurface(subcompositor, video, surface);
    paint(video, width + 50, height + 50, 0xff20c020);
    wl_surface_commit(surface);
    settle();
    changes = 0;
    WAIT_MS(false, 1800);
    ok(!changes && !idle, "also covered by its own picture");
    wl_subsurface_destroy(sub);
    wl_surface_destroy(video);

    zwp_idle_inhibitor_v1_destroy(i);
    ok(WAIT(idle), "and not after it lets go");
}

static void power(void)
{
    struct ext_session_lock_v1 *l;
    int x, y, w, h, status = 1;

    power_get();
    ok(count() == 2 && all(1), "two monitors, that are on");
    refresh();
    x = fx; y = fy; w = fw; h = fh;
    animate = true;
    draw();
    ok(WAIT(frames > 10), "a window draws");

    off();
    ok(all(0), "they can be turned off");
    frames = 0;
    WAIT_MS(false, 2500);
    ok(all(0), "they stay off, whatever draws");
    ok(frames >= 1 && frames < 10, "what draws goes on, slowly");
    refresh();
    ok(count() == 2 && fx == x && fy == y && fw == w && fh == h,
       "monitors and windows keep their place");
    tap();
    ok(WAIT(all(1)), "a key turns them on");
    frames = 0;
    ok(WAIT(frames > 10), "and the window draws as before");
    refresh();
    ok(fx == x && fy == y && fw == w && fh == h, "where it was");
    off();
    move_by(5, 5);
    ok(WAIT(all(1)), "moving the pointer turns them on");

    off();
    for (int i = 0; i < 2; ++i)
        zwlr_output_power_v1_set_mode(outs[0].power,
                                      ZWLR_OUTPUT_POWER_V1_MODE_ON);
    WAIT(outs[0].mode == 1);
    WAIT_MS(false, 300);
    ok(outs[0].mode == 1 && outs[1].mode == 0, "one can be turned on alone");
    frames = 0;
    ok(WAIT(frames > 10), "and shows what is on it");
    click();
    ok(WAIT(all(1)), "a button turns on the other");

    /* the client that turned them off is gone; only one can have a monitor's
       power */
    power_drop();
    if (!fork()) {
        memset(outs, 0, sizeof(outs));
        dpy = wl_display_connect(NULL);
        registry = wl_display_get_registry(dpy);
        wl_registry_add_listener(registry, &registry_listener, NULL);
        settle();
        power_get();
        off();
        _exit(!all(0));
    }
    wait(&status);
    power_get();
    ok(!status && WAIT(all(0)), "another client turns them off and dies");
    WAIT_MS(false, 300);
    ok(all(0), "they stay off");
    tap();
    ok(WAIT(all(1)), "a key still turns them on");

    /* the lock */
    off();
    l = lock();
    ok(locked, "it locks while they are off");
    ok(all(0), "without turning them on");
    tap();
    ok(WAIT(all(1)), "a key turns them on, locked");
    WAIT_MS(false, 100);
    ok(lit(0) < SOME && lit(1) < SOME, "with the lock's cover on both");
    off();
    move_by(-5, -5);
    ok(WAIT(all(1)) && lit(0) < SOME && lit(1) < SOME,
       "and again, as they go off locked");
    ext_session_lock_v1_unlock_and_destroy(l);
    settle();
    WAIT_MS(false, 200);
    ok(lit(0) > SOME, "until it is unlocked");

    /* a window that is being resized as they go off, and does not draw */
    animate = false;
    WAIT_MS(false, 200);
    refresh();
    zwp_virtual_keyboard_v1_modifiers(vkbd, MOD_ALT, 0, 0, 0);
    zwlr_virtual_pointer_v1_motion_absolute(vptr, now_ms(), fx + fw - 20,
                                            fy + fh - 20, 2560, 720);
    zwlr_virtual_pointer_v1_frame(vptr);
    zwlr_virtual_pointer_v1_button(vptr, now_ms(), BTN_RIGHT, 1);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
    for (int i = 0; i < 5; ++i) move_by(12, 9);
    off();
    WAIT_MS(false, 300);
    ok(all(0), "they go off while a window is resized");
    zwlr_virtual_pointer_v1_button(vptr, now_ms(), BTN_RIGHT, 0);
    zwlr_virtual_pointer_v1_frame(vptr);
    zwp_virtual_keyboard_v1_modifiers(vkbd, 0, 0, 0, 0);
    settle();
    w = fw;
    refresh();
    ok(WAIT(all(1)) && fw > w, "and on as that ends");
    animate = true;
    frames = 0;
    draw();
    ok(WAIT(frames > 10), "and it goes on drawing");
}

/*! Monitors that seem unplugged while they are off. */
static void hotplug(void)
{
    int x, y;

    lumen_state_v1_move_resize(state, surface, 1500, 100, 400, 300);
    settle();
    refresh();
    x = fx; y = fy;
    ok(x >= 1280, "a window on the second monitor");
    off();
    lumen_state_v1_remove_output(state, outs[1].wl);
    /* asked before this client hears that it went */
    zwlr_output_power_v1_set_mode(outs[1].power, 0);
    zwlr_output_power_v1_set_mode(
        zwlr_output_power_manager_v1_get_output_power(powers, outs[1].wl), 0);
    ok(WAIT(count() == 1), "it goes away while they are off");
    WAIT_MS(false, 300);
    refresh();
    ok(fx == x && fy == y, "the window stays where it was");
    lumen_state_v1_add_output(state, 1280, 720);
    WAIT_MS(false, 700);
    ok(count() == 1 && all(0), "it is back, and stays off as the other");
    tap();
    ok(WAIT(count() == 2), "a key turns on both");
    power_get();
    refresh();
    ok(all(1) && fx == x && fy == y, "and the window is still there");

    off();
    lumen_state_v1_remove_output(state, outs[1].wl);
    WAIT(count() == 1);
    tap();
    WAIT_MS(false, 500);
    refresh();
    ok(all(1) && fx == x, "one that takes its time is waited for");
    lumen_state_v1_add_output(state, 1280, 720);
    ok(WAIT(count() == 2), "and comes on");
    power_get();
    refresh();
    ok(all(1) && fx == x && fy == y, "with its window");

    off();
    lumen_state_v1_remove_output(state, outs[1].wl);
    WAIT(count() == 1);
    tap();
    for (int i = 0; i < 25 && fx == x; ++i) {
        WAIT_MS(false, 200);
        refresh();
    }
    ok(fx < 1280, "one that is gone for good leaves it to the other");
}

static void real_seat(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };

    snprintf(a.sun_path, sizeof(a.sun_path), "%s/fake-seat",
             getenv("XDG_RUNTIME_DIR"));
    fake = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (connect(fake, (struct sockaddr*)&a, sizeof(a)) < 0) {
        printf("Bail out! no fake seat\n");
        exit(2);
    }
    power_get();
    ok(WAIT(idle), "nobody is there");
    ask("key 30 1");
    ok(WAIT_MS(!idle, 200), "a real key says somebody is");
    ask("key 30 0");
    off();
    ask("key 30 1");
    ask("key 30 0");
    ok(WAIT(all(1)), "and turns the monitors on");

    off();
    ask("active 0");
    WAIT_MS(false, 1300);
    ok(all(0), "another console shows while they are off");
    WAIT(idle);
    ask("active 1");
    ok(WAIT(all(1)), "coming back turns them on");
    ok(changes && !idle, "and is somebody there");
    animate = true;
    frames = 0;
    draw();
    ok(WAIT(frames > 10), "windows draw");

    ask("active 0");
    for (int i = 0; i < MAX; ++i)
        if (outs[i].power) zwlr_output_power_v1_set_mode(outs[i].power, 0);
    settle();
    ask("active 1");
    WAIT_MS(false, 300);
    ok(all(1), "they aren't turned off from another console");
    frames = 0;
    ok(WAIT(frames > 10), "and windows still draw");

    off();
    ask("refuse 1");
    ask("commits");
    for (int i = 0; i < 20; ++i) {
        ask("key 30 1");
        ask("key 30 0");
    }
    ok(all(0) && ask("commits") < 20, "a monitor refuses to come on");
    ask("refuse 0");
    ok(WAIT(all(1)), "it is tried again, without another key");

    off();
    ask("refuse 1");
    ask("key 30 1");
    ask("key 30 0");
    WAIT_MS(false, 8000);
    ask("commits");
    WAIT_MS(false, 1500);
    ok(all(0) && !ask("commits"), "but not for ever");
    ask("refuse 0");
    ask("key 30 1");
    ask("key 30 0");
    ok(WAIT(all(1)), "the next key turns it on");
}

int main(int argc, char **argv)
{
    if (!(dpy = wl_display_connect(NULL))) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        return 2;
    }
    registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    settle();
    ok(notifier && inhibit && powers, "it has the protocols");
    if (!notifier || !inhibit || !powers || !state || !locks) {
        printf("1..%d\n", tests);
        return 1;
    }
    xdg_wm_base_add_listener(wm, &wm_listener, NULL);
    lumen_state_v1_add_listener(state, &state_listener, NULL);
    keyboard_new();
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(vptrs,
                                                                  seat);
    window();
    ext_idle_notification_v1_add_listener(
        ext_idle_notifier_v1_get_idle_notification(notifier, IDLE, seat),
        &idle_listener, NULL);
    if (argc > 1)
        real_seat();
    else {
        notified();
        inhibited();
        power();
        hotplug();
    }
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
