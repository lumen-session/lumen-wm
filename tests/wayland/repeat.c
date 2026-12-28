/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Keys that are held: those that are Lumen's repeat, as the X server repeats
   them on X11, and those of clients never do, as clients do it themselves.
   repeat AGAIN ONCE: the files that the bindings of Super+F7, which
   repeats, and Super+F8, which does not, add a line to. Prints TAP. */

#define _GNU_SOURCE
#include "client.h"

#define SUPER (1 << 6)

static int rate, delay;         /* what clients are told */
static int heard_q, heard_f7;   /* presses, to the client */
static struct wl_surface *focus;
static int32_t frame_x;

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd,
                      uint32_t size) { close(fd); }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s,
                     struct wl_surface *on, struct wl_array *keys)
{
    focus = on;
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s,
                     struct wl_surface *on) { focus = NULL; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t,
                   uint32_t code, uint32_t down)
{
    if (down && code == KEY_Q) ++heard_q;
    if (down && code == KEY_F7) ++heard_f7;
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep,
                    uint32_t lat, uint32_t lock, uint32_t group) {}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t e)
{
    rate = r;
    delay = e;
}
static const struct wl_keyboard_listener kb_listener = {
    kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat
};

static void s_rect(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                   int32_t w, int32_t h) {}
static void s_frame(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                    int32_t w, int32_t h) { frame_x = x; }
static void s_desktops(void *d, struct lumen_state_v1 *s, uint32_t n,
                       uint32_t c) {}
static void s_number(void *d, struct lumen_state_v1 *s, uint32_t n) {}
static void s_window(void *d, struct lumen_state_v1 *s, struct wl_surface *w,
                     uint32_t st, int32_t desk, int32_t stack,
                     const char *title) {}
static void s_done(void *d, struct lumen_state_v1 *s) {}
static const struct lumen_state_v1_listener state_listener = {
    .screen = s_rect, .workarea = s_rect, .desktops = s_desktops,
    .focus = s_number, .popups = s_number, .window = s_window,
    .frame = s_frame, .client = s_rect, .done = s_done
};

static int where(void)
{
    lumen_state_v1_refresh(state);
    wl_display_roundtrip(dpy);
    return frame_x;
}

/*! How often a binding ran, since last asked. */
static int runs(const char *file)
{
    FILE *f;
    int n = 0, c;

    /* the last one may still be starting */
    run_for(200);
    if (!(f = fopen(file, "r"))) return 0;
    while ((c = getc(f)) != EOF) n += c == '\n';
    fclose(f);
    unlink(file);
    return n;
}

static bool locked;
static void l_locked(void *d, struct ext_session_lock_v1 *l)
{
    locked = true;
}
static void l_finished(void *d, struct ext_session_lock_v1 *l) {}
static const struct ext_session_lock_v1_listener lock_listener = {
    l_locked, l_finished
};

int main(int argc, char **argv)
{
    struct zwp_virtual_keyboard_v1 *k, *k2;
    struct ext_session_lock_v1 *lock;
    char text[128];
    int n, x;
    Win w;

    if (argc < 3) return 2;
    setup();
    lumen_state_v1_add_listener(state, &state_listener, NULL);
    k = keyboard_new();
    wl_keyboard_add_listener(wl_seat_get_keyboard(seat), &kb_listener, NULL);
    win_open(&w, "repeat", 0x4080c0);
    ok(WAIT(focus && rate > 0 && delay > 0),
       "the window has the keyboard, and is told how keys repeat");

    mods(k, SUPER);
    key(k, KEY_F7, true);
    run_for(delay - 250);
    n = runs(argv[1]);
    ok(n == 1, "a bound key does it once at first");
    run_for(1000);
    key(k, KEY_F7, false);
    n = runs(argv[1]);
    snprintf(text, sizeof(text), "held, it does it again as clients are told "
             "(%d times in about a second)", n);
    ok(n >= rate / 2 && n <= rate * 3 / 2, text);
    run_for(delay + 200);
    ok(!runs(argv[1]), "until it is let go");

    key(k, KEY_F8, true);
    run_for(delay + 400);
    key(k, KEY_F8, false);
    ok(runs(argv[2]) == 1, "one whose binding doesn't repeat does it once");

    key(k, KEY_F7, true);
    run_for(delay + 200);
    mods(k, 0);
    run_for(100);
    runs(argv[1]);
    run_for(400);
    ok(!runs(argv[1]), "not without its modifier");
    ok(!heard_f7, "and the window doesn't get it instead");
    key(k, KEY_F7, false);

    mods(k, SUPER);
    key(k, KEY_F7, true);
    run_for(delay + 200);
    key(k, KEY_F8, true);
    run_for(100);
    n = runs(argv[1]);
    run_for(400);
    ok(n > 1 && !runs(argv[1]), "nor after another key");
    key(k, KEY_F8, false);
    key(k, KEY_F7, false);
    mods(k, 0);
    runs(argv[2]);

    key(k, KEY_Q, true);
    run_for(delay + 400);
    key(k, KEY_Q, false);
    snprintf(text, sizeof(text), "a key of the window's comes once (%d)",
             heard_q);
    ok(heard_q == 1, text);

    lumen_state_v1_keyboard_move(state, w.surface);
    x = where();
    key(k, KEY_RIGHT, true);
    n = where() - x;
    run_for(delay + 400);
    key(k, KEY_RIGHT, false);
    x = where() - x;
    snprintf(text, sizeof(text), "a window moved with the keys goes on "
             "(%d, and %d in all)", n, x);
    ok(n > 0 && x > 3 * n, text);
    n = where();
    run_for(200);
    ok(where() == n, "until the key is let go");
    key(k, KEY_ENTER, true);
    key(k, KEY_ENTER, false);

    k2 = keyboard_new();
    mods(k2, SUPER);
    key(k2, KEY_F7, true);
    run_for(delay + 200);
    zwp_virtual_keyboard_v1_destroy(k2);
    run_for(100);
    n = runs(argv[1]);
    run_for(400);
    ok(n > 1 && !runs(argv[1]), "nor once its keyboard is gone");

    mods(k, SUPER);
    key(k, KEY_F7, true);
    run_for(delay + 200);
    lock = ext_session_lock_manager_v1_lock(locks);
    ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
    ok(WAIT(locked), "the screen is locked");
    n = runs(argv[1]);
    run_for(400);
    ok(n > 1 && !runs(argv[1]), "which ends it too");
    key(k, KEY_F7, false);
    mods(k, 0);
    ext_session_lock_v1_unlock_and_destroy(lock);
    wl_display_roundtrip(dpy);
    run_for(delay);
    ok(!runs(argv[1]), "for good");

    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
