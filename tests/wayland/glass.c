/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   A glass theme's window stays see-through: after it draws again, in its
   subsurfaces and its title bar, after fullscreen and a new theme; its popups
   stay opaque. Its decoration, and a dialog of Lumen's, is one translucent layer, and what it covers is
   not told it left the screen as it draws. With the theme and the picom.conf that run.sh writes: an
   opaque red window, the whole screen, and blue ones over it. "glass idle LOG"
   is for an opaque theme with round corners: a window nobody draws has to
   leave the opacities alone, which LOG says (opacities.c). "glass blur" is
   for the same theme with blur: one-pixel stripes behind are blurred by the
   glass of the windows over them, title bar and all, but not by the margins
   of one that draws its own shadow, which run.sh leaves undecorated, not even
   as it grows; the blur
   stays as one turns to dust. Prints
   TAP. */

#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <signal.h>
#include "client.h"

#define RED 0xff0000
#define BLUE 0x0000ff

/* where Lumen says the last window asked about is */
static struct wl_surface *asked;
static bool mine;
static struct { int x, y, w, h; } frame, client;

static void s_rect(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                   int32_t w, int32_t h) {}
static void s_desktops(void *d, struct lumen_state_v1 *s, uint32_t n,
                       uint32_t c) {}
static void s_number(void *d, struct lumen_state_v1 *s, uint32_t n) {}
static void s_window(void *d, struct lumen_state_v1 *s, struct wl_surface *w,
                     uint32_t st, int32_t desk, int32_t stack,
                     const char *title)
{
    mine = w == asked;
}
static void s_frame(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                    int32_t w, int32_t h)
{
    if (mine) frame.x = x, frame.y = y, frame.w = w, frame.h = h;
}
static void s_client(void *d, struct lumen_state_v1 *s, int32_t x, int32_t y,
                     int32_t w, int32_t h)
{
    if (mine) client.x = x, client.y = y, client.w = w, client.h = h;
}
static void s_done(void *d, struct lumen_state_v1 *s) {}
static const struct lumen_state_v1_listener state_listener = {
    .screen = s_rect, .workarea = s_rect, .desktops = s_desktops,
    .focus = s_number, .popups = s_number, .window = s_window,
    .frame = s_frame, .client = s_client, .done = s_done
};

static void locate(Win *w)
{
    asked = w->surface;
    lumen_state_v1_refresh(state);
    wl_display_roundtrip(dpy);
}

/* the picture of the screen */

static Shot shot;
static uint32_t shot_format;

static void f_buffer(void *d, struct zwlr_screencopy_frame_v1 *f,
                     uint32_t format, uint32_t w, uint32_t h, uint32_t stride)
{
    shot_format = format;
    c_shot_buffer(d, f, format, w, h, stride);
}
static const struct zwlr_screencopy_frame_v1_listener f_listener = {
    .buffer = f_buffer, .flags = c_shot_flags, .ready = c_shot_ready,
    .failed = c_shot_failed
};

static void look(void)
{
    struct zwlr_screencopy_frame_v1 *f =
        zwlr_screencopy_manager_v1_capture_output(screencopy, 0, output);

    if (shot.buffer) {
        munmap(shot.pixels, shot.stride * shot.h);
        wl_buffer_destroy(shot.buffer);
    }
    memset(&shot, 0, sizeof(shot));
    zwlr_screencopy_frame_v1_add_listener(f, &f_listener, &shot);
    WAIT(shot.done);
    zwlr_screencopy_frame_v1_destroy(f);
    if (shot.done != 1) {
        printf("Bail out! no picture of the screen\n");
        exit(2);
    }
}

/*! As 0xRRGGBB, of the picture taken last. */
static uint32_t at(int x, int y)
{
    const uint8_t *p = (uint8_t*)shot.pixels + y * shot.stride +
        x * (shot.stride / shot.w);
    const bool bgr = shot_format == WL_SHM_FORMAT_XBGR8888 ||
        shot_format == WL_SHM_FORMAT_ABGR8888 ||
        shot_format == WL_SHM_FORMAT_BGR888;

    if (x < 0 || y < 0 || x >= (int)shot.w || y >= (int)shot.h) return 0;
    return bgr ? p[0] << 16 | p[1] << 8 | p[2] : p[2] << 16 | p[1] << 8 | p[0];
}

