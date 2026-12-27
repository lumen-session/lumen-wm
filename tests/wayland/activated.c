/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Whether windows are told that they are the active one, which is how they
   draw their title bars and carets. Prints TAP. */

#define _GNU_SOURCE
#include "client.h"

static Win a, b;

static void told(const char *when)
{
    printf("# %s: a%s (%d), b%s (%d)\n", when, a.activated ? " active" : "",
           a.configures, b.activated ? " active" : "", b.configures);
}

int main(void)
{
    int n;

    setup();
    win_open(&a, "a", 0xc02020);
    told("a opens");
    ok(a.activated, "a window that gets the focus is told it is active");
    win_open(&b, "b", 0x20c020);
    told("b opens");
    ok(b.activated && !a.activated, "and not any more once another has it");

    lumen_state_v1_activate(state, a.surface);
    run_for(300);
    told("a is activated");
    ok(a.activated && !b.activated, "it changes with the focus");

    n = b.configures;
    lumen_state_v1_set_state(state, a.surface, LUMEN_STATE_V1_STATE_MAXIMIZED,
                             LUMEN_STATE_V1_ACTION_ADD);
    run_for(300);
    told("a is maximized");
    ok(a.maximized && a.activated && !b.activated,
       "and stays as its other states change");
    ok(b.configures == n, "of which the others aren't told");
    lumen_state_v1_set_state(state, b.surface, LUMEN_STATE_V1_STATE_ABOVE,
                             LUMEN_STATE_V1_ACTION_ADD);
    run_for(300);
    told("b is above");
    ok(a.activated && !b.activated,
       "also when the states of another change");

    lumen_state_v1_set_state(state, a.surface, LUMEN_STATE_V1_STATE_ICONIC,
                             LUMEN_STATE_V1_ACTION_ADD);
    run_for(300);
    told("a is minimized");
    ok(!a.activated, "a minimized one isn't active");
    lumen_state_v1_set_state(state, b.surface, LUMEN_STATE_V1_STATE_ICONIC,
                             LUMEN_STATE_V1_ACTION_ADD);
    run_for(300);
    told("b is minimized");
    ok(!a.activated && !b.activated, "nor is any with all of them so");

    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
