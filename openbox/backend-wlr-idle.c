/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-idle.c for the Lumen window manager

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   See the COPYING file for a copy of the GNU General Public License.
*/

/* Whether somebody is there. X counts that itself (MIT-SCREEN-SAVER, DPMS);
   here a client such as lumen-power or swayidle does what is to be done, and
   the compositor tells it what only it knows:

   - ext-idle-notify: nobody touched anything for some time. What counts is
     what the devices say, whoever gets it: also on the locked screen, and
     also what Lumen has no other use for (touch, tablets).
   - idle-inhibit: a window, such as a video player's, holds that back while
     it can be seen.
   - wlr-output-power-management: the client turns the monitors off
     (backend-wlr-outputs.c).

   Turning them on again doesn't rest on that client: any input does. */

#include "backend-wlr-int.h"

#include <wlr/backend.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_tablet_pad.h>
#include <wlr/types/wlr_tablet_tool.h>
#include <wlr/types/wlr_touch.h>

/* ms between looks at whether what inhibits can be seen */
#define INHIBIT_LOOK 1000

#define MAX_SIGNALS 10

/*! An input device, and what it says that somebody caused. */
typedef struct {
    struct wl_listener said[MAX_SIGNALS];
    guint n;
    struct wl_listener destroy;
} Device;

static struct wlr_idle_notifier_v1 *notifier;
static struct wlr_idle_inhibit_manager_v1 *inhibit;
static struct wl_listener new_input, new_inhibitor, set_power;
static struct wl_event_source *look;    /* a timer */
static GList *devices;                  /* Device */

void lw_idle_activity(void)
{
    wlr_idle_notifier_v1_notify_activity(notifier, lw_seat);
    lw_outputs_wake();
}

/* the devices */

static void device_said(struct wl_listener *l, void *data)
{
    lw_idle_activity();
}

static void listen(Device *d, struct wl_signal *s)
{
    g_assert(d->n < MAX_SIGNALS);
    d->said[d->n].notify = device_said;
    wl_signal_add(s, &d->said[d->n++]);
}

static void device_free(gpointer data)
{
    Device *d = data;

    while (d->n) wl_list_remove(&d->said[--d->n].link);
    wl_list_remove(&d->destroy.link);
    g_free(d);
}

static void device_destroy(struct wl_listener *l, void *data)
{
    Device *d = wl_container_of(l, d, destroy);

    devices = g_list_remove(devices, d);
    device_free(d);
}

void lw_idle_watch(struct wlr_input_device *dev)
{
    Device *d = g_new0(Device, 1);

    switch (dev->type) {
    case WLR_INPUT_DEVICE_KEYBOARD:
        listen(d, &wlr_keyboard_from_input_device(dev)->events.key);
        break;
    case WLR_INPUT_DEVICE_POINTER: {
        struct wlr_pointer *p = wlr_pointer_from_input_device(dev);

        listen(d, &p->events.motion);
        listen(d, &p->events.motion_absolute);
        listen(d, &p->events.button);
        listen(d, &p->events.axis);
        listen(d, &p->events.swipe_begin);
        listen(d, &p->events.swipe_update);
        listen(d, &p->events.pinch_begin);
        listen(d, &p->events.pinch_update);
        listen(d, &p->events.hold_begin);
        break;
    }
    case WLR_INPUT_DEVICE_TOUCH: {
        struct wlr_touch *t = wlr_touch_from_input_device(dev);

        listen(d, &t->events.down);
        listen(d, &t->events.motion);
        listen(d, &t->events.up);
        break;
    }
    case WLR_INPUT_DEVICE_TABLET: {
        struct wlr_tablet *t = wlr_tablet_from_input_device(dev);

        listen(d, &t->events.axis);
        listen(d, &t->events.proximity);
        listen(d, &t->events.tip);
        listen(d, &t->events.button);
        break;
    }
    case WLR_INPUT_DEVICE_TABLET_PAD: {
        struct wlr_tablet_pad *p = wlr_tablet_pad_from_input_device(dev);

        listen(d, &p->events.button);
        listen(d, &p->events.ring);
        listen(d, &p->events.strip);
        break;
    }
    default:                    /* a lid that closes isn't somebody there */
        break;
    }
    d->destroy.notify = device_destroy;
    wl_signal_add(&dev->events.destroy, &d->destroy);
    devices = g_list_prepend(devices, d);
}

static void input_new(struct wl_listener *l, void *data)
{
    lw_idle_watch(data);
}

/* what holds it back */

static void surface_look(struct wlr_surface *s, int x, int y, void *seen)
{
    gint sx, sy;

    /* the scene takes it off its outputs when it is covered, as by the lock,
       but not when it is hidden: minimized, or on another desktop */
    if (!wl_list_empty(&s->current_outputs) && lw_surface_place(s, &sx, &sy))
        *(gboolean*)seen = TRUE;
}

/*! There is no signal for when a window can be seen: looks again every now
  and then, while anything asks to hold the idleness back. */
static int inhibitors_look(void *data)
{
    struct wlr_idle_inhibitor_v1 *i;
    gboolean seen = FALSE;

    /* all of the window: the picture of a video may cover the surface that
       asks */
    wl_list_for_each(i, &inhibit->inhibitors, link)
        wlr_surface_for_each_surface(wlr_surface_get_root_surface(i->surface),
                                     surface_look, &seen);
    wlr_idle_notifier_v1_set_inhibited(notifier, seen);
    if (!wl_list_empty(&inhibit->inhibitors))
        wl_event_source_timer_update(look, INHIBIT_LOOK);
    return 0;
}

static void inhibitor_new(struct wl_listener *l, void *data)
{
    /* once its request is done; one that goes is noticed at the next look */
    wl_event_source_timer_update(look, 1);
}

/* the monitors */

static void power_set(struct wl_listener *l, void *data)
{
    const struct wlr_output_power_v1_set_mode_event *e = data;

    lw_output_power(e->output, e->mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);
}

/* lifetime */

void lw_idle_startup(struct wlr_backend *backend)
{
    struct wlr_output_power_manager_v1 *power;

    notifier = wlr_idle_notifier_v1_create(lw_display);
    inhibit = wlr_idle_inhibit_v1_create(lw_display);
    new_inhibitor.notify = inhibitor_new;
    wl_signal_add(&inhibit->events.new_inhibitor, &new_inhibitor);
    look = wl_event_loop_add_timer(wl_display_get_event_loop(lw_display),
                                   inhibitors_look, NULL);
    power = wlr_output_power_manager_v1_create(lw_display);
    set_power.notify = power_set;
    wl_signal_add(&power->events.set_mode, &set_power);
    new_input.notify = input_new;
    wl_signal_add(&backend->events.new_input, &new_input);
}

void lw_idle_shutdown(void)
{
    g_list_free_full(devices, device_free);
    devices = NULL;
    wl_event_source_remove(look);
    wl_list_remove(&new_inhibitor.link);
    wl_list_remove(&set_power.link);
    wl_list_remove(&new_input.link);
}