#define R(c) ((int)((c) >> 16 & 0xff))
#define G(c) ((int)((c) >> 8 & 0xff))
#define B(c) ((int)((c) & 0xff))

static uint32_t pixel(int x, int y)
{
    run_for(300);
    look();
    return at(x, y);
}

static bool seen_through(uint32_t c)
{
    return R(c) > 40 && B(c) > 100;
}

/*! Whether somewhere in the title bar the red behind shows through its blue,
  which run.sh gave the theme. */
static bool title_seen_through(void)
{
    int x, y;

    run_for(300);
    look();
    for (y = frame.y; y < client.y; ++y)
        for (x = frame.x; x < frame.x + frame.w; ++x) {
            const uint32_t c = at(x, y);

            if (seen_through(c) && G(c) < 40) return true;
        }
    return false;
}

/*! Whether the title has around its letters the green outline that run.sh
  gives the texts. */
static bool title_outlined(void)
{
    int x, y;

    run_for(300);
    look();
    for (y = frame.y; y < client.y; ++y)
        for (x = frame.x; x < frame.x + frame.w; ++x) {
            const uint32_t c = at(x, y);

            if (G(c) > 90 && B(c) < G(c)) return true;
        }
    return false;
}

/*! Whether around the buttons, at the right end of the title bar, there is
  that outline too. */
static bool buttons_outlined(void)
{
    int x, y;

    look();
    for (y = frame.y; y < client.y; ++y)
        for (x = frame.x + frame.w - 70; x < frame.x + frame.w; ++x) {
            const uint32_t c = at(x, y);

            if (G(c) > 90 && B(c) < G(c)) return true;
        }
    return false;
}

/*! Whether no part of the decoration has one translucent layer over another:
  at 70%, the blue of one lets a red of 76 through, two of 23. */
static bool one_layer(void)
{
    int x, y, two = 0, one = 0;

    run_for(300);
    look();
    for (y = frame.y; y < frame.y + frame.h; ++y) {
        if (y >= client.y && y < client.y + client.h) continue;
        for (x = frame.x; x < frame.x + frame.w; ++x) {
            const uint32_t c = at(x, y);

            if (G(c) >= 40 || B(c) <= 100) continue;
            if (R(c) > 10 && R(c) < 40) ++two;
            else if (R(c) > 60) ++one;
        }
    }
    printf("# %d pixels of one layer, %d of two\n", one, two);
    return one > 1000 && !two;
}

/*! Whether a dialog of Lumen's, the only thing over the red, is one
  translucent layer: nothing is filled in under what it shows. At 70%, its
  blue lets a red of 76 through; over the white that fills in for a client,
  that white shows in it too. */
static bool dialog_one_layer(void)
{
    int x, y, under = 0, one = 0;

    run_for(600);
    look();
    for (y = 0; y < (int)shot.h; ++y)
        for (x = 0; x < (int)shot.w; ++x) {
            const uint32_t c = at(x, y);

            if (R(c) <= 60 || R(c) >= 100) continue;
            if (G(c) < 10 && B(c) > 100) ++one;
            else if (G(c) > 30 && B(c) > 200) ++under;
        }
    printf("# %d pixels of one layer, %d over a fill\n", one, under);
    return one > 1000 && !under;
}

/* how often a surface was told that it left the screen, or came back */
static int left, entered;
static void s_enter(void *d, struct wl_surface *s, struct wl_output *o)
{
    ++entered;
}
static void s_leave(void *d, struct wl_surface *s, struct wl_output *o)
{
    ++left;
}
static const struct wl_surface_listener watch = {
    .enter = s_enter, .leave = s_leave
};

static void blue_open(Win *w, int x, int y)
{
    win_open(w, "glass", BLUE);
    lumen_state_v1_move_resize(state, w->surface, x, y, 320, 240);
    run_for(400);
    locate(w);
}

