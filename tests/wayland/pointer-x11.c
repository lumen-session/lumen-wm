/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   An X11 game under Xwayland: it hides the cursor, grabs the pointer inside
   its window and puts it back in the middle after each motion, which
   Xwayland does by locking the pointer. A virtual Wayland pointer moves it.
   Prints TAP. */

#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#define W 400
#define H 300

static struct wl_display *dpy;
static struct zwlr_virtual_pointer_manager_v1 *manager;
static struct zwlr_virtual_pointer_v1 *vptr;
static Display *x;
static Window win;
static int tests, failed;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    if (!strcmp(i, zwlr_virtual_pointer_manager_v1_interface.name))
        manager = wl_registry_bind(r, name,
            &zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void global_remove(void *data, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static void move_by(int dx, int dy)
{
    static uint32_t t;

    zwlr_virtual_pointer_v1_motion(vptr, ++t, wl_fixed_from_int(dx),
                                   wl_fixed_from_int(dy));
    zwlr_virtual_pointer_v1_frame(vptr);
    wl_display_roundtrip(dpy);
}

/*! The next X event of a type, a few seconds at most. */
static bool next(int type, XEvent *e)
{
    time_t end = time(NULL) + 3;

    while (!XCheckTypedEvent(x, type, e)) {
        struct pollfd p = { ConnectionNumber(x), POLLIN, 0 };

        if (time(NULL) >= end) return false;
        XFlush(x);
        poll(&p, 1, 100);
    }
    return true;
}

/*! Where the X server has the pointer, in the window. */
static void where(int *px, int *py)
{
    Window r, c;
    int rx, ry;
    unsigned int m;

    XQueryPointer(x, win, &r, &c, &rx, &ry, px, py, &m);
}

/*! Moves until the X server says the pointer is in the window. */
static bool into_window(void)
{
    int px, py, rx, ry;
    Window c;
    time_t end = time(NULL) + 3;

    do {
        XTranslateCoordinates(x, win, DefaultRootWindow(x), W / 2, H / 2, &rx,
                              &ry, &c);
        /* from the corner, as nobody says where the pointer is */
        move_by(-5000, -5000);
        move_by(rx, ry);
        where(&px, &py);
        if (px > W / 2 - 5 && px < W / 2 + 5 && py > H / 2 - 5 &&
            py < H / 2 + 5)
            return true;
    } while (time(NULL) < end);
    return false;
}

/*! A game from its window to its end. TAKES: it sets the input focus itself
  when it is told to (WM_TAKE_FOCUS), as Wine's windows do. */
static void game(bool takes)
{
    Atom protocols = XInternAtom(x, "WM_PROTOCOLS", False);
    Atom take_focus = XInternAtom(x, "WM_TAKE_FOCUS", False);
    Cursor none;
    XColor black = { 0 };
    Pixmap blank;
    XEvent e;
    int px, py, got = 0, i;

    printf("# %s\n", takes ? "takes the focus itself" : "is given the focus");
    win = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, W, H, 0, 0, 0);
    if (takes) {
        XWMHints h = { .flags = InputHint, .input = False };

        XSetWMHints(x, win, &h);
        XSetWMProtocols(x, win, &take_focus, 1);
    }
    XSelectInput(x, win, PointerMotionMask | FocusChangeMask | ExposureMask);
    XMapWindow(x, win);
    if (takes && next(ClientMessage, &e) &&
        e.xclient.message_type == protocols &&
        (Atom)e.xclient.data.l[0] == take_focus)
        XSetInputFocus(x, win, RevertToParent, e.xclient.data.l[1]);
    ok(next(FocusIn, &e), "an X11 window gets the focus");
    ok(into_window(), "and the pointer");

    /* confined, with the cursor showing */
    ok(XGrabPointer(x, win, True, PointerMotionMask, GrabModeAsync,
                    GrabModeAsync, win, None, CurrentTime) == GrabSuccess,
       "it grabs the pointer in its window");
    XSync(x, False);
    wl_display_roundtrip(dpy);
    for (i = 0; i < 10; ++i) move_by(300, 0);
    /* back from the edge: had the pointer gone on, it would still be out */
    move_by(-50, 0);
    where(&px, &py);
    ok(px > W - 60 && px < W - 40, "the pointer stops at the window's edge");
    XUngrabPointer(x, CurrentTime);
    XSync(x, False);
    into_window();

    /* a hidden cursor, put back in the middle each time */
    blank = XCreateBitmapFromData(x, win, "\0", 1, 1);
    none = XCreatePixmapCursor(x, blank, blank, &black, &black, 0, 0);
    XDefineCursor(x, win, none);
    XGrabPointer(x, win, True, PointerMotionMask, GrabModeAsync,
                 GrabModeAsync, win, none, CurrentTime);
    XWarpPointer(x, None, win, 0, 0, 0, 0, W / 2, H / 2);
    XSync(x, False);
    wl_display_roundtrip(dpy);
    while (XCheckTypedEvent(x, MotionNotify, &e));
    /* far more than the screen, all of it to the right */
    for (i = 0; i < 50; ++i) {
        move_by(100, 0);
        while (next(MotionNotify, &e)) {
            if (e.xmotion.x == W / 2) continue;     /* its own warp */
            got += e.xmotion.x - W / 2;
            break;
        }
        XWarpPointer(x, None, win, 0, 0, 0, 0, W / 2, H / 2);
        XSync(x, False);
        if (got < 100 * (i + 1)) break;
    }
    printf("# moved %d of 5000\n", got);
    ok(got == 5000, "a game that warps the pointer hears all of the motion");
    XUngrabPointer(x, CurrentTime);
    XUndefineCursor(x, win);
    XSync(x, False);
    move_by(10, 0);
    where(&px, &py);
    ok(px > W / 2 && px < W / 2 + 20,
       "and has it where it left it when it lets go");
    XDestroyWindow(x, win);
    XSync(x, True);
}

/*! The pointer leaves a window and comes back in one go: a click then is where
  it is. */
static void back(void)
{
    XEvent e;
    int px, py;

    win = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, W, H, 0, 0, 0);
    XSelectInput(x, win, ButtonPressMask | FocusChangeMask |
                 PointerMotionMask);
    XMapWindow(x, win);
    next(FocusIn, &e);
    into_window();
    move_by(3, 0);
    where(&px, &py);
    move_by(0, H / 2 + 60);
    move_by(0, -H / 2 - 60);
    XSync(x, True);
    zwlr_virtual_pointer_v1_button(vptr, 1, 0x110, 1);
    zwlr_virtual_pointer_v1_frame(vptr);
    zwlr_virtual_pointer_v1_button(vptr, 2, 0x110, 0);
    zwlr_virtual_pointer_v1_frame(vptr);
    wl_display_roundtrip(dpy);
    ok(next(ButtonPress, &e) && e.xbutton.y > py - 3 && e.xbutton.y < py + 3,
       "a click right as the pointer is back is where it is");
    XDestroyWindow(x, win);
    XSync(x, True);
}

