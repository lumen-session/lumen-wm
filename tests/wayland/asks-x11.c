/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   What X11 windows ask for in _NET_WM_STATE before they show, and in a
   message after; to go over or under others; a popup that types with nothing
   focused; and a key that does as another one when tapped alone. asks-x11
   TAPPED CHORD: the files that the key it stands for, and one held with it,
   create. Prints TAP. */

#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"

static struct wl_display *dpy;
static struct wl_shm *shm;
static struct wl_output *output;
static struct zwlr_screencopy_manager_v1 *screencopy;
static struct wl_seat *seat;
static struct zwp_virtual_keyboard_manager_v1 *manager;
static struct zwp_virtual_keyboard_v1 *vkbd;
static struct xkb_state *xkb_state;
static Display *x;
static struct wl_buffer *buffer;
static uint32_t *pixel;
static int tests, failed, done;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

static void f_buffer(void *d, struct zwlr_screencopy_frame_v1 *f,
                     uint32_t format, uint32_t w, uint32_t h, uint32_t stride)
{
    const int fd = memfd_create("pixel", MFD_CLOEXEC);
    struct wl_shm_pool *pool;

    if (fd < 0 || ftruncate(fd, stride * h)) return;
    pixel = mmap(NULL, stride * h, PROT_READ, MAP_SHARED, fd, 0);
    pool = wl_shm_create_pool(shm, fd, stride * h);
    buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);
    zwlr_screencopy_frame_v1_copy(f, buffer);
}
static void f_flags(void *d, struct zwlr_screencopy_frame_v1 *f,
                    uint32_t flags) {}
static void f_ready(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t hi,
                    uint32_t lo, uint32_t ns) { done = 1; }
static void f_failed(void *d, struct zwlr_screencopy_frame_v1 *f)
{
    done = -1;
}
static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
    .buffer = f_buffer, .flags = f_flags, .ready = f_ready,
    .failed = f_failed
};

/*! Which of red and green shows there: 'r', 'g' or something else, in either
  order of the bytes, as the green one is in the middle of both. */
static char shows(int px, int py)
{
    struct zwlr_screencopy_frame_v1 *f;
    uint32_t c;

    XSync(x, False);
    usleep(300000);
    done = 0;
    f = zwlr_screencopy_manager_v1_capture_output_region(screencopy, 0,
                                                         output, px, py, 1, 1);
    zwlr_screencopy_frame_v1_add_listener(f, &frame_listener, NULL);
    while (!done && wl_display_dispatch(dpy) != -1);
    zwlr_screencopy_frame_v1_destroy(f);
    if (done < 0 || !pixel) return '!';
    c = *pixel & 0xffffff;
    return c == 0x00ff00 ? 'g' : c == 0xff0000 || c == 0x0000ff ? 'r' : '?';
}

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    if (!strcmp(i, wl_shm_interface.name))
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(i, wl_output_interface.name) && !output)
        output = wl_registry_bind(r, name, &wl_output_interface, 1);
    else if (!strcmp(i, zwlr_screencopy_manager_v1_interface.name))
        screencopy = wl_registry_bind(r, name,
            &zwlr_screencopy_manager_v1_interface, 1);
    else if (!strcmp(i, zwp_virtual_keyboard_manager_v1_interface.name))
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

    zwp_virtual_keyboard_v1_key(vkbd, t += 10, code, down);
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

static Window window(unsigned long colour, bool redirect)
{
    XSetWindowAttributes a = {
        .override_redirect = redirect, .background_pixel = colour,
        .event_mask = KeyPressMask | StructureNotifyMask
    };
    XSizeHints h = {
        .flags = USPosition | USSize, .x = 100, .y = 100,
        .width = 300, .height = 200
    };
    const Window w = XCreateWindow(x, DefaultRootWindow(x), 100, 100, 300, 200,
                                   0, CopyFromParent, InputOutput,
                                   CopyFromParent, CWOverrideRedirect |
                                   CWBackPixel | CWEventMask, &a);

    XSetWMNormalHints(x, w, &h);
    return w;
}

static void show(Window w)
{
    XMapWindow(x, w);
    XSync(x, False);
    usleep(400000);
}

