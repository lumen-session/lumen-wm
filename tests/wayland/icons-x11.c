/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The icons of X11 windows, _NET_WM_ICON or else the pixmap of WM_HINTS, in
   the title bar and on the shelf; and what isn't an icon there.
   icons-x11 [PID]: a file with the process of Xwayland. Prints TAP. */

#define _GNU_SOURCE
#include <signal.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "client.h"

#define PINK  0xff00ff
#define GREEN 0x00ff00
#define SHELF 100               /* the shelf is within so much of the bottom */

static Display *x;

static bool icon(uint32_t color)
{
    int bar, tile;

    XSync(x, False);
    run_for(500);
    bar = shown(color, 0, -SHELF);
    tile = shown(color, -SHELF, 0);
    printf("# %06x: %d pixels in the title bar, %d in the shelf\n", color,
           bar, tile);
    return bar > 50 && tile > 200;
}

/*! Sets _NET_WM_ICON to N numbers: a W x H icon of a colour, or as much of
  it as they hold. */
static void set_icon(Window w, unsigned long width, unsigned long height,
                     uint32_t color, int n)
{
    long *data = malloc(n * sizeof(long));
    const int chunk = 60000;
    int i;

    for (i = 0; i < n; ++i) data[i] = 0xff000000ul | color;
    if (n > 0) data[0] = width;
    if (n > 1) data[1] = height;
    for (i = 0; i < n || !i; i += chunk)
        XChangeProperty(x, w, XInternAtom(x, "_NET_WM_ICON", False),
                        XA_CARDINAL, 32, i ? PropModeAppend : PropModeReplace,
                        (unsigned char*)(data + i),
                        n - i < chunk ? n - i : chunk);
    free(data);
}

/*! As many icons of one pixel, all different, as fit in what is read. */
static void set_icons(Window w, int n)
{
    long *data = malloc(n * 3 * sizeof(long));
    const int chunk = 60000;
    int i;

    for (i = 0; i < n; ++i) {
        data[i * 3] = data[i * 3 + 1] = 1;
        data[i * 3 + 2] = i;
    }
    for (i = 0; i < n * 3; i += chunk)
        XChangeProperty(x, w, XInternAtom(x, "_NET_WM_ICON", False),
                        XA_CARDINAL, 32, i ? PropModeAppend : PropModeReplace,
                        (unsigned char*)(data + i),
                        n * 3 - i < chunk ? n * 3 - i : chunk);
    XSync(x, False);
    free(data);
}

/*! The longest that the compositor takes to answer in the next second, in
  ms. */
static int answer(void)
{
    const uint64_t end = now_ms() + 1000;
    uint64_t t, worst = 0;

    while ((t = now_ms()) < end) {
        wl_display_roundtrip(dpy);
        if (now_ms() - t > worst) worst = now_ms() - t;
        usleep(1000);
    }
    printf("# %d ms\n", (int)worst);
    return worst;
}

static Window window(void)
{
    XSizeHints h = { .flags = PPosition | PSize };
    XClassHint c = { "icons", "Icons" };
    /* away from the pointer, which would be over the icon */
    const Window w = XCreateSimpleWindow(x, DefaultRootWindow(x), 400, 200,
                                         300, 200, 0, 0, 0x404040);

    XSetWMNormalHints(x, w, &h);
    XSetClassHint(x, w, &c);
    XStoreName(x, w, "icons");
    return w;
}

static Pixmap pixmap(Window w, int size, int depth, unsigned long color)
{
    const Pixmap p = XCreatePixmap(x, w, size, size, depth);
    const GC gc = XCreateGC(x, p, 0, NULL);

    XSetForeground(x, gc, color);
    XFillRectangle(x, p, gc, 0, 0, size, size);
    XFreeGC(x, gc);
    return p;
}

