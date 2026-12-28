/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   What a real seat has and headless outputs don't: other consoles to go to
   and come back from, and a session that can be lost. Runs against a Lumen
   with fake-seat.so. Prints TAP.

   seat us|es     Ctrl+Alt+F1 to F12, whatever has the keyboard, and what
                  happens while another console shows; the argument is the
                  layout Lumen runs with
   seat nested    without a session those keys are the client's
   seat held      leaves with a key down
   seat repeat F  leaves with a key held whose binding (Super+F7) repeats,
                  and adds a line to F each time
   seat refuse    the monitor takes nothing at first (FAKE_SEAT=refuse)
   seat lose X    has a window and then takes X away (see fake-seat.c); the
                  caller looks at how Lumen exits */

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
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ext-session-lock-v1-client-protocol.h"
#include "lumen-state-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define MOD_CTRL (1 << 2)
#define MOD_ALT  (1 << 3)

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct xdg_wm_base *wm;
static struct ext_session_lock_manager_v1 *locks;
static struct zwp_pointer_constraints_v1 *constraints;
static struct zwp_virtual_keyboard_manager_v1 *vkbds;
static struct zwlr_virtual_pointer_manager_v1 *vptrs;
static struct lumen_state_v1 *state;
static struct wl_output *output;
static int outputs;

static struct wl_pointer *pointer;
static struct zwp_virtual_keyboard_v1 *vkbd;
static struct zwlr_virtual_pointer_v1 *vptr;
static int fake = -1;           /* the socket of fake-seat.so */
static int tests, failed;

/* what the keyboard and the pointer said */
static struct wl_surface *focus, *under;
static bool down[256];          /* the keys that are down, to the client */
static int heard[256];          /* presses and releases of each */
static uint32_t mods, serial;
static int buttons;             /* down */

static struct wl_surface *surface;
static struct xdg_surface *xdg;
static bool configured, animate;
static int frames;              /* frame callbacks */
static bool state_done;
static unsigned popups;
static int layout_w, layout_h;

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

static void settle(void)
{
    /* some of it Lumen does from an idle callback */
    for (int i = 0; i < 3; ++i) wl_display_roundtrip(dpy);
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

static void key(uint32_t k, bool press)
{
    char text[32];

    snprintf(text, sizeof(text), "key %u %d", k, press);
    ask(text);
}

static void tap(uint32_t k)
{
    key(k, true);
    key(k, false);
}

/*! Ctrl+Alt+K on the real keyboard. */
static void ctrl_alt(uint32_t k)
{
    key(KEY_LEFTCTRL, true);
    key(KEY_LEFTALT, true);
    tap(k);
    key(KEY_LEFTALT, false);
    key(KEY_LEFTCTRL, false);
}

/* listeners */

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd,
                      uint32_t size) { close(fd); }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s,
                     struct wl_surface *on, struct wl_array *keys)
{
    uint32_t *c;

    focus = on;
    memset(down, 0, sizeof(down));
    wl_array_for_each(c, keys) down[*c & 255] = true;
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s,
                     struct wl_surface *on)
{
    focus = NULL;
    memset(down, 0, sizeof(down));
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t,
                   uint32_t c, uint32_t on)
{
    serial = s;
    down[c & 255] = on;
    ++heard[c & 255];
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep,
                    uint32_t lat, uint32_t lock, uint32_t group)
{
    mods = dep;
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t e) {}
static const struct wl_keyboard_listener kb_listener = {
    kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat
};

static bool keys_down(void)
{
    for (int i = 0; i < 256; ++i)
        if (down[i]) return true;
    return false;
}

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s,
                      struct wl_surface *on, wl_fixed_t x, wl_fixed_t y)
{
    under = on;
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s,
                      struct wl_surface *on) { under = NULL; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t,
                       wl_fixed_t x, wl_fixed_t y) {}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t,
                       uint32_t b, uint32_t on)
{
    serial = s;
    buttons += on ? 1 : -1;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a,
                     wl_fixed_t v) {}
static const struct wl_pointer_listener ptr_listener = {
    ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis
};

static void st_screen(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                      int32_t w, int32_t h)
{
    layout_w = w;
    layout_h = h;
}
static void st_rect(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                    int32_t w, int32_t h) {}
static void st_desktops(void *d, struct lumen_state_v1 *s, uint32_t count,
                        uint32_t current) {}
