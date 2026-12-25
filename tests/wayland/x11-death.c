/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   X11 windows that go without a word, under Xwayland: their client is
   killed, or destroys them while they show. The window left gets the focus
   and the keys, and no dialog of Lumen's takes them, whatever wlroots logs.
   "x11-death dialog" presses W-F12 instead, which run.sh binds to an action
   that Lumen complains about: that is still a dialog. "x11-death redirect" has
   windows that change their mind about being managed. Prints TAP. */

#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"

#define ROUNDS 5

static struct wl_display *dpy;
static struct wl_seat *seat;
static struct zwp_virtual_keyboard_manager_v1 *manager;
static struct zwp_virtual_keyboard_v1 *vkbd;
static struct xkb_state *xkb_state;
static Display *x;
static int tests, failed;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    if (!strcmp(i, zwp_virtual_keyboard_manager_v1_interface.name))
        manager = wl_registry_bind(r, name,
            &zwp_virtual_keyboard_manager_v1_interface, 1);
    else if (!strcmp(i, wl_seat_interface.name))
        seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
}
static void global_remove(void *data, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static void key(uint32_t code, bool down)
{
    static uint32_t t;

    zwp_virtual_keyboard_v1_key(vkbd, ++t, code, down);
    if (xkb_state_update_key(xkb_state, code + 8,
                             down ? XKB_KEY_DOWN : XKB_KEY_UP))
        zwp_virtual_keyboard_v1_modifiers(vkbd,
            xkb_state_serialize_mods(xkb_state, XKB_STATE_MODS_DEPRESSED),
            0, 0, 0);
    wl_display_roundtrip(dpy);
}

static void make_keyboard(void)
{
    struct xkb_rule_names names = { .layout = "us" };
    int fd = memfd_create("keymap", 0);
    struct xkb_keymap *keymap;
    char *map;

    keymap = xkb_keymap_new_from_names(xkb_context_new(0), &names, 0);
    xkb_state = xkb_state_new(keymap);
    map = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (write(fd, map, strlen(map) + 1) < 0) return;
    vkbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(manager,
                                                                   seat);
    zwp_virtual_keyboard_v1_keymap(vkbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                                   fd, strlen(map) + 1);
    wl_display_roundtrip(dpy);
}

/*! The next X event of a type, MS milliseconds at most. */
static bool next(Display *d, int type, XEvent *e, int ms)
{
    int i;

    for (i = 0; !XCheckTypedEvent(d, type, e); ++i) {
        struct pollfd p = { ConnectionNumber(d), POLLIN, 0 };

        if (i * 20 >= ms) return false;
        XFlush(d);
        /* others may be waiting already: don't spin on them */
        if (poll(&p, 1, 20) > 0) usleep(1000);
    }
    return true;
}

/*! Does as WM_TAKE_FOCUS says, for a window that sets its focus itself. */
static void take(Display *d, Window w)
{
    XEvent e;

    if (next(d, ClientMessage, &e, 3000) &&
        (Atom)e.xclient.data.l[0] == XInternAtom(d, "WM_TAKE_FOCUS", False))
        XSetInputFocus(d, w, RevertToParent, e.xclient.data.l[1]);
}

static Window show(Display *d, bool takes)
{
    Atom take_focus = XInternAtom(d, "WM_TAKE_FOCUS", False);
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 300, 200,
                                   0, 0, 0);

    if (takes) {
        XWMHints h = { .flags = InputHint, .input = False };

        XSetWMHints(d, w, &h);
        XSetWMProtocols(d, w, &take_focus, 1);
    }
    XSelectInput(d, w, FocusChangeMask | KeyPressMask);
    XMapWindow(d, w);
    if (takes) take(d, w);
    XFlush(d);
    return w;
}

/*! Another client with a window that has the focus. It destroys the window
  once told by a byte in TELL. */
static pid_t victim(bool takes, int *tell)
{
    int go[2], ready[2];
    pid_t pid;
    char c;

    if (pipe(go) || pipe(ready)) return -1;
    fflush(stdout);
    if (!(pid = fork())) {
        Display *d = XOpenDisplay(NULL);
        XEvent e;
        Window w;

        close(go[1]);
        if (!d) _exit(1);
        w = show(d, takes);
        if (!next(d, FocusIn, &e, 3000)) _exit(1);
        if (write(ready[1], "", 1) < 0 || read(go[0], &c, 1) < 1) _exit(1);
        XDestroyWindow(d, w);
        XSync(d, False);
        pause();
        _exit(0);
    }
    close(go[0]);
    close(ready[1]);
    if (read(ready[0], &c, 1) < 1) printf("# it got no focus\n");
    close(ready[0]);
    *tell = go[1];
    return pid;
}