int main(int argc, char **argv)
{
    XWMHints h = { .flags = IconPixmapHint | IconMaskHint };
    long two[2] = { 16, 16 };
    Window w;
    FILE *f;
    int i, ms, pid = 0;

    setup();
    if (!(x = XOpenDisplay(NULL))) return 2;
    /* the first window of this Xwayland */
    w = window();
    set_icon(w, 32, 32, PINK, 2 + 32 * 32);
    XMapWindow(x, w);
    ok(icon(PINK), "a window has the icon it says");
    set_icon(w, 48, 48, GREEN, 2 + 48 * 48);
    ok(icon(GREEN) && !shown(PINK, 0, 0), "another one when it changes it");

    /* nothing of these can be shown */
    set_icon(w, 0xffffffff, 0xffffffff, PINK, 1000);
    ok(!icon(PINK) && !shown(GREEN, 0, 0),
       "one that says it is larger than it is isn't read");
    set_icon(w, 65536, 65536, PINK, 1000);
    ok(!icon(PINK), "nor one whose size wraps around");
    set_icon(w, 0, 0, PINK, 1000);
    ok(!icon(PINK), "nor an empty one");
    set_icon(w, 16, 16, PINK, 1);
    ok(!icon(PINK), "nor half a size");
    XChangeProperty(x, w, XInternAtom(x, "_NET_WM_ICON", False), XA_STRING, 8,
                    PropModeReplace, (unsigned char*)two, sizeof(two));
    ok(!icon(PINK), "nor what isn't numbers");
    set_icon(w, 5000, 100, PINK, 2 + 5000 * 100);
    ok(!icon(PINK), "nor one that is out of this world");
    set_icon(w, 5000, 5000, PINK, 2 + 5000 * 5000);
    icon(PINK);
    set_icon(w, 32, 32, GREEN, 2 + 32 * 32);
    ok(icon(GREEN), "and it goes on after them");
    /* all at once, as they show */
    XUnmapWindow(x, w);
    XSync(x, False);
    run_for(300);
    set_icons(w, 300000);
    run_for(300);
    XMapWindow(x, w);
    XSync(x, False);
    ok(answer() < 2000, "a great many icons don't hold it");
    /* and again and again */
    for (i = 0; i < 200; ++i)
        XChangeProperty(x, w, XInternAtom(x, "_NET_WM_ICON", False),
                        XA_CARDINAL, 32, PropModeAppend,
                        (unsigned char*)two, 1);
    XSync(x, False);
    ok(answer() < 1000, "nor do changes one after the other");
    for (i = 0; i < 200; ++i) {
        h.flags = i % 2 ? InputHint : 0;
        XSetWMHints(x, w, &h);
    }
    h.flags = IconPixmapHint | IconMaskHint;
    XSync(x, False);
    ok(answer() < 1000, "nor those of its hints");
    set_icon(w, 32, 32, GREEN, 2 + 32 * 32);
    ok(icon(GREEN), "and the last one counts");
    /* one that has the server for itself, so that nobody else is answered */
    set_icon(w, 32, 32, PINK, 2 + 32 * 32);
    XGrabServer(x);
    XSync(x, False);
    ok(answer() < 500, "nor does one that keeps the X server busy");
    XUngrabServer(x);
    ok(icon(PINK), "whose icon comes when it lets go");
    if (argc > 1 && (f = fopen(argv[1], "r"))) {
        if (fscanf(f, "%d", &pid) != 1) pid = 0;
        fclose(f);
    }
    if (pid > 0) {
        set_icon(w, 32, 32, GREEN, 2 + 32 * 32);
        XSync(x, False);
        /* wlroots looks at every property at once, and waits for it; Lumen
           reads the icon a little later */
        run_for(50);
        kill(pid, SIGSTOP);
        /* also when nobody answers this program either */
        if (!fork()) {
            sleep(3);
            kill(pid, SIGCONT);
            _exit(0);
        }
        ms = answer();
        kill(pid, SIGCONT);
        ok(ms < 500, "nor an X server that hangs");
        ok(icon(GREEN), "and the icon comes when it goes on");
    }
    XDestroyWindow(x, w);
    XSync(x, False);
    run_for(300);

    w = window();
    h.icon_pixmap = pixmap(w, 32, DefaultDepth(x, DefaultScreen(x)), PINK);
    h.icon_mask = pixmap(w, 32, 1, 1);
    XSetWMHints(x, w, &h);
    XMapWindow(x, w);
    ok(icon(PINK), "one without it has the pixmap of its hints");
    h.icon_pixmap = pixmap(w, 32, DefaultDepth(x, DefaultScreen(x)), GREEN);
    XSetWMHints(x, w, &h);
    ok(icon(GREEN), "and another when they change");
    h.icon_pixmap = pixmap(w, 32, DefaultDepth(x, DefaultScreen(x)), PINK);
    XDestroyWindow(x, w);
    w = window();
    h.icon_mask = pixmap(w, 32, 1, 0);
    XSetWMHints(x, w, &h);
    XMapWindow(x, w);
    ok(!icon(PINK), "but not where its mask is clear");
    XDestroyWindow(x, w);
    w = window();
    h.icon_mask = pixmap(w, 16, 1, 1);
    XSetWMHints(x, w, &h);
    XMapWindow(x, w);
    ok(!icon(PINK), "nor with a mask of another size");
    XDestroyWindow(x, w);
    w = window();
    h.icon_pixmap = 12345;
    XSetWMHints(x, w, &h);
    XMapWindow(x, w);
    set_icon(w, 32, 32, GREEN, 2 + 32 * 32);
    ok(icon(GREEN), "nor one that isn't there, which harms nothing");

    XCloseDisplay(x);
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
    printf("1..%d\n", tests);
    return failed;
}
