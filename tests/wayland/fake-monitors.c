/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Monitors to plug and unplug, for tests/wayland/outputs.c. Loaded with
   LD_PRELOAD into a Lumen on wlroots' headless backend, whose outputs it
   gives what a real monitor has: a connector, a make, model and serial, and
   a list of modes. Signals then act on them:

   SIGRTMIN+1..3  unplug DP-1..DP-3
   SIGRTMIN+4     plug a monitor into the first free connector
   SIGRTMIN+5     the same, but the monitor only offers 1280x720
   SIGRTMIN+6     DP-1 asks to be 1500x1000, as a nested window does
   SIGRTMIN+7     DP-2 refuses the next change of its state
   SIGRTMIN+8     as +4, but the monitor always refuses its preferred mode
   SIGRTMIN+9     from now on no more than two can be on */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/types/wlr_output.h>

#define SLOTS 3

static struct wlr_backend *headless;
static struct wlr_output *slots[SLOTS];
static const struct wlr_output_impl *real;
static struct wlr_output_impl fake;
static bool poor, refuse, picky, limited;
static struct wlr_output *choosy;       /* plugged in with +8 */

/* headless outputs only take custom modes */
static bool call(bool (*f)(struct wlr_output*,
                           const struct wlr_output_state*),
                 struct wlr_output *o, const struct wlr_output_state *state)
{
    struct wlr_output_state s = *state;
    bool ok;

    if (s.committed & WLR_OUTPUT_STATE_MODE &&
        s.mode_type == WLR_OUTPUT_STATE_MODE_FIXED) {
        s.mode_type = WLR_OUTPUT_STATE_MODE_CUSTOM;
        s.custom_mode.width = s.mode->width;
        s.custom_mode.height = s.mode->height;
        s.custom_mode.refresh = s.mode->refresh;
    }
    o->impl = real;
    ok = f(o, &s);
    o->impl = &fake;
    return ok;
}

/*! What a cable or a graphics card can't do. */
static bool impossible(struct wlr_output *o, const struct wlr_output_state *s)
{
    int i, on = 0;

    if (o == choosy && s->committed & WLR_OUTPUT_STATE_MODE &&
        s->mode_type == WLR_OUTPUT_STATE_MODE_FIXED && s->mode->preferred)
        return true;
    for (i = 0; i < SLOTS; ++i)
        on += slots[i] && slots[i] != o && slots[i]->enabled;
    return limited && on >= 2 && s->committed & WLR_OUTPUT_STATE_ENABLED &&
        s->enabled;
}

static bool fake_test(struct wlr_output *o, const struct wlr_output_state *s)
{
    if (impossible(o, s)) return false;
    if (o == slots[2] &&
        s->committed & WLR_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED &&
        !s->adaptive_sync_enabled)
        return false;
    return call(real->test, o, s);
}

static bool fake_commit(struct wlr_output *o,
                        const struct wlr_output_state *s)
{
    if (impossible(o, s)) return false;
    if (refuse && o == slots[1] &&
        s->committed & (WLR_OUTPUT_STATE_MODE | WLR_OUTPUT_STATE_TRANSFORM)) {
        refuse = false;
        return false;
    }
    return call(real->commit, o, s);
}

static void fake_destroy(struct wlr_output *o)
{
    int i;

    for (i = 0; i < SLOTS; ++i)
        if (slots[i] == o) slots[i] = NULL;
    if (choosy == o) choosy = NULL;
    o->impl = real;
    real->destroy(o);
}

static void add_mode(struct wlr_output *o, int w, int h, bool preferred)
{
    struct wlr_output_mode *m = calloc(1, sizeof(*m));

    m->width = w;
    m->height = h;
    m->refresh = 60000;
    m->preferred = preferred;
    wl_list_insert(o->modes.prev, &m->link);
}

bool wlr_output_init_render(struct wlr_output *o, struct wlr_allocator *a,
                            struct wlr_renderer *r)
{
    bool (*next)(struct wlr_output*, struct wlr_allocator*,
                 struct wlr_renderer*) =
        dlsym(RTLD_NEXT, "wlr_output_init_render");
    char name[8];
    int i;

    for (i = 0; i < SLOTS && slots[i]; ++i);
    if (i < SLOTS) {
        slots[i] = o;
        if (picky) choosy = o;
        snprintf(name, sizeof(name), "DP-%d", i + 1);
        wlr_output_set_name(o, name);
        /* the first two are twins, that don't even tell their serial */
        o->make = strdup("Acme");
        o->model = strdup(i < 2 ? "Twin" : "Wide");
        if (i == 2) o->serial = strdup("42");
        /* always on, as in wlroots' nested backends; it can't go off */
        if (i == 2)
            o->adaptive_sync_status = WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED;
        if (!poor && i == 2) add_mode(o, 3440, 1440, true);
        if (!poor) add_mode(o, 1600, 900, i < 2);
        add_mode(o, 1280, 720, false);
        real = o->impl;
        fake = *real;
        fake.test = fake_test;
        fake.commit = fake_commit;
        fake.destroy = fake_destroy;
        o->impl = &fake;
    }
    return next(o, a, r);
}

static int on_signal(int sig, void *data)
{
    int n = sig - SIGRTMIN;

    if (n >= 1 && n <= SLOTS) {
        if (slots[n - 1]) wlr_output_destroy(slots[n - 1]);
    } else if (n == 4 || n == 5 || n == 8) {
        poor = n == 5;
        picky = n == 8;
        wlr_headless_add_output(headless, 1280, 720);
        poor = picky = false;
    } else if (n == 6 && slots[0]) {
        struct wlr_output_state s;

        wlr_output_state_init(&s);
        wlr_output_state_set_custom_mode(&s, 1500, 1000, 0);
        wlr_output_send_request_state(slots[0], &s);
        wlr_output_state_finish(&s);
    } else if (n == 7)
        refuse = true;
    else if (n == 9)
        limited = true;
    return 0;
}

static void find_headless(struct wlr_backend *b, void *data)
{
    if (wlr_backend_is_headless(b)) headless = b;
}

struct wlr_backend *wlr_backend_autocreate(struct wl_event_loop *loop,
                                           struct wlr_session **session)
{
    struct wlr_backend *(*next)(struct wl_event_loop*, struct wlr_session**) =
        dlsym(RTLD_NEXT, "wlr_backend_autocreate");
    struct wlr_backend *b = next(loop, session);
    int i;

    if (b) wlr_multi_for_each_backend(b, find_headless, NULL);
    for (i = 1; i <= 9; ++i)
        wl_event_loop_add_signal(loop, SIGRTMIN + i, on_signal, NULL);
    return b;
}
