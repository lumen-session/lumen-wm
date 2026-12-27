/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The shelf under a virtual pointer: a click on its clock opens the calendar,
   also when what is behind its islands (OB_CANVAS_BACKDROP, which takes no
   input) is there because the shelf is translucent. lumen_state_v1 says how
   many of Lumen's own windows show. Prints TAP. */

#define _GNU_SOURCE
#include <dirent.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>

#include "lumen-state-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

static struct wl_display *dpy;
static struct zwlr_virtual_pointer_manager_v1 *manager;
static struct zwlr_virtual_pointer_v1 *vptr;
static struct lumen_state_v1 *state;
static int screen_w, screen_h, tests, failed;
static unsigned popups;
static uint32_t now;

static void ok(bool pass, const char *what)
{
    printf("%sok %d - %s\n", pass ? "" : "not ", ++tests, what);
    if (!pass) failed = 1;
}

static void s_screen(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                     int32_t w, int32_t h) { screen_w = w; screen_h = h; }
static void s_workarea(void *d, struct lumen_state_v1 *s, int32_t x,
                       int32_t y, int32_t w, int32_t h) {}
static void s_desktops(void *d, struct lumen_state_v1 *s, uint32_t n,
                       uint32_t c) {}
static void s_focus(void *d, struct lumen_state_v1 *s, uint32_t n) {}
static void s_popups(void *d, struct lumen_state_v1 *s, uint32_t n)
{
    popups = n;
}
static void s_window(void *d, struct lumen_state_v1 *s, struct wl_surface *w,
                     uint32_t st, int32_t desk, int32_t stack,
                     const char *title) {}
static void s_box(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                  int32_t w, int32_t h) {}
static void s_done(void *d, struct lumen_state_v1 *s) {}
static const struct lumen_state_v1_listener state_listener = {
    .screen = s_screen, .workarea = s_workarea, .desktops = s_desktops,
    .focus = s_focus, .popups = s_popups, .window = s_window,
    .frame = s_box, .client = s_box, .done = s_done
};

static void global(void *data, struct wl_registry *r, uint32_t name,
                   const char *i, uint32_t version)
{
    if (!strcmp(i, lumen_state_v1_interface.name)) {
        state = wl_registry_bind(r, name, &lumen_state_v1_interface, 1);
        lumen_state_v1_add_listener(state, &state_listener, NULL);
    } else if (!strcmp(i, zwlr_virtual_pointer_manager_v1_interface.name))
        manager = wl_registry_bind(r, name,
            &zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void global_remove(void *data, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static unsigned count(void)
{
    lumen_state_v1_refresh(state);
    wl_display_roundtrip(dpy);
    return popups;
}

static bool becomes(unsigned n)
{
    int i;

    for (i = 0; i < 30; ++i) {
        if (count() == n) return true;
        usleep(100000);
    }
    return false;
}

static void click(int x, int y)
{
    zwlr_virtual_pointer_v1_motion_absolute(vptr, ++now, x, y, screen_w,
                                            screen_h);
    zwlr_virtual_pointer_v1_frame(vptr);
    zwlr_virtual_pointer_v1_button(vptr, ++now, BTN_LEFT, 1);
    zwlr_virtual_pointer_v1_frame(vptr);
    zwlr_virtual_pointer_v1_button(vptr, ++now, BTN_LEFT, 0);
    zwlr_virtual_pointer_v1_frame(vptr);
    wl_display_roundtrip(dpy);
}

/*! How many children of Lumen ended without it taking notice. */
static int zombies(void)
{
    struct ucred lumen;
    socklen_t len = sizeof(lumen);
    struct dirent *e;
    DIR *proc;
    int n = 0;

    if (getsockopt(wl_display_get_fd(dpy), SOL_SOCKET, SO_PEERCRED, &lumen,
                   &len) || !(proc = opendir("/proc")))
        return -1;
    while ((e = readdir(proc))) {
        char path[64], stat[512], *end, how;
        int parent;
        FILE *f;

        if (!atoi(e->d_name)) continue;
        snprintf(path, sizeof(path), "/proc/%d/stat", atoi(e->d_name));
        if (!(f = fopen(path, "r"))) continue;
        /* its name, in brackets, may have anything in it */
        if (fgets(stat, sizeof(stat), f) && (end = strrchr(stat, ')')) &&
            sscanf(end + 1, " %c %d", &how, &parent) == 2 &&
            parent == lumen.pid && how == 'Z')
            ++n;
        fclose(f);
    }
    closedir(proc);
    return n;
}

int main(void)
{
    struct wl_registry *r;
    unsigned before;
    int x, y, i;
    bool opened = false;

    if (!(dpy = wl_display_connect(NULL))) return 1;
    r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!state || !manager) {
        printf("Bail out! no lumen_state_v1 or virtual pointer\n");
        return 1;
    }
    vptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager,
                                                                  NULL);
    count();
    /* the islands come up a moment after Lumen */
    usleep(1500000);
    before = count();
    ok(before > 0, "the shelf shows");
    /* with nothing but the launcher and the clock on it, in the middle of the
       bottom edge, some point right of the middle is the clock */
    y = screen_h - 44;
    for (x = screen_w / 2; x < screen_w / 2 + 60 && !opened; x += 20) {
        click(x, y);
        usleep(200000);
        opened = count() > before;
    }
    ok(opened, "a click on the clock opens the calendar");
    click(screen_w / 2, screen_h / 8);
    ok(becomes(before), "a click outside closes it");
    /* one that ended this moment may still be there */
    for (i = 0; i < 20 && zombies() != 0; ++i) usleep(100000);
    ok(i < 20, "the commands the shelf ran are gone once they end");
    printf("1..%d\n", tests);
    return failed;
}
