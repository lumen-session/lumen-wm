/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The menu of an X11 program, which grabs the pointer to hear of a click
   anywhere and close: also of one on a Wayland window or on the desktop,
   which only closes it, as on X11. Prints TAP. */

#define _GNU_SOURCE
#include "client.h"
#include <X11/Xlib.h>

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#define MENU 100                /* its side, at 50,50 */

static struct zwlr_virtual_pointer_manager_v1 *manager;
static struct zwlr_virtual_pointer_v1 *vptr;
static Display *x;
static int presses, releases;   /* that the Wayland window heard */
static int width, height;       /* of the screen */

static void m_global(void *d, struct wl_registry *r, uint32_t name,
                     const char *i, uint32_t v)
{
    if (!strcmp(i, zwlr_virtual_pointer_manager_v1_interface.name))
        manager = wl_registry_bind(r, name,
            &zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void m_gone(void *d, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener m_listener = { m_global, m_gone };

static void p_enter(void *d, struct wl_pointer *p, uint32_t s,
                    struct wl_surface *w, wl_fixed_t px, wl_fixed_t py) {}
static void p_leave(void *d, struct wl_pointer *p, uint32_t s,
                    struct wl_surface *w) {}
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t px,
                     wl_fixed_t py) {}
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t,
                     uint32_t b, uint32_t state)
{
    if (state) ++presses; else ++releases;
}
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a,
                   wl_fixed_t v) {}
static const struct wl_pointer_listener p_listener = {
    p_enter, p_leave, p_motion, p_button, p_axis
};

static void click(int px, int py)
{
    presses = releases = 0;
    zwlr_virtual_pointer_v1_motion_absolute(vptr, ++c_time, px, py, width,
                                            height);
    zwlr_virtual_pointer_v1_frame(vptr);
    run_for(60);
    zwlr_virtual_pointer_v1_button(vptr, ++c_time, 272, 1);
    zwlr_virtual_pointer_v1_frame(vptr);
    run_for(60);
    zwlr_virtual_pointer_v1_button(vptr, ++c_time, 272, 0);
    zwlr_virtual_pointer_v1_frame(vptr);
    run_for(250);
}

static Window menu_open(bool grabs)
{
    XSetWindowAttributes a = { .override_redirect = True,
                               .background_pixel = 0x8080ff,
                               .event_mask = ButtonPressMask };
    Window w = XCreateWindow(x, DefaultRootWindow(x), 50, 50, MENU, MENU, 0,
                             CopyFromParent, InputOutput, CopyFromParent,
                             CWOverrideRedirect | CWBackPixel | CWEventMask,
                             &a);

    XMapRaised(x, w);
    XSync(x, False);
    run_for(300);
    if (grabs && XGrabPointer(x, w, True, ButtonPressMask, GrabModeAsync,
                              GrabModeAsync, None, None, CurrentTime))
        printf("# no grab\n");
    XSync(x, False);
    return w;
}

static void menu_close(Window w)
{
    XUngrabPointer(x, CurrentTime);
    XDestroyWindow(x, w);
    XSync(x, False);
    run_for(200);
}

/*! The presses that the X11 program heard, all of them at px, py. */
static int heard(int px, int py)
{
    XEvent e;
    int n = 0;

    XSync(x, False);
    while (XCheckTypedEvent(x, ButtonPress, &e)) {
        printf("# X11 heard a press at %d,%d\n", e.xbutton.x_root,
               e.xbutton.y_root);
        if (abs(e.xbutton.x_root - px) > 1 || abs(e.xbutton.y_root - py) > 1)
            return -1;
        ++n;
    }
    return n;
}

int main(void)
{
    struct wl_registry *r;
    XSetWindowAttributes a = { .event_mask = ButtonPressMask };
    Window m, under;
    Win w;

    setup();
    r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &m_listener, NULL);
    wl_display_roundtrip(dpy);
    x = XOpenDisplay(NULL);
    if (!manager || !x) return 1;
    width = DisplayWidth(x, DefaultScreen(x));
    height = DisplayHeight(x, DefaultScreen(x));
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager,
                                                                  seat);
    wl_display_roundtrip(dpy);

    m = menu_open(true);
    click(80, 80);
    ok(heard(80, 80) == 1, "a click in the menu is the menu's");
    click(400, 300);
    ok(heard(400, 300) == 1, "it hears of one on the desktop");
    menu_close(m);

    /* an X11 window that the Wayland one covers */
    under = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, width, height,
                                0, 0, 0x202020);
    XChangeWindowAttributes(x, under, CWEventMask, &a);
    XMapWindow(x, under);
    XSync(x, False);
    run_for(400);
    win_open(&w, "lumen-test", 0x404040);
    xdg_toplevel_set_maximized(w.top);
    run_for(400);
    wl_pointer_add_listener(wl_seat_get_pointer(seat), &p_listener, NULL);
    run_for(100);
    click(400, 300);
    ok(presses == 1 && releases == 1 && !heard(400, 300),
       "a Wayland window hears a click with no menu open");

    m = menu_open(true);
    click(400, 300);
    ok(heard(400, 300) == 1, "the menu hears of one on a Wayland window");
    ok(!presses && !releases, "which doesn't, as it closes the menu");
    click(400, 300);
    ok(presses == 1 && releases == 1,
       "but it isn't kept from the next ones by a menu that stays");
    heard(400, 300);
    menu_close(m);
    click(400, 300);
    ok(presses == 1 && releases == 1 && !heard(400, 300),
       "nor from any once it is closed");

    m = menu_open(false);
    click(400, 300);
    ok(presses == 1 && releases == 1 && !heard(400, 300),
       "a popup that grabs nothing takes no click");
    menu_close(m);

    m = menu_open(true);
    click(400, 300);
    ok(heard(400, 300) == 1 && !presses, "a second menu is told as the first");
    menu_close(m);
    XDestroyWindow(x, under);
    XCloseDisplay(x);
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
