/* Preloaded into the Lumen under test: Xwayland's word of which window a
   surface is of comes a while after the window's first picture, as happens
   now and then by itself. */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <xcb/xcb.h>

#define LATE 150                /* ms */

static uint64_t now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * UINT64_C(1000) + t.tv_nsec / 1000000;
}

xcb_generic_event_t *xcb_poll_for_event(xcb_connection_t *c)
{
    static xcb_generic_event_t *(*next)(xcb_connection_t*);
    static xcb_connection_t *of;
    static xcb_generic_event_t *held;
    static uint64_t until;
    xcb_generic_event_t *e;

    if (!next)
        next = (xcb_generic_event_t *(*)(xcb_connection_t*))
            dlsym(RTLD_NEXT, "xcb_poll_for_event");
    if (held && of == c) {
        /* what came after it waits too: X keeps its order */
        if (now() < until) return NULL;
        e = held;
        held = NULL;
        return e;
    }
    e = next(c);
    if (e && !held && (e->response_type & 0x7f) == XCB_CLIENT_MESSAGE) {
        held = e;
        of = c;
        until = now() + LATE;
        return NULL;
    }
    return e;
}
