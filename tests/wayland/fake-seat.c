/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   A seat for tests/wayland/seat.c. Loaded with LD_PRELOAD into a Lumen on
   wlroots' headless backend, which it gives what the ones of a real seat
   have: a session, that can be left for another console and taken away, and
   a keyboard. As on the real one, outputs refuse every commit while the
   session is away. With FAKE_SEAT=nested there is a keyboard and no session,
   and with FAKE_SEAT=broken the backend does not start. With FAKE_SEAT=refuse
   outputs refuse every commit until told not to.

   The test asks for things on the socket $XDG_RUNTIME_DIR/fake-seat, one
   packet each, and gets a number for every one:

   key CODE 0|1   the keyboard's key goes up or down
   vt             the console last switched to, 0 if none since last asked
   active 0|1     the session goes away or comes back; its keyboard is then a
                  new one, as libinput's are
   commits        how often outputs were committed since last asked
   plug           plugs in a monitor
   refuse 0|1     outputs take what they are asked for or not
   lose WHAT      the backend, the screens, the session or the renderer */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>
#include <wlr/backend/session.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_output.h>

#define NEXT(f) ((__typeof__(&f))dlsym(RTLD_NEXT, #f))

static struct wlr_backend *multi, *headless;
static struct wlr_renderer *renderer;
static struct wlr_session *session;
static struct wlr_keyboard *keyboard;
static const struct wlr_keyboard_impl keyboard_impl = { "fake-seat", NULL };
static const struct wlr_output_impl *real;
static struct wlr_output_impl fake;
static unsigned last_vt;
static int commits, refuse;

static bool is(const char *what)
{
    const char *s = getenv("FAKE_SEAT");

    return s && !strcmp(s, what);
}

static void keyboard_new(void)
{
    keyboard = calloc(1, sizeof(*keyboard));
    wlr_keyboard_init(keyboard, &keyboard_impl, "fake-seat");
    wl_signal_emit_mutable(&multi->events.new_input, &keyboard->base);
}

static void keyboard_free(struct wl_listener *l, void *data)
{
    /* lets go of what is down, as libinput's do */
    wlr_keyboard_finish(keyboard);
    free(keyboard);
}
static struct wl_listener multi_destroy = { .notify = keyboard_free };

static int ask(char *what)
{
    unsigned code, on;
    int n;

    if (sscanf(what, "key %u %u", &code, &on) == 2) {
        struct timespec t;
        struct wlr_keyboard_key_event e = {
            .keycode = code, .update_state = true,
            .state = on ? WL_KEYBOARD_KEY_STATE_PRESSED :
                WL_KEYBOARD_KEY_STATE_RELEASED
        };

        clock_gettime(CLOCK_MONOTONIC, &t);
        e.time_msec = t.tv_sec * 1000 + t.tv_nsec / 1000000;
        wlr_keyboard_notify_key(keyboard, &e);
    } else if (!strcmp(what, "vt")) {
        n = last_vt;
        last_vt = 0;
        return n;
    } else if (sscanf(what, "active %u", &on) == 1) {
        session->active = on;
        wl_signal_emit_mutable(&session->events.active, NULL);
        if (on) {
            keyboard_free(NULL, NULL);
            keyboard_new();
        }
    } else if (!strcmp(what, "commits")) {
        n = commits;
        commits = 0;
        return n;
    } else if (sscanf(what, "refuse %u", &on) == 1)
        refuse = on;
    else if (!strcmp(what, "plug"))
        wlr_headless_add_output(headless, 800, 600);
    else if (!strcmp(what, "lose backend"))
        wlr_backend_destroy(multi);
    else if (!strcmp(what, "lose screens"))
        wlr_backend_destroy(headless);
    else if (!strcmp(what, "lose renderer"))
        wl_signal_emit_mutable(&renderer->events.lost, NULL);
    else if (!strcmp(what, "lose session")) {
        wl_signal_emit_mutable(&session->events.destroy, session);
        free(session);
        session = NULL;
    } else
        return -1;
    return 0;
}

static int asked(int fd, uint32_t mask, void *data)
{
    static struct wl_event_source *source;
    char text[64];
    ssize_t n;

    if (data) {
        /* the socket itself: one test at a time */
        struct wl_event_loop *loop = data;

        fd = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
        source = wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, asked,
                                      NULL);
        return 0;
    }
    if ((n = recv(fd, text, sizeof(text) - 1, 0)) <= 0) {
        wl_event_source_remove(source);
        close(fd);
        return 0;
    }
    text[n] = '\0';
    n = snprintf(text, sizeof(text), "%d", ask(text));
    send(fd, text, n, MSG_NOSIGNAL);
    return 0;
}

static void find_headless(struct wlr_backend *b, void *data)
{
    if (wlr_backend_is_headless(b)) headless = b;
}

struct wlr_backend *wlr_backend_autocreate(struct wl_event_loop *loop,
                                           struct wlr_session **s)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);

    multi = NEXT(wlr_backend_autocreate)(loop, s);
    if (!multi) return NULL;
    wlr_multi_for_each_backend(multi, find_headless, NULL);

    snprintf(a.sun_path, sizeof(a.sun_path), "%s/fake-seat",
             getenv("XDG_RUNTIME_DIR"));
    unlink(a.sun_path);
    if (bind(fd, (struct sockaddr*)&a, sizeof(a)) < 0 || listen(fd, 1) < 0)
        abort();
    wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, asked, loop);

    if (!is("nested")) {
        session = calloc(1, sizeof(*session));
        session->active = true;
        strcpy(session->seat, "seat0");
        session->event_loop = loop;
        wl_list_init(&session->devices);
        wl_signal_init(&session->events.active);
        wl_signal_init(&session->events.add_drm_card);
        wl_signal_init(&session->events.destroy);
        if (s) *s = session;
    }
    return multi;
}

bool wlr_backend_start(struct wlr_backend *b)
{
    if (!NEXT(wlr_backend_start)(b)) return false;
    if (b == multi) {
        if (is("broken")) return false;
        refuse = is("refuse");
        keyboard_new();
        wl_signal_add(&multi->events.destroy, &multi_destroy);
    }
    return true;
}

struct wlr_renderer *wlr_renderer_autocreate(struct wlr_backend *b)
{
    return renderer = NEXT(wlr_renderer_autocreate)(b);
}

bool wlr_session_change_vt(struct wlr_session *s, unsigned vt)
{
    if (s != session) abort();
    last_vt = vt;
    return true;
}

static bool fake_commit(struct wlr_output *o,
                        const struct wlr_output_state *s)
{
    bool ok;

    ++commits;
    if (refuse || (session && !session->active)) return false;
    /* headless asserts that its outputs are its own */
    o->impl = real;
    ok = real->commit(o, s);
    o->impl = &fake;
    return ok;
}

static void fake_destroy(struct wlr_output *o)
{
    o->impl = real;
    real->destroy(o);
}

bool wlr_output_init_render(struct wlr_output *o, struct wlr_allocator *a,
                            struct wlr_renderer *r)
{
    if (!real) {
        real = o->impl;
        fake = *real;
        fake.commit = fake_commit;
        fake.destroy = fake_destroy;
    }
    o->impl = &fake;
    return NEXT(wlr_output_init_render)(o, a, r);
}
