/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The primary selection, text that is pasted with the middle button: between
   Wayland windows, and from them to X11 ones and back. Prints TAP. */

#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <fcntl.h>

#include "client.h"

#define MIME "text/plain;charset=utf-8"

static Display *x;
static struct zwp_primary_selection_offer_v1 *offer;    /* what there is */
static bool offers_text;
static struct wl_surface *focus;
static uint32_t serial;
static const char *x_text;      /* what the X11 window has selected */

static void o_offer(void *d, struct zwp_primary_selection_offer_v1 *o,
                    const char *type)
{
    if (!strcmp(type, MIME)) offers_text = true;
}
static const struct zwp_primary_selection_offer_v1_listener offer_listener = {
    o_offer
};
static void d_offer(void *d, struct zwp_primary_selection_device_v1 *dev,
                    struct zwp_primary_selection_offer_v1 *o)
{
    offers_text = false;
    zwp_primary_selection_offer_v1_add_listener(o, &offer_listener, NULL);
}
static void d_selection(void *d, struct zwp_primary_selection_device_v1 *dev,
                        struct zwp_primary_selection_offer_v1 *o)
{
    offer = o;
}
static const struct zwp_primary_selection_device_v1_listener dev_listener = {
    d_offer, d_selection
};

static void s_send(void *d, struct zwp_primary_selection_source_v1 *s,
                   const char *type, int fd)
{
    if (write(fd, d, strlen(d)) < 0) perror("write");
    close(fd);
}
static void s_cancelled(void *d, struct zwp_primary_selection_source_v1 *s) {}
static const struct zwp_primary_selection_source_v1_listener src_listener = {
    s_send, s_cancelled
};

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd,
                      uint32_t size) { close(fd); }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s,
                     struct wl_surface *on, struct wl_array *keys)
{
    focus = on;
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s,
                     struct wl_surface *on) { focus = NULL; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t,
                   uint32_t code, uint32_t down) { serial = s; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep,
                    uint32_t lat, uint32_t lock, uint32_t group) {}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t e) {}
static const struct wl_keyboard_listener kb_listener = {
    kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat
};

/*! Answers whoever wants what the X11 window has selected. */
static void x_serve(void)
{
    XEvent e;

    while (XCheckTypedEvent(x, SelectionRequest, &e)) {
        const XSelectionRequestEvent *r = &e.xselectionrequest;
        const Atom utf8 = XInternAtom(x, "UTF8_STRING", False);
        const Atom targets = XInternAtom(x, "TARGETS", False);
        XEvent a = { .xselection = {
            .type = SelectionNotify, .requestor = r->requestor,
            .selection = r->selection, .target = r->target,
            .property = r->property, .time = r->time
        } };

        if (r->target == targets)
            XChangeProperty(x, r->requestor, r->property, XA_ATOM, 32,
                            PropModeReplace, (unsigned char*)&utf8, 1);
        else if (r->target == utf8)
            XChangeProperty(x, r->requestor, r->property, utf8, 8,
                            PropModeReplace, (const unsigned char*)x_text,
                            strlen(x_text));
        else
            a.xselection.property = None;
        XSendEvent(x, r->requestor, False, 0, &a);
        XFlush(x);
    }
}

/*! What a Wayland window pastes, or "". */
static const char *paste(void)
{
    static char got[128];
    const uint64_t end = now_ms() + 2000;
    int p[2], n = 0, r = -1;

    memset(got, 0, sizeof(got));
    if (!offer || !offers_text || pipe2(p, O_CLOEXEC | O_NONBLOCK)) return "";
    zwp_primary_selection_offer_v1_receive(offer, MIME, p[1]);
    wl_display_flush(dpy);
    close(p[1]);
    while (r && now_ms() < end) {
        pump();
        x_serve();
        r = read(p[0], got + n, sizeof(got) - 1 - n);
        if (r > 0) n += r;
    }
    close(p[0]);
    return got;
}

/*! What an X11 window pastes, or "". */
static const char *x_paste(Window w)
{
    static char got[128];
    const Atom utf8 = XInternAtom(x, "UTF8_STRING", False);
    const uint64_t end = now_ms() + 2000;
    unsigned long n, left;
    unsigned char *data = NULL;
    Atom type;
    int format;
    XEvent e;

    memset(got, 0, sizeof(got));
    XConvertSelection(x, XA_PRIMARY, utf8, utf8, w, CurrentTime);
    XFlush(x);
    while (!XCheckTypedWindowEvent(x, w, SelectionNotify, &e)) {
        if (now_ms() > end) return "";
        pump();
    }
    if (e.xselection.property == None ||
        XGetWindowProperty(x, w, utf8, 0, 32, True, AnyPropertyType, &type,
                           &format, &n, &left, &data) != Success || !data)
        return "";
    memcpy(got, data, n < sizeof(got) - 1 ? n : sizeof(got) - 1);
    XFree(data);
    return got;
}

static void select_text(struct zwp_primary_selection_device_v1 *dev,
                        char *what)
{
    struct zwp_primary_selection_source_v1 *s =
        zwp_primary_selection_device_manager_v1_create_source(primaries);

    zwp_primary_selection_source_v1_add_listener(s, &src_listener, what);
    zwp_primary_selection_source_v1_offer(s, MIME);
    zwp_primary_selection_source_v1_offer(s, "UTF8_STRING");
    zwp_primary_selection_device_v1_set_selection(dev, s, serial);
    run_for(300);
}

int main(void)
{
    struct zwp_primary_selection_device_v1 *dev;
    struct zwp_virtual_keyboard_v1 *k;
    Win a, b;
    Window w;

    setup();
    ok(primaries, "there is a primary selection");
    if (!primaries) {
        printf("1..%d\n", tests);
        return 1;
    }
    if (!(x = XOpenDisplay(NULL))) return 2;
    dev = zwp_primary_selection_device_manager_v1_get_device(primaries, seat);
    zwp_primary_selection_device_v1_add_listener(dev, &dev_listener, NULL);
    k = keyboard_new();
    wl_keyboard_add_listener(wl_seat_get_keyboard(seat), &kb_listener, NULL);

    win_open(&a, "a", 0xc02020);
    WAIT(focus == a.surface);
    key(k, KEY_A, true);
    key(k, KEY_A, false);
    WAIT(serial);
    select_text(dev, "from Wayland");
    win_open(&b, "b", 0x20c020);
    WAIT(focus == b.surface);
    ok(!strcmp(paste(), "from Wayland"),
       "what a Wayland window selects another one pastes");

    w = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, 300, 200, 0, 0, 0);
    XMapWindow(x, w);
    XSync(x, False);
    WAIT(!focus);
    run_for(500);
    ok(!strcmp(x_paste(w), "from Wayland"), "and an X11 one");

    x_text = "from X11";
    XSetSelectionOwner(x, XA_PRIMARY, w, CurrentTime);
    XFlush(x);
    offer = NULL;
    {
        const uint64_t end = now_ms() + 700;
        while (now_ms() < end) {
            pump();
            x_serve();
        }
    }
    lumen_state_v1_activate(state, a.surface);
    WAIT(focus == a.surface && offer);
    ok(!strcmp(paste(), "from X11"),
       "what the X11 one selects a Wayland one pastes");

    XCloseDisplay(x);
    run_for(200);
    ok(wl_display_roundtrip(dpy) >= 0, "the compositor is still there");
    printf("1..%d\n", tests);
    return failed;
}
