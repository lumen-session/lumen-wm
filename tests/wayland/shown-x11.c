/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   X11 windows whose first picture comes before wlroots knows which window it
   is of show too, though they draw nothing more. Lumen runs with late-x11.so.
   Prints TAP. */

#define _GNU_SOURCE
#include "client.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>

static Display *x;

static Window open_window(bool popup, unsigned long color)
{
    XSetWindowAttributes a = { .override_redirect = popup,
                               .background_pixel = color };
    Window w = XCreateWindow(x, DefaultRootWindow(x), 100, 100, 200, 150, 0,
                             CopyFromParent, InputOutput, CopyFromParent,
                             CWOverrideRedirect | CWBackPixel, &a);
    XClassHint class = { "shown", "Shown" };

    XSetClassHint(x, w, &class);
    XMapWindow(x, w);
    XFlush(x);
    return w;
}

int main(void)
{
    Window w;

    setup();
    if (!(x = XOpenDisplay(NULL))) {
        printf("1..0 # SKIP no X11\n");
        return 0;
    }
    run_for(500);
    w = open_window(false, 0x446644);
    ok(WAIT(shown(0x446644, 0, 0) > 10000),
       "a window that was drawn too early shows");
    XDestroyWindow(x, w);
    XFlush(x);
    run_for(600);
    w = open_window(true, 0x994499);
    ok(WAIT(shown(0x994499, 0, 0) > 10000), "and so does a popup");
    XDestroyWindow(x, w);
    XCloseDisplay(x);
    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