static void st_focus(void *d, struct lumen_state_v1 *s, uint32_t nothing) {}
static void st_popups(void *d, struct lumen_state_v1 *s, uint32_t count)
{
    popups = count;
}
static void st_window(void *d, struct lumen_state_v1 *s,
                      struct wl_surface *w, uint32_t states, int32_t desk,
                      int32_t stack, const char *title) {}
static void st_done(void *d, struct lumen_state_v1 *s) { state_done = true; }
static const struct lumen_state_v1_listener state_listener = {
    st_screen, st_rect, st_desktops, st_focus, st_popups, st_window, st_rect,
    st_rect, st_done
};

static void refresh(void)
{
    state_done = false;
    lumen_state_v1_refresh(state);
    WAIT(state_done);
}

static void ping(void *d, struct xdg_wm_base *b, uint32_t s)
{
    xdg_wm_base_pong(b, s);
}
static const struct xdg_wm_base_listener wm_listener = { ping };

static void global(void *d, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
#define BIND(var, iface, v) \
    if (!strcmp(i, iface.name)) var = wl_registry_bind(r, name, &iface, v)
    BIND(compositor, wl_compositor_interface, 4);
    BIND(shm, wl_shm_interface, 1);
    BIND(seat, wl_seat_interface, 4);
    BIND(wm, xdg_wm_base_interface, 1);
    BIND(locks, ext_session_lock_manager_v1_interface, 1);
    BIND(constraints, zwp_pointer_constraints_v1_interface, 1);
    BIND(vkbds, zwp_virtual_keyboard_manager_v1_interface, 1);
    BIND(vptrs, zwlr_virtual_pointer_manager_v1_interface, 1);
    BIND(state, lumen_state_v1_interface, 1);
    if (!output) BIND(output, wl_output_interface, 1);
#undef BIND
    if (!strcmp(i, wl_output_interface.name)) ++outputs;
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

/* surfaces */

static void paint(struct wl_surface *s, int w, int h, uint32_t color)
{
    int fd = memfd_create("seat", 0);
    struct wl_shm_pool *pool;
    struct wl_buffer *b;
    uint32_t *data;

    if (fd < 0 || ftruncate(fd, w * h * 4) < 0) exit(2);
    data = mmap(NULL, w * h * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (int i = 0; i < w * h; ++i) data[i] = color;
    munmap(data, w * h * 4);
    pool = wl_shm_create_pool(shm, fd, w * h * 4);
    b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
                                  WL_SHM_FORMAT_XRGB8888);
    wl_surface_attach(s, b, 0, 0);
    wl_surface_damage(s, 0, 0, w, h);
    wl_surface_commit(s);
    wl_buffer_destroy(b);
    wl_shm_pool_destroy(pool);
    close(fd);
}

static void xdg_configure(void *d, struct xdg_surface *x, uint32_t s)
{
    xdg_surface_ack_configure(x, s);
    if (d) paint(d, 100, 100, 0xff20c020);
    else if (!configured) paint(surface, 400, 300, 0xffc02020);
    configured = true;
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
static bool menu_done;
static void popup_done(void *d, struct xdg_popup *p) { menu_done = true; }
static const struct xdg_popup_listener popup_listener = {
    popup_configure, popup_done
};

static void lock_configure(void *d, struct ext_session_lock_surface_v1 *s,
                           uint32_t ser, uint32_t w, uint32_t h)
{
    ext_session_lock_surface_v1_ack_configure(s, ser);
    paint(d, w, h, 0xff2020c0);
}
static const struct ext_session_lock_surface_v1_listener ls_listener = {
    lock_configure
};
static bool locked;
static void lock_locked(void *d, struct ext_session_lock_v1 *l)
{
    locked = true;
}
static void lock_finished(void *d, struct ext_session_lock_v1 *l) {}
static const struct ext_session_lock_v1_listener lock_listener = {
    lock_locked, lock_finished
};

static void hold_on(void *d, struct zwp_locked_pointer_v1 *l)
{
    *(bool*)d = true;
}
static void hold_off(void *d, struct zwp_locked_pointer_v1 *l)
{
    *(bool*)d = false;
}
static const struct zwp_locked_pointer_v1_listener hold_listener = {
    hold_on, hold_off
};

/* draws a frame whenever it is told to, as a video does */
static void frame_done(void *d, struct wl_callback *c, uint32_t t);
static const struct wl_callback_listener frame_listener = { frame_done };

static void draw(void)
{
    wl_callback_add_listener(wl_surface_frame(surface), &frame_listener,
                             NULL);
    paint(surface, 400, 300, 0xffc02020 + (frames & 15));
}
static void frame_done(void *d, struct wl_callback *c, uint32_t t)
{
    wl_callback_destroy(c);
    ++frames;
    if (animate) draw();
}

/* input that is not the seat's own */

static void vkeyboard(void)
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
    settle();
    close(fd);
    free(text);
    xkb_keymap_unref(map);
    xkb_context_unref(ctx);
}

static void move_to(int x, int y)
{
    refresh();
    zwlr_virtual_pointer_v1_motion_absolute(vptr, now_ms(), x, y, layout_w,
                                            layout_h);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

static void button(uint32_t b, bool press)
{
    zwlr_virtual_pointer_v1_button(vptr, now_ms(), b, press);
    zwlr_virtual_pointer_v1_frame(vptr);
    settle();
}

/*! Finds Lumen, and waits for a monitor when it REFUSES everything. */
static void start(bool refuses)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    struct wl_keyboard *keyboard;

    snprintf(a.sun_path, sizeof(a.sun_path), "%s/fake-seat",
             getenv("XDG_RUNTIME_DIR"));
    fake = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (!(dpy = wl_display_connect(NULL)) ||
        connect(fake, (struct sockaddr*)&a, sizeof(a)) < 0)
    {
        printf("Bail out! no Lumen with fake-seat.so\n");
        exit(2);
    }
    wl_registry_add_listener(wl_display_get_registry(dpy),
                             &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (refuses) {
        settle();
        ok(!outputs, "the monitor refused all when Lumen started");
        ask("refuse 0");
        ask("active 0");
        ask("active 1");
        ok(WAIT(outputs), "it is tried again once the user is back");
        if (!outputs) exit(1);
    }
    if (!compositor || !shm || !seat || !wm || !locks || !constraints ||
        !vkbds || !vptrs || !state || !output)
    {
        printf("Bail out! a global is missing\n");
        exit(2);
    }
    xdg_wm_base_add_listener(wm, &wm_listener, NULL);
    lumen_state_v1_add_listener(state, &state_listener, NULL);
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(vptrs,
                                                                  seat);
    keyboard = wl_seat_get_keyboard(seat);
    wl_keyboard_add_listener(keyboard, &kb_listener, NULL);
    pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(pointer, &ptr_listener, NULL);

    surface = wl_compositor_create_surface(compositor);
    xdg = xdg_wm_base_get_xdg_surface(wm, surface);
    xdg_surface_add_listener(xdg, &xdg_listener, NULL);
    xdg_toplevel_add_listener(xdg_surface_get_toplevel(xdg), &top_listener,
                              NULL);
    wl_surface_commit(surface);
    WAIT(configured);
    settle();
    lumen_state_v1_move_resize(state, surface, 100, 100, 400, 300);
    lumen_state_v1_activate(state, surface);
    settle();
    move_to(300, 250);
    WAIT(focus == surface && under == surface);
    tap(KEY_A);
    ok(focus == surface && under == surface && heard[KEY_A] == 2,
       "a window hears the keyboard");
}

/*! Ctrl+Alt+F(N) goes to console N, and nobody hears of the F key. */
static bool switches(int n)
{
    uint32_t k = n <= 10 ? KEY_F1 + n - 1 : KEY_F11 + n - 11;
    int was = heard[k];

    ask("vt");
    ctrl_alt(k);
    return ask("vt") == n && heard[k] == was;
}

static void test_who(bool es)
{
    bool all = true, held = false;
    struct zwp_locked_pointer_v1 *hold;
    struct xdg_positioner *p;
    struct wl_surface *menu, *cover;
    struct xdg_surface *menu_xdg;
    struct xdg_popup *popup;
    struct ext_session_lock_v1 *lock;
    struct ext_session_lock_surface_v1 *ls;
    unsigned shown;

    for (int n = 1; n <= 12; ++n) all = switches(n) && all;
    ok(all, "Ctrl+Alt+F1 to F12 go to the consoles, and to no window");
    ok(!keys_down() && !mods, "no key is left down");
    tap(KEY_F2);
    ok(!ask("vt") && heard[KEY_F2] == 2, "F2 alone is the window's");
    if (es) {
        /* AltGr is no Alt there */
        key(KEY_LEFTCTRL, true);
        key(KEY_RIGHTALT, true);
        tap(KEY_F2);
        key(KEY_RIGHTALT, false);
        key(KEY_LEFTCTRL, false);
        ok(!ask("vt") && heard[KEY_F2] == 4, "so is Ctrl+AltGr+F2");
    }

    vkeyboard();
    zwp_virtual_keyboard_v1_modifiers(vkbd, MOD_CTRL | MOD_ALT, 0, 0, 0);
    zwp_virtual_keyboard_v1_key(vkbd, now_ms(), KEY_F3, 1);
    zwp_virtual_keyboard_v1_key(vkbd, now_ms(), KEY_F3, 0);
    zwp_virtual_keyboard_v1_modifiers(vkbd, 0, 0, 0, 0);
    settle();
    ok(!ask("vt") && heard[KEY_F3] == 2,
       "a program that types can't switch: its keys are the window's");
    zwp_virtual_keyboard_v1_destroy(vkbd);

    refresh();
    shown = popups;
    key(KEY_LEFTALT, true);
    tap(KEY_TAB);
    refresh();
    all = popups > shown;
    key(KEY_LEFTCTRL, true);
    tap(KEY_F4);
    ok(all && ask("vt") == 4 && !heard[KEY_F4],
       "they work while windows are switched");
    key(KEY_LEFTCTRL, false);
    key(KEY_LEFTALT, false);
    refresh();
    ok(popups == shown && WAIT(focus == surface), "which goes on");

    move_to(700, 500);
    button(BTN_RIGHT, true);
    button(BTN_RIGHT, false);
    refresh();
    all = popups > shown;
    all = switches(5) && all;
    refresh();
    ok(all && popups > shown, "in a menu, that stays");
    tap(KEY_ESC);
    move_to(300, 250);

    hold = zwp_pointer_constraints_v1_lock_pointer(constraints, surface,
        pointer, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    zwp_locked_pointer_v1_add_listener(hold, &hold_listener, &held);
    settle();
    all = held;
    ok(switches(6) && all && held, "while a game holds the pointer");
    zwp_locked_pointer_v1_destroy(hold);

    button(BTN_LEFT, true);
    menu = wl_compositor_create_surface(compositor);
    p = xdg_wm_base_create_positioner(wm);
    xdg_positioner_set_size(p, 100, 100);
    xdg_positioner_set_anchor_rect(p, 10, 10, 1, 1);
    menu_xdg = xdg_wm_base_get_xdg_surface(wm, menu);
    xdg_surface_add_listener(menu_xdg, &xdg_listener, menu);
    popup = xdg_surface_get_popup(menu_xdg, xdg, p);
    xdg_popup_add_listener(popup, &popup_listener, NULL);
    xdg_popup_grab(popup, seat, serial);
    wl_surface_commit(menu);
    settle();
    button(BTN_LEFT, false);
    ok(switches(7) && !menu_done && focus == surface,
       "in a window's own menu");
    xdg_popup_destroy(popup);
    xdg_surface_destroy(menu_xdg);
    wl_surface_destroy(menu);
    settle();

    lock = ext_session_lock_manager_v1_lock(locks);
    ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
    cover = wl_compositor_create_surface(compositor);
    ls = ext_session_lock_v1_get_lock_surface(lock, cover, output);
    ext_session_lock_surface_v1_add_listener(ls, &ls_listener, cover);
    all = WAIT(locked && focus == cover);
    ok(switches(8) && all && focus == cover, "and on the locked screen");
    memset(heard, 0, sizeof(heard));
    tap(KEY_B);
    ok(focus == cover && heard[KEY_B] == 2, "that stays locked");
    ext_session_lock_v1_unlock_and_destroy(lock);
    ext_session_lock_surface_v1_destroy(ls);
    wl_surface_destroy(cover);
    locked = false;
    ok(WAIT(focus == surface), "until it is unlocked");
}

static void test_away(void)
{
    struct ext_session_lock_v1 *lock;
    int was, plugged, commits;
    uint64_t end;

    animate = true;
    draw();
    was = frames;
    ok(WAIT(frames > was + 5), "a window that moves gets its frames");
    memset(heard, 0, sizeof(heard));
    key(KEY_A, true);
    button(BTN_LEFT, true);
    key(KEY_LEFTCTRL, true);
    key(KEY_LEFTALT, true);
    key(KEY_F2, true);
    ok(ask("vt") == 2 && down[KEY_A] && down[KEY_LEFTALT] && mods &&
       buttons == 1, "the user leaves with keys and a button down");
    ask("active 0");
    ok(!keys_down() && !mods && !buttons && focus == surface &&
       heard[KEY_A] == 2 && !heard[KEY_F2],
       "the window hears that all were let go of");
    button(BTN_LEFT, false);
    ok(!buttons, "and not twice");

    ask("commits");
    was = frames;
    plugged = outputs;
    ask("plug");
    for (end = now_ms() + 500; now_ms() < end;) pump();
    was = frames - was;
    commits = ask("commits");
    printf("# %d frames and %d commits while away\n", was, commits);
    ok(!commits && was <= 1, "nothing is drawn while another console shows");
    lock = ext_session_lock_manager_v1_lock(locks);
    ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
    settle();
    ok(!locked, "a lock asked for meanwhile waits");

    ask("active 1");
    ok(WAIT(locked), "and holds once the user is back");
    ok(ask("commits") > 0, "the screen is drawn again");
    ok(WAIT(outputs > plugged), "a monitor plugged in meanwhile comes on");
    ext_session_lock_v1_unlock_and_destroy(lock);
    was = frames;
    ok(WAIT(frames > was + 5), "the window gets its frames again");
    animate = false;
    WAIT(focus == surface);
    memset(heard, 0, sizeof(heard));
    tap(KEY_A);
    ok(heard[KEY_A] == 2 && !keys_down() && !mods,
       "and the new keyboard, with no modifier held");
    refresh();
    was = popups;
    tap(KEY_TAB);
    refresh();
    ok(heard[KEY_TAB] == 2 && (int)popups == was,
       "nor does the window manager have one");
    ok(switches(3), "the user can leave again");
}

static int lines(const char *file)
{
    FILE *f;
    int n = 0, c;

    /* the last one may still be starting */
    usleep(200000);
    if (!(f = fopen(file, "r"))) return 0;
    while ((c = getc(f)) != EOF) n += c == '\n';
    fclose(f);
    unlink(file);
    return n;
}

static void test_repeat(const char *file)
{
    key(KEY_LEFTMETA, true);
    key(KEY_F7, true);
    usleep(1000000);
    ok(lines(file) > 1, "a key that is held repeats");
    ask("active 0");
    lines(file);
    usleep(400000);
    ok(!lines(file), "until the user goes to another console");
    ask("active 1");
    usleep(800000);
    ok(!lines(file), "and not when they are back");
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "us";

    start(!strcmp(what, "refuse"));
    if (!strcmp(what, "refuse")) {
        animate = true;
        draw();
        ok(WAIT(frames > 5), "and a window gets its frames");
    } else if (!strcmp(what, "nested")) {
        ctrl_alt(KEY_F2);
        ok(heard[KEY_F2] == 2 && !keys_down() && !mods,
           "without a session Ctrl+Alt+F2 is the window's");
    } else if (!strcmp(what, "held")) {
        key(KEY_A, true);
        ok(down[KEY_A], "a key is down as Lumen exits");
    } else if (!strcmp(what, "repeat") && argc > 2) {
        test_repeat(argv[2]);
    } else if (!strcmp(what, "lose") && argc > 2) {
        char text[32];

        snprintf(text, sizeof(text), "lose %s", argv[2]);
        /* no answer is waited for: Lumen may be gone */
        if (send(fake, text, strlen(text), MSG_NOSIGNAL) < 0) return 2;
        usleep(300000);
    } else {
        test_who(!strcmp(what, "es"));
        test_away();
    }
    printf("1..%d\n", tests);
    return failed;
}
