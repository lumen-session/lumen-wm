/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Popups of X11 clients are over one another as they came, but what is behind
   a translucent one (class lumen-backdrop, as a notification's) stays behind
   it, also when it is the last to be drawn. Prints TAP. */

#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-screencopy-unstable-v1-client-protocol.h"

static struct wl_display *dpy;
static struct wl_shm *shm;
static struct wl_output *output;
static struct zwlr_screencopy_manager_v1 *screencopy;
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
}
static void global_remove(void *data, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static Window popup(const char *class, unsigned long colour, int px, int py)
{
    XSetWindowAttributes a = {
        .override_redirect = True, .background_pixel = colour
    };
    XClassHint hint = { "test", (char*)class };
    const Window w = XCreateWindow(x, DefaultRootWindow(x), px, py, 200, 100,
                                   0, CopyFromParent, InputOutput,
                                   CopyFromParent,
                                   CWOverrideRedirect | CWBackPixel, &a);

    XSetClassHint(x, w, &hint);
    return w;
}

static void show(Window w)
{
    XMapWindow(x, w);
    XSync(x, False);
    usleep(300000);
}

int main(void)
{
    struct wl_registry *r;
    Window back, card, menu;

    if (!(dpy = wl_display_connect(NULL)) || !(x = XOpenDisplay(NULL)))
        return 1;
    r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!shm || !output || !screencopy) {
        printf("Bail out! a global is missing\n");
        return 1;
    }

    card = popup("test", 0x00ff00, 100, 100);
    back = popup("lumen-backdrop", 0xff0000, 120, 120);
    XLowerWindow(x, back);
    show(card);
    ok(shows(150, 150) == 'g', "a popup shows");
    show(back);
    ok(shows(150, 150) == 'g', "what is behind it doesn't cover it");
    ok(shows(310, 210) == 'r', "but shows where it is alone");
    menu = popup("test", 0xff0000, 100, 100);
    show(menu);
    ok(shows(150, 150) == 'r', "a popup after them is over both");
    XCloseDisplay(x);
    printf("1..%d\n", tests);
    return failed;
}