/*! A window asks for attention, takes it back, asks again and goes: nothing
  of it may blink after that. */
static void urgent(void)
{
    XWMHints h = { .flags = XUrgencyHint };
    Window other;
    XEvent e;
    int i;

    win = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, W, H, 0, 0, 0);
    XSelectInput(x, win, FocusChangeMask);
    XMapWindow(x, win);
    next(FocusIn, &e);
    other = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, W, H, 0, 0, 0);
    XMapWindow(x, other);
    ok(next(FocusOut, &e), "a window without the focus");
    for (i = 0; i < 5; ++i) {
        h.flags = i % 2 ? 0 : XUrgencyHint;
        XSetWMHints(x, win, &h);
        XSync(x, False);
        /* Lumen hears of each, the first maybe before the focus is gone, and
           all of them before a blink */
        usleep(50000);
    }
    XWithdrawWindow(x, win, DefaultScreen(x));
    XWithdrawWindow(x, other, DefaultScreen(x));
    XSync(x, False);
    usleep(800000);
    ok(wl_display_roundtrip(dpy) >= 0, "stops asking for attention with it");
    XDestroyWindow(x, win);
    XDestroyWindow(x, other);
    XSync(x, True);
}

int main(void)
{
    if (!(dpy = wl_display_connect(NULL))) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        return 2;
    }
    wl_registry_add_listener(wl_display_get_registry(dpy),
                             &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!manager) {
        printf("Bail out! no virtual pointer\n");
        return 2;
    }
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager,
                                                                  NULL);
    if (!(x = XOpenDisplay(NULL))) {
        printf("1..0 # SKIP no Xwayland\n");
        return 0;
    }
    game(true);
    game(false);
    back();
    urgent();
    XCloseDisplay(x);
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