/*! Windows that die over LEFT. */
static void deaths(Window left, bool left_takes, bool takes, bool killed)
{
    int i, lost = 0, back = 0, stays = 0, typed = 0, tell = -1;
    char what[100];
    XEvent e;

    for (i = 0; i < ROUNDS; ++i) {
        pid_t pid = victim(takes, &tell);
        Window f;
        int revert;

        lost += next(x, FocusOut, &e, 3000);
        while (XCheckTypedEvent(x, FocusIn, &e));
        while (XCheckTypedEvent(x, ClientMessage, &e));
        if (killed)
            kill(pid, SIGKILL);
        else if (write(tell, "", 1) < 0)
            break;
        if (left_takes) take(x, left);
        back += next(x, FocusIn, &e, 1000);
        /* time for a dialog to show */
        usleep(200000);
        XGetInputFocus(x, &f, &revert);
        stays += f == left;
        while (XCheckTypedEvent(x, KeyPress, &e));
        key(KEY_A, true);
        key(KEY_A, false);
        typed += next(x, KeyPress, &e, 500);
        while (XCheckTypedEvent(x, FocusOut, &e));
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        close(tell);
    }
    snprintf(what, sizeof(what), "%s, a window that %s", killed ?
             "its client killed" : "destroyed while it shows",
             takes ? "takes the focus itself" : "is given the focus");
    printf("# %s: of %d, had it %d, gave it back %d, kept %d, typed %d\n",
           what, ROUNDS, lost, back, stays, typed);
    ok(lost == ROUNDS && back == ROUNDS && stays == ROUNDS, what);
    ok(typed == ROUNDS, "and the one left gets the keys");
}

/*! Whether the window manager put W in a frame, as it says in WM_STATE. */
static bool managed(Window w)
{
    Atom state = XInternAtom(x, "WM_STATE", False), type;
    unsigned long n = 0, left;
    unsigned char *data = NULL;
    int format;

    XGetWindowProperty(x, w, state, 0, 2, False, AnyPropertyType, &type,
                       &format, &n, &left, &data);
    if (data) XFree(data);
    return n > 0;
}

/*! Windows that turn override-redirect, or stop being it, before they show
  or after. */
static void redirects(void)
{
    XSetWindowAttributes a;
    int to, shown;

    for (to = 1; to >= 0; --to)
        for (shown = 0; shown < 2; ++shown) {
            char what[100];
            Window w;
            XEvent e;

            a.override_redirect = !to;
            w = XCreateWindow(x, DefaultRootWindow(x), 10, 10, 200, 100, 0,
                              CopyFromParent, InputOutput, CopyFromParent,
                              CWOverrideRedirect, &a);
            XSelectInput(x, w, StructureNotifyMask | FocusChangeMask);
            XSync(x, False);
            /* the window manager has seen it as it was */
            usleep(100000);
            if (shown) {
                XMapWindow(x, w);
                next(x, MapNotify, &e, 3000);
                usleep(200000);
            }
            /* a window that shows asks nobody to manage it */
            if (shown && !to) XUnmapWindow(x, w);
            a.override_redirect = to;
            XChangeWindowAttributes(x, w, CWOverrideRedirect, &a);
            XMapWindow(x, w);
            /* it is told with the next change of its place */
            XMoveWindow(x, w, 30, 30);
            XSync(x, False);
            usleep(300000);
            snprintf(what, sizeof(what), "a window %s override-redirect %s",
                     to ? "turns" : "is no longer",
                     shown ? "once it showed" : "before it shows");
            ok(wl_display_roundtrip(dpy) >= 0 && (to || managed(w)), what);
            XDestroyWindow(x, w);
            XSync(x, False);
            usleep(100000);
            ok(wl_display_roundtrip(dpy) >= 0, "and goes");
        }
}

int main(int argc, char **argv)
{
    Window left;
    XEvent e;
    int i;

    signal(SIGPIPE, SIG_IGN);   /* a victim gone already */
    if (!(dpy = wl_display_connect(NULL))) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        return 2;
    }
    wl_registry_add_listener(wl_display_get_registry(dpy),
                             &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!manager || !seat) {
        printf("Bail out! no virtual keyboard\n");
        return 2;
    }
    make_keyboard();
    if (!(x = XOpenDisplay(NULL))) {
        printf("1..0 # SKIP no Xwayland\n");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "dialog")) {
        show(x, false);
        ok(next(x, FocusIn, &e, 3000), "an X11 window gets the focus");
        key(KEY_LEFTMETA, true);
        key(KEY_F12, true);
        key(KEY_F12, false);
        key(KEY_LEFTMETA, false);
        ok(next(x, FocusOut, &e, 3000), "Lumen's own messages are dialogs");
    } else if (argc > 1 && !strcmp(argv[1], "redirect")) {
        redirects();
        left = show(x, false);
        ok(next(x, FocusIn, &e, 3000), "a window after them gets the focus");
    } else for (i = 0; i < 2; ++i) {
        printf("# over a window that %s\n",
               i ? "takes the focus itself" : "is given the focus");
        left = show(x, i);
        ok(next(x, FocusIn, &e, 3000), "an X11 window gets the focus");
        deaths(left, i, false, true);
        deaths(left, i, false, false);
        deaths(left, i, true, true);
        deaths(left, i, true, false);
        XDestroyWindow(x, left);
        XSync(x, True);
    }
    XCloseDisplay(x);
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