/* how many opacities Lumen gave, and whether one was opacities.c's */
static int said(const char *log, bool *solid)
{
    FILE *f = fopen(log, "r");
    char line[512];
    int n = 0;

    if (!f) exit(2);
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, "opacity ", 8)) {
            ++n;
            if (solid && !strncmp(line + 8, "0.9999", 6)) *solid = true;
        }
    fclose(f);
    return n;
}

static int idle(const char *log)
{
    Win a;
    bool solid = false;
    int before, after;

    win_open(&a, "idle", BLUE);
    run_for(1000);
    before = said(log, &solid);
    run_for(1000);
    after = said(log, NULL);
    printf("# %d opacities, %d a second later\n", before, after);
    ok(solid, "its round corners ask for what is under it");
    ok(after == before, "a window nobody draws produces no more frames");
    printf("1..%d\n", tests);
    return failed;
}

/*! How many of the n pixels that begin at x, y differ from the one to their
  right by 20 or more, as stripes that are not blurred do. */
static int sharp(int x, int y, int n)
{
    int i, count = 0;

    for (i = 0; i < n; ++i) {
        const uint32_t a = at(x + i, y), b = at(x + i + 1, y);

        if (abs(R(a) - R(b)) >= 20 || abs(G(a) - G(b)) >= 20 ||
            abs(B(a) - B(b)) >= 20)
            ++count;
    }
    return count;
}

/*! Red and green columns, one pixel wide. */
static void stripes(Win *w)
{
    uint32_t *p;
    struct wl_buffer *b = shm_buffer(w->w, w->h, w->w * 4,
                                     WL_SHM_FORMAT_XRGB8888, &p);
    int i;

    for (i = 0; i < w->w * w->h; ++i) p[i] = i % w->w % 2 ? 0x00ff00 : RED;
    munmap(p, w->w * w->h * 4);
    wl_surface_attach(w->surface, b, 0, 0);
    wl_surface_damage(w->surface, 0, 0, w->w, w->h);
    wl_surface_commit(w->surface);
    wl_buffer_destroy(b);
}

#define MARGIN 30