static void ask(Window w, long action, const char *state)
{
    XEvent e = { .xclient = {
        .type = ClientMessage, .window = w, .format = 32,
        .message_type = XInternAtom(x, "_NET_WM_STATE", False),
        .data.l = { action, XInternAtom(x, state, False), 0, 1 }
    } };

    XSendEvent(x, DefaultRootWindow(x), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XSync(x, False);
    usleep(300000);
}

/*! Asks to be activated right behind the XMapWindow, as GTK's present does:
  a window left out of the taskbar gets the keyboard only if it is heard. */
static bool focused_when_asking_as_it_shows(void)
{
    const Window w = window(0x00ff00, false);
    const Atom type = XInternAtom(x, "_NET_WM_WINDOW_TYPE_UTILITY", False);
    const Atom skip = XInternAtom(x, "_NET_WM_STATE_SKIP_TASKBAR", False);
    XEvent e = { .xclient = {
        .type = ClientMessage, .window = w, .format = 32,
        .message_type = XInternAtom(x, "_NET_ACTIVE_WINDOW", False),
        .data.l = { 1 }
    } };
    Window focus = None;
    int revert;
    bool got;

    XChangeProperty(x, w, XInternAtom(x, "_NET_WM_WINDOW_TYPE", False),
                    XA_ATOM, 32, PropModeReplace, (unsigned char*)&type, 1);
    XChangeProperty(x, w, XInternAtom(x, "_NET_WM_STATE", False), XA_ATOM, 32,
                    PropModeReplace, (unsigned char*)&skip, 1);
    XMapWindow(x, w);
    XSendEvent(x, DefaultRootWindow(x), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XSync(x, False);
    usleep(600000);
    XGetInputFocus(x, &focus, &revert);
    got = focus == w;
    XDestroyWindow(x, w);
    XSync(x, False);
    return got;
}

static bool made(const char *file)
{
    int i;

    for (i = 0; i < 10; ++i) {
        if (!unlink(file)) return true;
        usleep(100000);
    }
    return false;
}

int main(int argc, char **argv)
{
    struct wl_registry *r;
    Atom above;
    Window a, b;
    XEvent e;
    XWindowChanges c;

    if (argc < 3) return 2;
    if (!(dpy = wl_display_connect(NULL)) || !(x = XOpenDisplay(NULL)))
        return 1;
    r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!shm || !output || !screencopy || !manager || !seat) {
        printf("Bail out! a global is missing\n");
        return 1;
    }
    make_keyboard();

    /* with nothing focused */
    a = window(0x00ff00, true);
    show(a);
    XGrabKeyboard(x, DefaultRootWindow(x), False, GrabModeAsync,
                  GrabModeAsync, CurrentTime);
    XSync(x, False);
    usleep(200000);
    key(KEY_Q, true);
    key(KEY_Q, false);
    XSync(x, False);
    usleep(200000);
    ok(XCheckTypedEvent(x, KeyPress, &e),
       "a popup that types hears the keys with nothing focused");
    XUngrabKeyboard(x, CurrentTime);
    XDestroyWindow(x, a);
    XSync(x, False);

    above = XInternAtom(x, "_NET_WM_STATE_ABOVE", False);
    a = window(0x00ff00, false);
    XChangeProperty(x, a, XInternAtom(x, "_NET_WM_STATE", False), XA_ATOM, 32,
                    PropModeReplace, (unsigned char*)&above, 1);
    show(a);
    b = window(0xff0000, false);
    show(b);
    ok(shows(200, 220) == 'g', "a window that asks to be above is");
    ask(a, 0, "_NET_WM_STATE_ABOVE");
    XDestroyWindow(x, b);
    b = window(0xff0000, false);
    show(b);
    ok(shows(200, 220) == 'r', "until it asks not to be");
    ask(a, 1, "_NET_WM_STATE_ABOVE");
    ok(shows(200, 220) == 'g', "and again when it asks while it shows");

    ask(a, 0, "_NET_WM_STATE_ABOVE");
    XRaiseWindow(x, a);
    ok(shows(200, 220) == 'g', "one that raises itself goes over the others");
    XLowerWindow(x, a);
    ok(shows(200, 220) == 'r', "and under them as it lowers itself");
    XRaiseWindow(x, a);
    c.sibling = b;
    c.stack_mode = Below;
    XConfigureWindow(x, a, CWSibling | CWStackMode, &c);
    ok(shows(200, 220) == 'r', "or right under another window");
    c.sibling = b;
    c.stack_mode = Above;
    c.x = 110;
    XConfigureWindow(x, a, CWX | CWSibling | CWStackMode, &c);
    ok(shows(200, 220) == 'g', "or over it, as it moves");

    XDestroyWindow(x, a);
    XDestroyWindow(x, b);
    a = window(0x00ff00, false);
    XMapWindow(x, a);
    ask(a, 1, "_NET_WM_STATE_ABOVE");
    b = window(0xff0000, false);
    show(b);
    ok(shows(200, 220) == 'g', "or right as it shows");
    XDestroyWindow(x, a);
    XDestroyWindow(x, b);
    XSync(x, False);
    usleep(300000);
    ok(focused_when_asking_as_it_shows(),
       "one that asks for the focus as it shows gets it");

    unlink(argv[1]);
    key(KEY_LEFTMETA, true);
    key(KEY_LEFTMETA, false);
    ok(made(argv[1]), "a key tapped alone does as another");
    key(KEY_LEFTMETA, true);
    key(KEY_F9, true);
    key(KEY_F9, false);
    key(KEY_LEFTMETA, false);
    ok(made(argv[2]) && access(argv[1], F_OK),
       "held with another key it doesn't");
    XCloseDisplay(x);
    printf("1..%d\n", tests);
    return failed;
}
