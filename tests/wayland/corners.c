/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Round corners and the coloured line around a window, with the theme and the
   picom.conf that run.sh writes (a green line of 6 and corners of 20): the
   line follows the corners, with the focus, without it, and as the window
   changes. And who has a frame, by KDE's protocol, which GTK 3 speaks.
   "corners square" is for no OpenGL: nothing is rounded there. Prints TAP. */

#define _GNU_SOURCE
#include "client.h"

#define LINE 6
#define ROUND 20
#define FOCUSED 0x00ff00
#define UNFOCUSED 0x008000

/* KDE's server-decoration, as far as it is used here */
static const struct wl_interface kde_decoration;
static const struct wl_interface *kde_types[] = {
    &kde_decoration, &wl_surface_interface, NULL
};
static const struct wl_message kde_create = { "create", "no", kde_types };
static const struct wl_message kde_default = { "default_mode", "u",
                                               kde_types + 2 };
static const struct wl_interface kde_manager = {
    "org_kde_kwin_server_decoration_manager", 1, 1, &kde_create, 1,
    &kde_default
};
static const struct wl_message kde_requests[] = {
    { "release", "", kde_types + 2 }, { "request_mode", "u", kde_types + 2 }
};
static const struct wl_message kde_mode = { "mode", "u", kde_types + 2 };
static const struct wl_interface kde_decoration = {
    "org_kde_kwin_server_decoration", 1, 2, kde_requests, 1, &kde_mode
};
static struct wl_proxy *kde;
static uint32_t kde_says;

static void kde_says_default(void *d, struct wl_proxy *p, uint32_t mode)
{
    kde_says = mode;
}
static void (*kde_listener[])(void) = { (void (*)(void))kde_says_default };

static void k_global(void *d, struct wl_registry *r, uint32_t name,
                     const char *i, uint32_t version)
{
    if (strcmp(i, kde_manager.name)) return;
    kde = wl_registry_bind(r, name, &kde_manager, 1);
    wl_proxy_add_listener(kde, kde_listener, NULL);
}
static const struct wl_registry_listener k_registry_listener = {
    k_global, c_global_remove
};

/* the picture, and where in it something green is */
static Shot shot;
static int left, top, right, bottom, greens;

static uint32_t at(int x, int y)
{
    /* three bytes or four for each */
    const uint8_t *p = (uint8_t*)shot.pixels + y * shot.stride +
        x * (shot.stride / shot.w);

    if (x < 0 || y < 0 || x >= (int)shot.w || y >= (int)shot.h) return 0;
    return p[0] | p[1] << 8 | p[2] << 16;
}

static void look(uint32_t color)
{
    struct zwlr_screencopy_frame_v1 *f =
        zwlr_screencopy_manager_v1_capture_output(screencopy, 0, output);
    int x, y;

    if (shot.buffer) {
        munmap(shot.pixels, shot.stride * shot.h);
        wl_buffer_destroy(shot.buffer);
    }
    memset(&shot, 0, sizeof(shot));
    zwlr_screencopy_frame_v1_add_listener(f, &c_shot_listener, &shot);
    WAIT(shot.done);
    zwlr_screencopy_frame_v1_destroy(f);
    left = top = 1 << 20;
    right = bottom = greens = 0;
    for (y = 0; y < (int)shot.h; ++y)
        for (x = 0; x < (int)shot.w; ++x)
            if (c_alike(at(x, y), color)) {
                ++greens;
                if (x < left) left = x;
                if (x >= right) right = x + 1;
                if (y < top) top = y;
                if (y >= bottom) bottom = y + 1;
            }
}

/*! How many corners have that colour, so far from both of their sides. */
static int corners_with(uint32_t color, int in)
{
    return c_alike(at(left + in, top + in), color) +
        c_alike(at(right - 1 - in, top + in), color) +
        c_alike(at(left + in, bottom - 1 - in), color) +
        c_alike(at(right - 1 - in, bottom - 1 - in), color);
}

/*! The middle of the line on the diagonal, which is all inside of the frame's
  straight one, and what is out of the round and inside of it. */
static bool follows(uint32_t color)
{
    return greens && corners_with(color, 8) == 4 &&
        !corners_with(color, 2) && !corners_with(color, 14);
}

static void window(Win *w, const char *name, uint32_t color, int mode)
{
    memset(w, 0, sizeof(*w));
    w->color = color;
    w->w = 300;
    w->h = 200;
    w->surface = wl_compositor_create_surface(compositor);
    w->xdg = xdg_wm_base_get_xdg_surface(wm, w->surface);
    xdg_surface_add_listener(w->xdg, &c_xdg_listener, w);
    w->top = xdg_surface_get_toplevel(w->xdg);
    xdg_toplevel_add_listener(w->top, &c_top_listener, w);
    xdg_toplevel_set_app_id(w->top, name);
    if (mode) {
        struct wl_proxy *d = wl_proxy_marshal_constructor(
            kde, 0, &kde_decoration, NULL, w->surface);

        wl_proxy_marshal(d, 1, mode);
    }
    wl_surface_commit(w->surface);
    WAIT(w->configures);
    run_for(400);
}

static void window_close(Win *w)
{
    xdg_toplevel_destroy(w->top);
    xdg_surface_destroy(w->xdg);
    wl_surface_destroy(w->surface);
    run_for(400);
}

int main(int argc, char **argv)
{
    const bool square = argc > 1 && !strcmp(argv[1], "square");
    Win a, b;

    setup();
    wl_registry_add_listener(wl_display_get_registry(dpy),
                             &k_registry_listener, NULL);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);
    ok(kde && kde_says == 2, "KDE's protocol says that Lumen draws frames");
    if (!kde) return 1;

    window(&a, "asks", 0x404040, 2);
    look(FOCUSED);
    ok(greens > 0, "who asks for a frame through it has one");
    if (square)
        ok(corners_with(FOCUSED, 2) == 4, "square, the line is whole");
    else {
        ok(follows(FOCUSED), "the line follows the round corners");
        a.color = 0x606060;
        win_paint(&a);
        run_for(200);
        look(FOCUSED);
        ok(follows(FOCUSED), "and still does after the window draws again");
    }
    window(&b, "own", 0x202020, 1);
    look(FOCUSED);
    ok(greens == 0, "who draws its own has none");
    if (!square) {
        look(UNFOCUSED);
        ok(follows(UNFOCUSED), "without the focus, the line changes all "
           "around");
    }
    window_close(&b);
    window(&b, "says-nothing", 0x202020, 0);
    look(FOCUSED);
    ok(greens == 0, "nor has who says nothing");
    window_close(&b);
    if (!square) {
        struct zwp_virtual_keyboard_v1 *k = keyboard_new();

        /* run.sh has a key for it, and no gap: it keeps its sides, and so
           its line */
        window(&b, "tall", 0x202020, 2);
        key(k, KEY_LEFTMETA, true);
        mods(k, 1 << 6);
        key(k, KEY_T, true);
        key(k, KEY_T, false);
        key(k, KEY_LEFTMETA, false);
        mods(k, 0);
        run_for(400);
        look(FOCUSED);
        ok(bottom - top == (int)shot.h && follows(FOCUSED),
           "as tall as the screen, the line follows the corners too");
        window_close(&b);
    }
    window_close(&a);
    printf("1..%d\n", tests);
    return failed;
}