static int blur(void)
{
    enum { W = 260, H = 200, WIDE = W - 2 * MARGIN, HIGH = H - 2 * MARGIN };
    Win back, a, own;
    uint32_t *p;
    struct wl_buffer *b;
    int x, y, i, n, least;

    win_open(&back, "stripes", RED);
    xdg_toplevel_set_fullscreen(back.top, NULL);
    run_for(600);
    blue_open(&a, 100, 100);
    /* it drew red as it lost the focus; from now on nothing tells it to */
    stripes(&back);
    x = client.x + client.w / 2 - 50;
    y = client.y + client.h / 2;
    run_for(600);
    look();
    n = sharp(x, y, 100);
    printf("# %06x %06x, %d sharp of 100\n", at(x, y), at(x + 1, y), n);
    ok(!n, "what is behind a glass window is blurred");
    least = frame.w;
    for (i = frame.y + 1; i < client.y - 1; ++i) {
        n = sharp(frame.x + 4, i, frame.w - 9);
        if (n < least) least = n;
    }
    printf("# %d sharp in the smoothest row of the title bar\n", least);
    ok(client.y - frame.y > 4 && least < frame.w / 20, "in its title bar too");
    n = sharp(frame.x + frame.w + 20, y, 100);
    printf("# %d sharp of 100 beside it\n", n);
    ok(n == 100, "and not beside it");

    /* one with a margin of its own around it, clear as a shadow's end */
    win_open(&own, "csd", BLUE);
    lumen_state_v1_move_resize(state, own.surface, 450, 300, WIDE, HIGH);
    run_for(600);
    xdg_surface_set_window_geometry(own.xdg, MARGIN, MARGIN, WIDE, HIGH);
    b = shm_buffer(W, H, W * 4, WL_SHM_FORMAT_ARGB8888, &p);
    for (i = 0; i < W * H; ++i) {
        const int px = i % W, py = i / W;

        p[i] = px < MARGIN || py < MARGIN || px >= W - MARGIN ||
            py >= H - MARGIN ? 0 : 0xff000000 | BLUE;
    }
    munmap(p, W * H * 4);
    wl_surface_attach(own.surface, b, 0, 0);
    wl_surface_damage(own.surface, 0, 0, W, H);
    wl_surface_commit(own.surface);
    run_for(400);
    /* and again, as it was told of the focus */
    stripes(&back);
    run_for(600);
    locate(&own);
    x = client.x + client.w / 2 - 50;
    y = client.y + client.h / 2;
    look();
    printf("# frame %d %d %d %d, client %d %d %d %d, %d sharp inside, "
           "%d in the margin\n", frame.x, frame.y, frame.w, frame.h,
           client.x, client.y, client.w, client.h, sharp(x, y, 100),
           sharp(client.x + client.w + 5, y, 20));
    ok(client.w == WIDE && !sharp(x, y, 100),
       "one that draws its own shadow is glass too");
    ok(sharp(client.x + client.w + 5, y, 20) == 20,
       "but not the margin of its shadow");
    /* made taller, and not drawn again yet */
    own.mute = true;
    n = own.configures;
    lumen_state_v1_move_resize(state, own.surface, 450, 300, WIDE, HIGH + 60);
    run_for(600);
    look();
    printf("# %d configures, %d sharp below it\n", own.configures - n,
           sharp(x, client.y + HIGH + 10, 100));
    ok(own.configures > n && !sharp(x, y, 100) &&
       sharp(x, client.y + HIGH + 10, 100) == 100,
       "nor below it as it grows, before it draws");

    /* it turns to dust from the left, so its right side is still whole */
    locate(&a);
    x = client.x + client.w - 40;
    y = client.y + client.h / 2;
    wl_surface_attach(a.surface, NULL, 0, 0);
    wl_surface_commit(a.surface);
    run_for(200);
    look();
    printf("# %06x %06x, %d sharp of 30\n", at(x, y), at(x + 1, y),
           sharp(x, y, 30));
    ok(B(at(x, y)) > 100 && !sharp(x, y, 30), "and as it turns to dust");

    printf("1..%d\n", tests);
    return failed;
}

static void popup_configure(void *d, struct xdg_surface *x, uint32_t serial)
{
    uint32_t *p;
    struct wl_buffer *b = shm_buffer(40, 40, 160, WL_SHM_FORMAT_XRGB8888, &p);
    int i;

    for (i = 0; i < 40 * 40; ++i) p[i] = BLUE;
    munmap(p, 160 * 40);
    xdg_surface_ack_configure(x, serial);
    wl_surface_attach(d, b, 0, 0);
    wl_surface_damage(d, 0, 0, 40, 40);
    wl_surface_commit(d);
    wl_buffer_destroy(b);
}
static const struct xdg_surface_listener popup_listener = { popup_configure };

static void popup_place(void *d, struct xdg_popup *p, int32_t x, int32_t y,
                        int32_t w, int32_t h) {}
static void popup_done(void *d, struct xdg_popup *p) {}
static const struct xdg_popup_listener popup_events = {
    .configure = popup_place, .popup_done = popup_done
};

static void sub_global(void *d, struct wl_registry *r, uint32_t name,
                       const char *i, uint32_t version)
{
    if (!strcmp(i, wl_subcompositor_interface.name))
        *(struct wl_subcompositor**)d =
            wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
}
static const struct wl_registry_listener sub_listener = {
    sub_global, c_global_remove
};

int main(int argc, char **argv)
{
    Win red, a, b;
    struct wl_subcompositor *subcompositor = NULL;
    struct wl_registry *registry;
    struct wl_surface *sub_surface, *popup_surface;
    struct wl_subsurface *sub;
    struct xdg_positioner *pos;
    struct xdg_surface *px;
    struct xdg_popup *popup;
    struct wl_buffer *sb;
    struct zwp_virtual_keyboard_v1 *k;
    uint32_t *p, c;
    FILE *f;
    int i, x, y, before;

    setup();
    if (argc > 2 && !strcmp(argv[1], "idle")) return idle(argv[2]);
    if (argc < 2) return 2;
    lumen_state_v1_add_listener(state, &state_listener, NULL);
    if (!strcmp(argv[1], "blur")) return blur();
    /* client.h does not bind the subcompositor */
    registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(registry, &sub_listener, &subcompositor);
    wl_display_roundtrip(dpy);
    if (!subcompositor) return 2;

    win_open(&red, "red", RED);
    xdg_toplevel_set_fullscreen(red.top, NULL);
    run_for(600);

    /* run.sh has W-F12 show a menu there is none of: Lumen says so */
    k = keyboard_new();
    mods(k, 1 << 6);
    key(k, KEY_F12, true);
    key(k, KEY_F12, false);
    mods(k, 0);
    ok(dialog_one_layer(), "a dialog of Lumen's is one translucent layer");
    key(k, KEY_ESC, true);
    key(k, KEY_ESC, false);
    run_for(600);

    blue_open(&a, 100, 100);

    /* right of the middle, clear of what is added below */
    x = client.x + client.w / 2;
    y = client.y + client.h / 2;
    c = pixel(x, y);
    printf("# %06x\n", c);
    ok(seen_through(c), "a window of a glass theme is seen through");
    ok(title_seen_through(), "and so is its title bar, with no new drawing");
    ok(title_outlined(), "its title has the outline of the texts");
    ok(buttons_outlined(), "and so have its buttons");

    for (i = 0; i < 3; ++i) {
        win_paint(&a);
        run_for(100);
    }
    c = pixel(x, y);
    printf("# %06x\n", c);
    ok(seen_through(c), "still after it draws three more times");

    /* a subsurface below the window, over nothing but the red */
    xdg_surface_set_window_geometry(a.xdg, 0, 0, a.w, a.h);
    sub_surface = wl_compositor_create_surface(compositor);
    sub = wl_subcompositor_get_subsurface(subcompositor, sub_surface,
                                          a.surface);
    wl_subsurface_set_position(sub, 20, a.h + 40);
    wl_subsurface_set_desync(sub);
    sb = shm_buffer(40, 40, 160, WL_SHM_FORMAT_XRGB8888, &p);
    for (i = 0; i < 40 * 40; ++i) p[i] = BLUE;
    wl_surface_attach(sub_surface, sb, 0, 0);
    wl_surface_commit(sub_surface);
    wl_surface_commit(a.surface);
    run_for(400);
    locate(&a);
    wl_surface_damage(sub_surface, 0, 0, 40, 40);
    wl_surface_commit(sub_surface);
    c = pixel(client.x + 40, client.y + a.h + 60);
    printf("# %06x\n", c);
    ok(seen_through(c), "a subsurface of it too, after it commits");
    wl_subsurface_destroy(sub);
    wl_surface_destroy(sub_surface);

    xdg_toplevel_set_fullscreen(a.top, NULL);
    run_for(600);
    c = pixel(x, y);
    printf("# %06x\n", c);
    ok(R(c) == 0 && B(c) > 100, "fullscreen, it is opaque");
    xdg_toplevel_unset_fullscreen(a.top);
    run_for(600);
    locate(&a);
    x = client.x + client.w / 2;
    y = client.y + client.h / 2;
    c = pixel(x, y);
    printf("# %06x\n", c);
    ok(seen_through(c), "and seen through again after");

    popup_surface = wl_compositor_create_surface(compositor);
    px = xdg_wm_base_get_xdg_surface(wm, popup_surface);
    xdg_surface_add_listener(px, &popup_listener, popup_surface);
    pos = xdg_wm_base_create_positioner(wm);
    xdg_positioner_set_size(pos, 40, 40);
    xdg_positioner_set_anchor_rect(pos, client.w + 40, 20, 1, 1);
    xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    popup = xdg_surface_get_popup(px, a.xdg, pos);
    xdg_popup_add_listener(popup, &popup_events, NULL);
    xdg_positioner_destroy(pos);
    wl_surface_commit(popup_surface);
    run_for(400);
    c = pixel(client.x + client.w + 60, client.y + 40);
    printf("# %06x\n", c);
    ok(R(c) == 0 && B(c) > 100, "a popup of it is opaque");
    xdg_popup_destroy(popup);
    xdg_surface_destroy(px);
    wl_surface_destroy(popup_surface);

    /* a window wholly under a see-through one is still on the screen, however
       often that one, or a subsurface of it, draws */
    {
        Win under;
        struct wl_surface *top;
        struct wl_subsurface *s;
        uint32_t *q;
        struct wl_buffer *tb;

        win_open(&under, "under", RED);
        lumen_state_v1_move_resize(state, under.surface, 500, 400, 100, 80);
        run_for(400);
        wl_surface_add_listener(under.surface, &watch, NULL);
        xdg_toplevel_set_maximized(a.top);
        lumen_state_v1_activate(state, a.surface);
        run_for(600);
        left = entered = 0;
        for (i = 0; i < 10; ++i) {
            win_paint(&a);
            run_for(50);
        }
        printf("# left %d, entered %d\n", left, entered);
        ok(!left && !entered, "what a see-through window covers does not leave "
           "the screen as it draws");

        top = wl_compositor_create_surface(compositor);
        s = wl_subcompositor_get_subsurface(subcompositor, top, a.surface);
        wl_subsurface_set_position(s, 0, 0);
        wl_subsurface_set_desync(s);
        tb = shm_buffer(a.w, a.h, a.w * 4, WL_SHM_FORMAT_XRGB8888, &q);
        for (i = 0; i < a.w * a.h; ++i) q[i] = BLUE;
        wl_surface_attach(top, tb, 0, 0);
        wl_surface_commit(top);
        wl_surface_commit(a.surface);
        run_for(400);
        left = entered = 0;
        for (i = 0; i < 10; ++i) {
            wl_surface_attach(top, tb, 0, 0);
            wl_surface_damage(top, 0, 0, a.w, a.h);
            wl_surface_commit(top);
            run_for(50);
        }
        printf("# left %d, entered %d\n", left, entered);
        ok(!left && !entered, "nor as a subsurface of it draws");
        wl_subsurface_destroy(s);
        wl_surface_destroy(top);
        wl_buffer_destroy(tb);
        /* out of the way of what follows */
        wl_surface_attach(under.surface, NULL, 0, 0);
        wl_surface_commit(under.surface);
        xdg_toplevel_unset_maximized(a.top);
        run_for(600);
        locate(&a);
        x = client.x + client.w / 2;
        y = client.y + client.h / 2;
    }

    /* one that draws only as it shows */
    blue_open(&b, 450, 300);
    ok(title_seen_through(), "the title bar of one that never draws again is "
       "seen through");
    ok(one_layer(), "its title bar and handle are one translucent layer");

    before = R(pixel(x, y));
    if (!(f = fopen(argv[1], "r+"))) return 2;
    {
        static char text[8192];
        char *at_;

        i = fread(text, 1, sizeof(text) - 1, f);
        text[i] = '\0';
        if (!(at_ = strstr(text, "window.opacity: 70"))) return 2;
        memcpy(at_, "window.opacity: 60", 18);
        rewind(f);
        fwrite(text, 1, i, f);
    }
    fclose(f);
    kill(atoi(getenv("LUMEN_PID")), SIGUSR2);
    run_for(800);
    c = pixel(x, y);
    printf("# %06x\n", c);
    ok(R(c) > before + 10, "an open window follows the theme's new opacity");

    if (!(f = fopen(argv[1], "r+"))) return 2;
    {
        static char text[8192];
        char *at_;

        i = fread(text, 1, sizeof(text) - 1, f);
        text[i] = '\0';
        if (!(at_ = strstr(text, "window.opacity: 60"))) return 2;
        /* 100 is one digit longer: the rest moves over */
        rewind(f);
        fwrite(text, 1, at_ - text, f);
        fputs("window.opacity: 100", f);
        fputs(at_ + 18, f);
    }
    fclose(f);
    kill(atoi(getenv("LUMEN_PID")), SIGUSR2);
    run_for(800);
    locate(&a);
    ok(!title_outlined() && !buttons_outlined(),
       "an opaque theme's title bar has none");

    printf("1..%d\n", tests);
    return failed;
}
