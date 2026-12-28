/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-outputs.c for the Lumen window manager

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

/* The monitors: where each is in the layout, its rotation, mode and scale,
   and whether it is on. Tools such as wlr-randr and kanshi change them with
   zwlr_output_manager_v1. What they applied is kept in a file, for each set
   of monitors that was connected together, and comes back with that set.

   Every change goes through commit(): all the monitors are tested and set
   together, and only what the backend took reaches the layout.

   A monitor that sleeps (zwlr_output_power_manager_v1) is something else: it
   is off to save power, and on to everyone but wlroots. Only its picture
   goes. */

#include "backend-wlr-int.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_output_swapchain_manager.h>

/* what a client or the file may ask for */
#define MAX_MODE 16384
#define MIN_SCALE 0.25
#define MAX_SCALE 8
#define MAX_POSITION 65536
/* the smallest and largest side in the layout; cairo draws up to 32767 */
#define MIN_SIDE 64
#define MAX_SIDE 16384

/* a file larger than this isn't ours */
#define MAX_FILE (1024 * 1024)

/* ms between the frames clients are told of on a monitor that sleeps */
#define ASLEEP_FRAME 1000
/* ms that monitors have to be there again after they slept: some seem
   unplugged while they do */
#define SETTLE 3000
/* ms before one that did not wake is tried again */
#define WAKE_AGAIN 1000
/* times it is, for one input */
#define WAKE_TRIES 5

typedef struct wlr_output_head_v1_state OutputState;

typedef struct {
    struct wlr_output *output;
    /* what it was last set to; an output that is off keeps the rest, for
       when it comes on again */
    OutputState state;
    gboolean fresh;             /* just plugged in, not set up yet */
    /* it did not come on when it should; not one the user turned off */
    gboolean failed;
    gboolean asleep;            /* its state is on, but not the monitor */
    Rect told;                  /* where the core has it; empty: it hasn't */
    /* what it asked for itself, only the plain values of it */
    struct wlr_output_state asked;
    struct wl_listener frame, request_state, destroy;
} WlrOutput;

/* WlrOutput, in the order that is remembered of them, or they first came in:
   the core counts them so, and <primaryMonitor> is a number */
static GList *outputs;
static GPtrArray *connectors;   /* the names of all there were, as they came */
/* the ones that are on, as the core knows them */
static Rect *areas;
static guint n_areas;
static gboolean telling;

static struct wlr_backend *backend;
static struct wlr_allocator *allocator;
static struct wlr_renderer *renderer;
static struct wlr_scene_output_layout *scene_layout;
static struct wlr_output_manager_v1 *manager;
static struct wl_listener new_output, manager_apply, manager_test;
/* set up what was plugged in, unplugged or asked for, all at once and never
   inside a commit: wlroots' Wayland backend waits for its host there, and
   outputs ask for what the host says meanwhile */
static struct wl_event_source *update;
static gboolean unplugged;
/* it has to wait for the user to come back from another console */
static gboolean postponed;

/* some monitor went to sleep, and nobody was there since. What is plugged or
   unplugged meanwhile waits: a monitor may seem gone only because it sleeps,
   and another must not come on */
static gboolean sleeping;
static guint slept_with;        /* the monitors there were then */
static gboolean stale;          /* the layout changed meanwhile */
static gint64 wake_after;       /* not before, as one did not */
static guint wake_tries;        /* left, since somebody came */
static struct wl_event_source *waking, *settling, *asleep_frames;

/* states: an array of them has one for each of outputs, in their order */

static GArray *current_states(void)
{
    GArray *a = g_array_new(FALSE, FALSE, sizeof(OutputState));
    GList *it;

    for (it = outputs; it; it = g_list_next(it))
        g_array_append_val(a, ((WlrOutput*)it->data)->state);
    return a;
}

#define STATE(a, i) (&g_array_index(a, OutputState, i))

static gboolean any_on(const GArray *a)
{
    guint i;

    for (i = 0; i < a->len; ++i)
        if (STATE(a, i)->enabled) return TRUE;
    return FALSE;
}

/*! Its size in the layout, as wlr_output_effective_resolution() has it. */
static void state_size(const OutputState *s, gint *width, gint *height)
{
    gint w = s->mode ? s->mode->width : s->custom_mode.width;
    gint h = s->mode ? s->mode->height : s->custom_mode.height;

    *width = (s->transform % 2 ? h : w) / s->scale;
    *height = (s->transform % 2 ? w : h) / s->scale;
}

static gboolean state_valid(const OutputState *s)
{
    gint w = s->mode ? s->mode->width : s->custom_mode.width;
    gint h = s->mode ? s->mode->height : s->custom_mode.height;

    if (!s->enabled) return TRUE;
    if (w <= 0 || h <= 0 || w > MAX_MODE || h > MAX_MODE ||
        (!s->mode && s->custom_mode.refresh < 0) ||
        !(s->scale >= MIN_SCALE && s->scale <= MAX_SCALE) ||
        ABS((gint64)s->x) > MAX_POSITION || ABS((gint64)s->y) > MAX_POSITION ||
        s->transform < WL_OUTPUT_TRANSFORM_NORMAL ||
        s->transform > WL_OUTPUT_TRANSFORM_FLIPPED_270)
        return FALSE;
    state_size(s, &w, &h);
    return MIN(w, h) >= MIN_SIDE && MAX(w, h) <= MAX_SIDE;
}

static gboolean states_valid(const GArray *a)
{
    guint i;

    for (i = 0; i < a->len; ++i)
        if (!state_valid(STATE(a, i))) return FALSE;
    return TRUE;
}

/*! Moves all so that the ones on start at 0, 0, as the core wants. The ones
  that are off move along, to be in place when they come on. */
static void normalise(GArray *a)
{
    gint x = G_MAXINT, y = G_MAXINT;
    guint i;

    if (!any_on(a)) return;
    for (i = 0; i < a->len; ++i)
        if (STATE(a, i)->enabled) {
            x = MIN(x, STATE(a, i)->x);
            y = MIN(y, STATE(a, i)->y);
        }
    for (i = 0; i < a->len; ++i) {
        STATE(a, i)->x -= x;
        STATE(a, i)->y -= y;
    }
}

/*! Puts S at the right of the ones on, beside the one furthest there. */
static void put_right(const GArray *a, OutputState *s)
{
    gint w, h, x = 0, y = 0;
    guint i;

    for (i = 0; i < a->len; ++i)
        if (STATE(a, i)->enabled) {
            state_size(STATE(a, i), &w, &h);
            if (STATE(a, i)->x + w <= x) continue;
            x = STATE(a, i)->x + w;
            y = STATE(a, i)->y;
        }
    s->x = x;
    s->y = y;
}

/*! Whether the pointer can go from one to the other. */
static gboolean beside(const OutputState *a, const OutputState *b)
{
    gint aw, ah, bw, bh, x, y;

    state_size(a, &aw, &ah);
    state_size(b, &bw, &bh);
    /* how much of each axis they share */
    x = MIN(a->x + aw, b->x + bw) - MAX(a->x, b->x);
    y = MIN(a->y + ah, b->y + bh) - MAX(a->y, b->y);
    return x >= 0 && y >= 0 && (x || y);
}

/*! Whether the pointer can go from any of the ones on to all the others. */
static gboolean joined(const GArray *a)
{
    GArray *reached = g_array_new(FALSE, FALSE, sizeof(guint));
    guint i, j, k, on = 0;
    gboolean all;

    for (i = 0; i < a->len; ++i) {
        if (!STATE(a, i)->enabled) continue;
        if (!on++) g_array_append_val(reached, i);
    }
    for (i = 0; i < reached->len; ++i)
        for (j = 0; j < a->len; ++j) {
            const OutputState *from =
                STATE(a, g_array_index(reached, guint, i));

            for (k = 0; k < reached->len; ++k)
                if (g_array_index(reached, guint, k) == j) break;
            if (k == reached->len && STATE(a, j)->enabled &&
                beside(from, STATE(a, j)))
                g_array_append_val(reached, j);
        }
    all = reached->len == on;
    g_array_free(reached, TRUE);
    return all;
}

/*! The Ith was W by H: the ones past its edges keep their distance. */
static void make_room(GArray *a, guint i, gint w, gint h)
{
    const gint x = STATE(a, i)->x, y = STATE(a, i)->y;
    gint new_w, new_h;
    guint j;

    state_size(STATE(a, i), &new_w, &new_h);
    for (j = 0; j < a->len; ++j) {
        OutputState *other = STATE(a, j);
        if (other->x >= x + w) other->x += new_w - w;
        if (other->y >= y + h) other->y += new_h - h;
    }
}

/* committing */

/*! Whether the monitor itself has nothing to do to get from a to b. */
static gboolean same_picture(const OutputState *a, const OutputState *b)
{
    if (a->enabled != b->enabled) return FALSE;
    if (!a->enabled) return TRUE;
    return a->mode == b->mode && a->transform == b->transform &&
        a->scale == b->scale &&
        a->adaptive_sync_enabled == b->adaptive_sync_enabled &&
        (a->mode || (a->custom_mode.width == b->custom_mode.width &&
                     a->custom_mode.height == b->custom_mode.height &&
                     a->custom_mode.refresh == b->custom_mode.refresh));
}

static WlrOutput *find(const struct wlr_output *output)
{
    GList *it;

    for (it = outputs; it; it = g_list_next(it))
        if (((WlrOutput*)it->data)->output == output) return it->data;
    return NULL;
}

/*! What the monitor itself has to be set to for S. */
static OutputState awake(const OutputState *s)
{
    const WlrOutput *o = find(s->output);
    OutputState state = *s;

    if (o && o->asleep) state.enabled = FALSE;
    return state;
}

/*! Sets the monitors to WANT, or only tests it. */
static gboolean commit_monitors(const GArray *want, gboolean test)
{
    struct wlr_output_swapchain_manager swapchains;
    struct wlr_backend_output_state *states;
    gboolean ok, started = FALSE;
    GList *it;
    guint i;

    /* the last one may have gone with the backend */
    if (!want->len) return TRUE;
    states = g_new0(struct wlr_backend_output_state, want->len);
    for (i = 0; i < want->len; ++i) {
        const OutputState s = awake(STATE(want, i));

        states[i].output = s.output;
        wlr_output_state_init(&states[i].base);
        wlr_output_head_v1_state_apply(&s, &states[i].base);
    }
    wlr_output_swapchain_manager_init(&swapchains, backend);
    ok = wlr_output_swapchain_manager_prepare(&swapchains, states,
                                              want->len);
    if (!test) {
        /* a monitor comes on, or changes its mode, with a picture */
        for (i = 0; ok && i < want->len; ++i) {
            const OutputState *s = STATE(want, i);
            struct wlr_scene_output_state_options options = {
                .swapchain = NULL
            };
            struct wlr_scene_output *so;

            if (!awake(s).enabled) continue;
            options.swapchain =
                wlr_output_swapchain_manager_get_swapchain(&swapchains,
                                                           s->output);
            so = wlr_scene_get_scene_output(lw_scene, s->output);
            if (!so) {
                so = wlr_scene_output_create(lw_scene, s->output);
                wlr_scene_output_set_position(so, s->x, s->y);
            }
            ok = wlr_scene_output_build_state(so, &states[i].base, &options);
        }
        if (ok) {
            started = TRUE;
            ok = wlr_backend_commit(backend, states, want->len);
        }
        if (ok) wlr_output_swapchain_manager_apply(&swapchains);
    }
    wlr_output_swapchain_manager_finish(&swapchains);
    for (i = 0; i < want->len; ++i)
        wlr_output_state_finish(&states[i].base);
    g_free(states);
    if (ok || test) return ok;

    /* some may have changed before one refused */
    for (it = outputs; it; it = g_list_next(it)) {
        WlrOutput *o = it->data;
        struct wlr_output_state s;

        if (started) {
            const OutputState was = awake(&o->state);

            wlr_output_state_init(&s);
            wlr_output_head_v1_state_apply(&was, &s);
            if (!wlr_output_commit_state(o->output, &s))
                g_message("Output %s could not be set back",
                          o->output->name);
            wlr_output_state_finish(&s);
        }
        if (!o->state.enabled)
            wlr_scene_output_destroy(
                wlr_scene_get_scene_output(lw_scene, o->output));
    }
    return FALSE;
}

/*! Puts the login screen's picture where the monitors are in A. */
static void place_welcome(const GArray *a)
{
    guint i;

    for (i = 0; i < a->len; ++i) {
        const OutputState *s = STATE(a, i);
        Rect area = { s->x, s->y, 0, 0 };

        if (s->enabled) {
            state_size(s, &area.width, &area.height);
            lw_welcome_place(s->output, &area);
        } else
            lw_welcome_forget(s->output);
    }
}

/*! Sets the outputs and the layout to WANT, or changes nothing and returns
  FALSE. The caller calls layout_changed(). */
static gboolean commit(GArray *want)
{
    gboolean moved_only = TRUE;
    GList *it;
    guint i;

    normalise(want);
    for (it = outputs, i = 0; it; it = g_list_next(it), ++i) {
        WlrOutput *o = it->data;
        if (o->fresh || !same_picture(&o->state, STATE(want, i)))
            moved_only = FALSE;
    }
    /* before the first picture of a monitor that comes on */
    place_welcome(want);
    if (!moved_only && !commit_monitors(want, FALSE)) {
        GArray *was = current_states();

        place_welcome(was);
        g_array_free(was, TRUE);
        return FALSE;
    }

    for (it = outputs, i = 0; it; it = g_list_next(it), ++i) {
        WlrOutput *o = it->data;
        struct wlr_scene_output *so =
            wlr_scene_get_scene_output(lw_scene, o->output);

        o->state = *STATE(want, i);
        if (o->state.enabled) o->failed = FALSE;
        else o->asleep = FALSE;
        if (o->state.enabled)
            wlr_scene_output_layout_add_output(scene_layout,
                wlr_output_layout_add(lw_layout, o->output, o->state.x,
                                      o->state.y), so);
        else {
            wlr_output_layout_remove(lw_layout, o->output);
            wlr_scene_output_destroy(so);
        }
    }
    return TRUE;
}

/*! Clients are about to hear of NEXT. wlroots 0.18 takes a mode that one of
  them knows for known to all, and aborts if it has to tell another that this
  is the current one: one that came while the monitor was off, or that let go
  of the mode. They all get the monitor anew then, as if it was unplugged and
  plugged in, but in one go. */
static void share_mode(const OutputState *next)
{
    struct wlr_output_head_v1 *head;
    struct wl_resource *r, *m;
    gboolean one = FALSE, all = TRUE;

    if (!next->enabled) return;
    wl_list_for_each(head, &manager->heads, link)
        if (head->state.output == next->output) break;
    if (&head->link == &manager->heads) return;

    wl_resource_for_each(m, &head->mode_resources)
        if (wl_resource_get_user_data(m) == next->mode) one = TRUE;
    wl_resource_for_each(r, &head->resources) {
        gboolean knows = FALSE;

        wl_resource_for_each(m, &head->mode_resources)
            if (wl_resource_get_client(m) == wl_resource_get_client(r) &&
                wl_resource_get_user_data(m) == next->mode)
                knows = TRUE;
        all = all && knows;
    }
    if (one && !all) head->output_destroy.notify(&head->output_destroy, NULL);
}

/*! Tells who follows the layout: the core, only of areas that changed, layer
  surfaces, taskbars, the pointer and output management clients. */
static void layout_changed(gint pointer_x, gint pointer_y)
{
    struct wlr_output_configuration_v1 *config;
    Rect *was = areas;
    guint n_was = n_areas;
    gboolean changed = FALSE, reserved;
    ObOutputMove *moved = g_new(ObOutputMove, g_list_length(outputs) + 1);
    guint n_moved = 0;
    GList *it;

    config = wlr_output_configuration_v1_create();
    areas = g_new0(Rect, g_list_length(outputs) + 1);
    n_areas = 0;
    for (it = outputs; it; it = g_list_next(it)) {
        WlrOutput *o = it->data;
        struct wlr_box box;

        wlr_output_configuration_head_v1_create(config, o->output)->state =
            o->state;
        share_mode(&o->state);
        if (!o->state.enabled) continue;
        wlr_output_layout_get_box(lw_layout, o->output, &box);
        RECT_SET(areas[n_areas], box.x, box.y, box.width, box.height);
        if (o->told.width && (o->told.x != box.x || o->told.y != box.y)) {
            moved[n_moved].from = o->told;
            moved[n_moved++].to = areas[n_areas];
        }
        ++n_areas;
    }
    if (n_areas || !was) {
        guint i = 0;

        for (it = outputs; it; it = g_list_next(it)) {
            WlrOutput *o = it->data;
            if (o->state.enabled) o->told = areas[i++];
            else RECT_SET(o->told, 0, 0, 0, 0);
        }
        changed = n_areas != n_was ||
            (was && memcmp(areas, was, n_areas * sizeof(Rect)));
        g_free(was);
    } else {
        /* all are off: the windows stay where they are for when one comes
           on again */
        g_free(areas);
        areas = was;
        n_areas = n_was;
    }

    /* wlroots took it into the layout at each step of the way, also while a
       client holds it */
    lw_cursor_place(pointer_x, pointer_y);
    reserved = lw_layers_outputs_changed();
    if (telling && (changed || reserved)) {
        lw_begin(0);
        if (changed) lw_events->outputs_changed(moved, n_moved);
        else lw_events->reserved_changed();
        lw_end();
    }
    g_free(moved);
    lw_xw_main_monitor(TRUE);
    lw_toplevels_place();
    lw_pointer_refresh(0);
    wlr_output_manager_v1_set_configuration(manager, config);
}

/* what is remembered */

/*! What a monitor is known by: what it says of itself, and its connector if
  it says nothing or its twin is connected too. */
static gchar *monitor_id(const WlrOutput *o)
{
    const struct wlr_output *a = o->output;
    gboolean twin = FALSE;
    gchar *text, *id;
    GList *it;

    if (!a->make && !a->model && !a->serial) return g_strescape(a->name, NULL);
    for (it = outputs; it; it = g_list_next(it)) {
        const struct wlr_output *b = ((WlrOutput*)it->data)->output;
        if (a != b && !g_strcmp0(a->make, b->make) &&
            !g_strcmp0(a->model, b->model) &&
            !g_strcmp0(a->serial, b->serial))
            twin = TRUE;
    }
    text = g_strdup_printf("%s/%s/%s%s%s", a->make ? a->make : "",
                           a->model ? a->model : "",
                           a->serial ? a->serial : "",
                           twin ? " on " : "", twin ? a->name : "");
    id = g_strescape(text, NULL);
    g_free(text);
    return id;
}

/*! The ids of the monitors, in their order, and the name of the group that
  has them; an id may have what a group's name may not. */
static gchar **monitor_ids(gchar **group)
{
    GPtrArray *ids = g_ptr_array_new();
    GList *it, *sorted = NULL;
    GString *all = g_string_new(NULL);
    gchar *sum;

    for (it = outputs; it; it = g_list_next(it)) {
        gchar *id = monitor_id(it->data);
        g_ptr_array_add(ids, id);
        sorted = g_list_insert_sorted(sorted, id, (GCompareFunc)strcmp);
    }
    for (it = sorted; it; it = g_list_next(it))
        g_string_append_printf(all, "%s\n", (gchar*)it->data);
    sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, all->str, -1);
    *group = g_strconcat("monitors-", sum, NULL);
    g_free(sum);
    g_string_free(all, TRUE);
    g_list_free(sorted);
    g_ptr_array_add(ids, NULL);
    return (gchar**)g_ptr_array_free(ids, FALSE);
}

static gchar *state_path(void)
{
    const gchar *dir = g_getenv("XDG_STATE_HOME");

    if (dir && g_path_is_absolute(dir))
        return g_build_filename(dir, "lumen", "outputs", NULL);
    return g_build_filename(g_get_home_dir(), ".local", "state", "lumen",
                            "outputs", NULL);
}

/*! What the file has; empty if it has nothing good. */
static GKeyFile *state_load(const gchar *path)
{
    GKeyFile *f = g_key_file_new();
    GError *e = NULL;
    struct stat st;

    if (stat(path, &st) < 0) return f;
    if (!S_ISREG(st.st_mode) || st.st_size > MAX_FILE)
        g_message("%s is not a list of monitors", path);
    else if (!g_key_file_load_from_file(f, path, G_KEY_FILE_NONE, &e)) {
        g_message("Could not read %s: %s", path, e->message);
        g_error_free(e);
        /* it may have read a part */
        g_key_file_free(f);
        f = g_key_file_new();
    }
    return f;
}

static void state_key(gchar *key, gsize size, guint i, const gchar *what)
{
    g_snprintf(key, size, "%u-%s", i, what);
}

/*! Keeps what the monitors are set to now, for this set of them. */
static void remember(void)
{
    gchar *path = state_path(), *dir = g_path_get_dirname(path);
    gchar *group, *data, *text, key[32];
    gchar **ids = monitor_ids(&group);
    GKeyFile *f = state_load(path);
    GError *e = NULL;
    GList *it;
    guint i;

    g_key_file_remove_group(f, group, NULL);
    for (it = outputs, i = 0; it; it = g_list_next(it), ++i) {
        const OutputState *s = &((WlrOutput*)it->data)->state;

        state_key(key, sizeof(key), i, "monitor");
        g_key_file_set_string(f, group, key, ids[i]);
        state_key(key, sizeof(key), i, "enabled");
        g_key_file_set_boolean(f, group, key, s->enabled);
        state_key(key, sizeof(key), i, "mode");
        text = g_strdup_printf("%dx%d@%d",
            s->mode ? s->mode->width : s->custom_mode.width,
            s->mode ? s->mode->height : s->custom_mode.height,
            s->mode ? s->mode->refresh : s->custom_mode.refresh);
        g_key_file_set_string(f, group, key, text);
        g_free(text);
        state_key(key, sizeof(key), i, "position");
        text = g_strdup_printf("%d,%d", s->x, s->y);
        g_key_file_set_string(f, group, key, text);
        g_free(text);
        state_key(key, sizeof(key), i, "transform");
        g_key_file_set_integer(f, group, key, s->transform);
        state_key(key, sizeof(key), i, "scale");
        g_key_file_set_double(f, group, key, s->scale);
        state_key(key, sizeof(key), i, "adaptive-sync");
        g_key_file_set_boolean(f, group, key, s->adaptive_sync_enabled);
    }
    data = g_key_file_to_data(f, NULL, NULL);
    g_mkdir_with_parents(dir, 0700);
    /* a new file takes the old one's place */
    if (!g_file_set_contents(path, data, -1, &e)) {
        g_message("Could not remember the monitors: %s", e->message);
        g_error_free(e);
    }
    g_free(data);
    g_key_file_free(f);
    g_strfreev(ids);
    g_free(group);
    g_free(dir);
    g_free(path);
}

/*! Reads the I-th monitor of a group into S; SAVED: with the mode it had
  then. */
static gboolean recall_one(GKeyFile *f, const gchar *group, guint i,
                           OutputState *s, OutputState *saved)
{
    const OutputState before = *s;
    struct wlr_output_mode *m;
    gint w, h, refresh;
    gboolean ok;
    GError *e = NULL;
    gchar key[32], *mode, *position;

    state_key(key, sizeof(key), i, "enabled");
    s->enabled = g_key_file_get_boolean(f, group, key, &e);
    state_key(key, sizeof(key), i, "transform");
    if (!e) s->transform = g_key_file_get_integer(f, group, key, &e);
    state_key(key, sizeof(key), i, "scale");
    if (!e) s->scale = g_key_file_get_double(f, group, key, &e);
    if (e) {
        g_error_free(e);
        return FALSE;
    }
    state_key(key, sizeof(key), i, "adaptive-sync");
    if (s->output->adaptive_sync_supported)
        s->adaptive_sync_enabled =
            g_key_file_get_boolean(f, group, key, NULL);

    state_key(key, sizeof(key), i, "mode");
    mode = g_key_file_get_string(f, group, key, NULL);
    state_key(key, sizeof(key), i, "position");
    position = g_key_file_get_string(f, group, key, NULL);
    ok = mode && sscanf(mode, "%dx%d@%d", &w, &h, &refresh) == 3 &&
        position && sscanf(position, "%d,%d", &s->x, &s->y) == 2;
    g_free(mode);
    g_free(position);
    if (!ok) return FALSE;

    *saved = *s;
    saved->mode = NULL;
    saved->custom_mode.width = w;
    saved->custom_mode.height = h;
    saved->custom_mode.refresh = refresh;
    if (!s->enabled) {
        /* it is not used now, but it is when the monitor comes on */
        saved->enabled = TRUE;
        ok = state_valid(saved);
        saved->enabled = FALSE;
        if (!ok) {
            *s = before;
            s->enabled = FALSE;
            if (ABS((gint64)saved->x) <= MAX_POSITION &&
                ABS((gint64)saved->y) <= MAX_POSITION) {
                s->x = saved->x;
                s->y = saved->y;
            }
            *saved = *s;
            return TRUE;
        }
    }
    if (wl_list_empty(&s->output->modes)) {
        *s = *saved;
        return TRUE;
    }
    /* only a mode it has, as the monitor may be dark in any other: that size,
       at the closest refresh, or the one it prefers */
    s->mode = NULL;
    wl_list_for_each(m, &s->output->modes, link)
        if (m->width == w && m->height == h &&
            (!s->mode || ABS((gint64)m->refresh - refresh) <
             ABS((gint64)s->mode->refresh - refresh)))
            s->mode = m;
    if (!s->mode) {
        s->mode = wlr_output_preferred_mode(s->output);
        g_message("Output %s does not list the mode %dx%d it was set to; "
                  "it gets %dx%d", s->output->name, w, h, s->mode->width,
                  s->mode->height);
    }
    return TRUE;
}

/*! Sets the monitors to what is remembered of this set of them. */
static gboolean recall(void)
{
    gchar *path = state_path(), *group, key[32];
    gchar **ids = monitor_ids(&group);
    GKeyFile *f = state_load(path);
    GArray *want = current_states(), *saved = current_states();
    GList **places = g_new0(GList*, want->len + 1), *order = NULL;
    gboolean ok = g_key_file_has_group(f, group);
    GList *it;
    guint i, j;

    for (i = 0; ok && i < want->len; ++i) {
        gboolean found = FALSE;

        for (j = 0; ok && !found && j < want->len; ++j) {
            gchar *id;

            state_key(key, sizeof(key), j, "monitor");
            id = g_key_file_get_string(f, group, key, NULL);
            if ((found = !g_strcmp0(id, ids[i]))) {
                ok = recall_one(f, group, j, STATE(want, i),
                                STATE(saved, i));
                places[j] = g_list_nth(outputs, i);
            }
            g_free(id);
        }
        ok = ok && found;
    }
    /* what is beside one that lost its mode was placed for that one */
    if (ok && states_valid(want) && states_valid(saved))
        for (i = 0; i < want->len; ++i) {
            gint w, h;

            if (!STATE(want, i)->enabled) continue;
            state_size(STATE(saved, i), &w, &h);
            make_room(want, i, w, h);
        }
    /* a file never leaves the user in the dark */
    if (ok && !(states_valid(want) && any_on(want) && commit(want))) {
        g_message("The layout in %s does not work for these monitors", path);
        ok = FALSE;
    }
    /* what is off now is meant to be */
    if (ok)
        for (it = outputs; it; it = g_list_next(it))
            ((WlrOutput*)it->data)->failed = FALSE;
    /* one that was unplugged, as some seem to be while they sleep, came last:
       it is the one it was */
    for (i = 0; ok && i < want->len; ++i) ok = places[i] != NULL;
    if (ok) {
        for (i = want->len; i > 0; --i)
            order = g_list_prepend(order, places[i - 1]->data);
        g_list_free(outputs);
        outputs = order;
    }
    g_free(places);
    g_array_free(want, TRUE);
    g_array_free(saved, TRUE);
    g_key_file_free(f);
    g_strfreev(ids);
    g_free(group);
    g_free(path);
    return ok;
}

/* plugging and unplugging */

static gint by_x(gconstpointer a, gconstpointer b)
{
    const OutputState *sa = *(OutputState *const*)a;
    const OutputState *sb = *(OutputState *const*)b;

    return sa->x < sb->x ? -1 : sa->x > sb->x;
}

/*! Side by side, in the order they have; the ones that are off after them. */
static void line_up(GArray *a)
{
    GPtrArray *sorted = g_ptr_array_new();
    gint w, h, on, x = 0;
    guint i;

    for (i = 0; i < a->len; ++i) g_ptr_array_add(sorted, STATE(a, i));
    g_ptr_array_sort(sorted, by_x);
    for (on = 1; on >= 0; --on)
        for (i = 0; i < sorted->len; ++i) {
            OutputState *s = g_ptr_array_index(sorted, i);

            if (s->enabled != on) continue;
            s->x = x;
            s->y = 0;
            state_size(s, &w, &h);
            x += w;
        }
    g_ptr_array_free(sorted, TRUE);
}

/*! Turns the Ith output on, at the right of the others, in the mode it
  prefers or else in the first one that works: it may be on a cable or an
  adapter that can't carry them all. */
static gboolean turn_on(guint i)
{
    GArray *want = current_states();
    OutputState *s = STATE(want, i);
    struct wlr_output_mode *m, *first = s->mode;
    gboolean ok;

    put_right(want, s);
    s->enabled = TRUE;
    ok = commit(want);
    if (first)
        wl_list_for_each(m, &s->output->modes, link) {
            if (ok) break;
            if (m == first) continue;
            s->mode = m;
            ok = commit(want);
        }
    g_array_free(want, TRUE);
    return ok;
}

/*! A set of monitors nothing is remembered about: the new ones come on at
  the right of the others, that close the gap an unplugged one LEFT. */
static void set_up(gboolean left)
{
    GArray *want = current_states();
    gboolean dark;
    GList *it;
    guint i;

    if (left) {
        /* the pointer could not cross the gap */
        if (!joined(want)) line_up(want);
        commit(want);
    }
    dark = !any_on(want);
    g_array_free(want, TRUE);
    /* one by one, as there may be more than the graphics card can drive */
    for (it = outputs, i = 0; it; it = g_list_next(it), ++i) {
        WlrOutput *o = it->data;

        /* one that failed may have had no room beside the one that LEFT */
        if (!o->fresh && !o->failed && !dark) continue;
        if (!turn_on(i)) {
            o->failed = TRUE;
            g_message("Output %s could not be turned on", o->output->name);
        }
    }
}

/*! An output asked for a change: the window it is in, in another compositor
  or on X, was resized. */
static void set_asked(WlrOutput *o)
{
    const struct wlr_output_state *asked = &o->asked;
    GArray *want = current_states();
    const gint i = g_list_index(outputs, o);
    OutputState *s = STATE(want, i);
    gint w, h;

    if (asked->committed & WLR_OUTPUT_STATE_ENABLED)
        s->enabled = asked->enabled;
    if (asked->committed & WLR_OUTPUT_STATE_MODE) {
        s->mode = asked->mode_type == WLR_OUTPUT_STATE_MODE_FIXED ?
            asked->mode : NULL;
        s->custom_mode.width = asked->custom_mode.width;
        s->custom_mode.height = asked->custom_mode.height;
        s->custom_mode.refresh = asked->custom_mode.refresh;
    }
    if (asked->committed & WLR_OUTPUT_STATE_SCALE)
        s->scale = asked->scale;
    if (asked->committed & WLR_OUTPUT_STATE_TRANSFORM)
        s->transform = asked->transform;
    o->asked.committed = 0;

    state_size(&o->state, &w, &h);
    make_room(want, i, w, h);
    commit(want);
    g_array_free(want, TRUE);
}

static void update_later(void);

static int settled(void *data)
{
    wl_event_source_remove(settling);
    settling = NULL;
    update_later();
    return 0;
}

static void update_idle(void *data)
{
    gboolean left = unplugged, plugged = left;
    GList *it;
    gint x, y;

    update = NULL;
    /* no monitor takes anything now, and would be taken for one that can't */
    if ((postponed = lw_session_away() || sleeping)) return;
    if (settling) {
        /* the rest may come yet */
        if (g_list_length(outputs) < slept_with) return;
        wl_event_source_remove(settling);
        settling = NULL;
    }
    unplugged = FALSE;
    lw_pointer_position(&x, &y);
    for (it = outputs; it; it = g_list_next(it))
        if (((WlrOutput*)it->data)->fresh) plugged = TRUE;
    if (plugged && outputs && !recall()) set_up(left);
    for (it = outputs; it; it = g_list_next(it)) {
        WlrOutput *o = it->data;

        o->fresh = FALSE;
        if (o->asked.committed) set_asked(o);
    }
    layout_changed(x, y);
}

static void update_later(void)
{
    if (!update)
        update = wl_event_loop_add_idle(
            wl_display_get_event_loop(lw_display), update_idle, NULL);
}

/*! Parts of a decoration are shown, hidden and drawn without their frame
  hearing of it. */
static void keep_opacity(WlrCanvas *c)
{
    if (c->opacity_set) lw_frame_apply_opacity(c);
}

static void output_frame(struct wl_listener *l, void *data)
{
    WlrOutput *o = wl_container_of(l, o, frame);
    struct wlr_scene_output *so =
        wlr_scene_get_scene_output(lw_scene, o->output);
    struct timespec now;

    /* while another console shows no commit works, and clients told to go on
       would draw as fast as they can: lw_outputs_back() goes on */
    if (!so || o->asleep || lw_session_away() || lw_sizing_holds()) return;
    lw_welcome_frame();
    lw_canvas_each(keep_opacity);
    lw_effects_before(so);
    wlr_scene_output_commit(so, NULL);
    lw_effects_after(so);
    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(so, &now);
}

static void buffer_frame_done(struct wlr_scene_buffer *b, int x, int y,
                              void *now)
{
    /* one that shows on another monitor too hears it there */
    if (!b->primary_output) wlr_scene_buffer_send_frame_done(b, now);
}

/*! Tells the clients on a monitor to draw their next frame. */
static void frame_done(WlrOutput *o)
{
    struct wlr_scene_output *so =
        wlr_scene_get_scene_output(lw_scene, o->output);
    struct timespec now;

    if (!so) return;
    clock_gettime(CLOCK_MONOTONIC, &now);
    /* to the scene nothing is on a monitor that is off */
    if (o->asleep)
        wlr_scene_output_for_each_buffer(so, buffer_frame_done, &now);
    else wlr_scene_output_send_frame_done(so, &now);
}

void lw_outputs_go_on(gboolean draw)
{
    GList *it;

    if (lw_session_away()) return;
    for (it = outputs; it; it = g_list_next(it)) {
        WlrOutput *o = it->data;

        if (draw) wlr_output_schedule_frame(o->output);
        else frame_done(o);
    }
}

/* sleeping */

static void wake(const struct wlr_output *only);

/*! A client that waits for a frame to go on, as games and players do, must
  not stop for as long as the monitor sleeps: X11's don't. */
static int asleep_frame(void *data)
{
    GList *it;

    if (!sleeping) return 0;
    if (!lw_session_away())
        for (it = outputs; it; it = g_list_next(it))
            if (((WlrOutput*)it->data)->asleep) frame_done(it->data);
    /* somebody came and one did not come on: who sees it black may just
       wait */
    if (wake_tries && g_get_monotonic_time() >= wake_after) {
        --wake_tries;
        wake(NULL);
        if (!sleeping) return 0;
    }
    wl_event_source_timer_update(asleep_frames, ASLEEP_FRAME);
    return 0;
}

/*! Turns on those of OUTPUTS that sleep, or ONLY that one. */
static void wake(const struct wlr_output *only)
{
    GArray *want;
    GList *it;
    gint x, y;

    /* lw_outputs_back() comes here again */
    if (!sleeping || lw_session_away()) return;
    if (g_get_monotonic_time() < wake_after) return;

    want = g_array_new(FALSE, FALSE, sizeof(OutputState));
    for (it = outputs; it; it = g_list_next(it)) {
        WlrOutput *o = it->data;

        if (!o->asleep || (only && o->output != only)) continue;
        o->asleep = FALSE;
        g_array_append_val(want, o->state);
    }
    if (!commit_monitors(want, FALSE)) {
        /* not together: the ones that can */
        for (it = outputs; it; it = g_list_next(it)) {
            WlrOutput *o = it->data;

            if (!o->state.enabled || o->asleep || o->output->enabled)
                continue;
            g_array_set_size(want, 0);
            g_array_append_val(want, o->state);
            if (commit_monitors(want, FALSE)) continue;
            /* asleep_frame() and the next input try again */
            g_message("Output %s did not wake", o->output->name);
            o->asleep = TRUE;
            wake_after = g_get_monotonic_time() + WAKE_AGAIN * 1000;
        }
    }
    g_array_free(want, TRUE);

    sleeping = FALSE;
    for (it = outputs; it; it = g_list_next(it))
        if (((WlrOutput*)it->data)->asleep) sleeping = TRUE;
    if (sleeping) return;
    wake_tries = 0;

    if (postponed) {
        if (unplugged && g_list_length(outputs) < slept_with) {
            if (!settling)
                settling = wl_event_loop_add_timer(
                    wl_display_get_event_loop(lw_display), settled, NULL);
            wl_event_source_timer_update(settling, SETTLE);
        } else
            update_later();
    } else if (stale) {
        lw_pointer_position(&x, &y);
        layout_changed(x, y);
    }
    stale = FALSE;
}

static void wake_idle(void *data)
{
    waking = NULL;
    if (sleeping) wake_tries = WAKE_TRIES;
    wake(NULL);
}

void lw_outputs_wake(void)
{
    /* later, as input may come while wlroots commits */
    if (sleeping && !waking)
        waking = wl_event_loop_add_idle(wl_display_get_event_loop(lw_display),
                                        wake_idle, NULL);
}

void lw_output_power(struct wlr_output *output, gboolean on)
{
    WlrOutput *o = find(output);
    struct wlr_output_state s;

    if (!o || !o->state.enabled) return;
    if (on) {
        wake(output);
        return;
    }
    /* on another console it isn't Lumen's to turn off */
    if (o->asleep || lw_session_away()) return;
    wlr_output_state_init(&s);
    wlr_output_state_set_enabled(&s, false);
    if (wlr_output_commit_state(output, &s)) {
        if (!sleeping) slept_with = g_list_length(outputs);
        o->asleep = sleeping = TRUE;
        wake_tries = 0;
        wl_event_source_timer_update(asleep_frames, ASLEEP_FRAME);
    } else
        g_message("Output %s could not be turned off", output->name);
    wlr_output_state_finish(&s);
}

void lw_outputs_back(void)
{
    GList *it;

    for (it = outputs; it; it = g_list_next(it))
        wlr_output_schedule_frame(((WlrOutput*)it->data)->output);
    /* one that failed is tried again, as if just plugged in */
    for (it = outputs; it; it = g_list_next(it)) {
        WlrOutput *o = it->data;

        if (!o->failed) continue;
        o->fresh = TRUE;
        postponed = TRUE;
    }
    if (postponed) update_later();
}

static void output_request_state(struct wl_listener *l, void *data)
{
    WlrOutput *o = wl_container_of(l, o, request_state);
    const struct wlr_output_state *s =
        ((struct wlr_output_event_request_state*)data)->state;

    if (s->committed & WLR_OUTPUT_STATE_ENABLED)
        o->asked.enabled = s->enabled;
    if (s->committed & WLR_OUTPUT_STATE_MODE) {
        o->asked.mode_type = s->mode_type;
        o->asked.mode = s->mode;
        o->asked.custom_mode = s->custom_mode;
    }
    if (s->committed & WLR_OUTPUT_STATE_SCALE) o->asked.scale = s->scale;
    if (s->committed & WLR_OUTPUT_STATE_TRANSFORM)
        o->asked.transform = s->transform;
    o->asked.committed |= s->committed;
    update_later();
}

static void output_free(WlrOutput *o)
{
    wl_list_remove(&o->frame.link);
    wl_list_remove(&o->request_state.link);
    wl_list_remove(&o->destroy.link);
    lw_welcome_forget(o->output);
    outputs = g_list_remove(outputs, o);
    g_free(o);
}

static void output_destroy(struct wl_listener *l, void *data)
{
    WlrOutput *o = wl_container_of(l, o, destroy);

    output_free(o);
    unplugged = TRUE;
    update_later();
}

/*! Where a connector was among all there were; a new one is the last. */
static guint connector_place(const gchar *name)
{
    guint i;

    if (!connectors) connectors = g_ptr_array_new_with_free_func(g_free);
    for (i = 0; i < connectors->len; ++i)
        if (!strcmp(connectors->pdata[i], name)) return i;
    g_ptr_array_add(connectors, g_strdup(name));
    return i;
}

static gint by_connector(gconstpointer a, gconstpointer b)
{
    const guint pa = connector_place(((const WlrOutput*)a)->output->name);
    const guint pb = connector_place(((const WlrOutput*)b)->output->name);

    return pa < pb ? -1 : pa > pb;
}

static void output_new(struct wl_listener *l, void *data)
{
    struct wlr_output *output = data;
    WlrOutput *o;

    if (!wlr_output_init_render(output, allocator, renderer)) {
        g_message("Output %s could not be set up", output->name);
        return;
    }
    o = g_new0(WlrOutput, 1);
    o->output = output;
    o->fresh = TRUE;
    o->state.output = output;
    o->state.mode = wlr_output_preferred_mode(output);
    o->state.custom_mode.width = output->width;
    o->state.custom_mode.height = output->height;
    o->state.custom_mode.refresh = output->refresh;
    o->state.scale = output->scale;
    o->state.transform = output->transform;
    /* wlroots' nested backends have it on, and don't take off for it */
    o->state.adaptive_sync_enabled =
        output->adaptive_sync_status == WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED;
    o->frame.notify = output_frame;
    wl_signal_add(&output->events.frame, &o->frame);
    o->request_state.notify = output_request_state;
    wl_signal_add(&output->events.request_state, &o->request_state);
    o->destroy.notify = output_destroy;
    wl_signal_add(&output->events.destroy, &o->destroy);
    connector_place(output->name);
    outputs = g_list_insert_sorted(outputs, o, by_connector);
    update_later();
}

/* what clients ask */

static void manager_request(struct wlr_output_configuration_v1 *config,
                            gboolean test)
{
    struct wlr_output_configuration_head_v1 *head;
    GArray *want = current_states();
    gboolean ok;
    guint i;

    wl_list_for_each(head, &config->heads, link)
        for (i = 0; i < want->len; ++i) {
            OutputState *s = STATE(want, i);

            if (s->output != head->state.output) continue;
            /* one that goes off keeps the rest */
            if (head->state.enabled) *s = head->state;
            else s->enabled = FALSE;
        }
    ok = states_valid(want);
    if (ok && test)
        ok = commit_monitors(want, TRUE);
    else if (ok) {
        gint x, y;

        lw_pointer_position(&x, &y);
        if ((ok = commit(want))) {
            /* all off is for now, not for the next start */
            if (any_on(want)) remember();
            /* a monitor that sleeps has its new size once it wakes, and one
               that seems unplugged keeps its windows */
            if (sleeping) stale = TRUE;
            else layout_changed(x, y);
        }
    }
    g_array_free(want, TRUE);

    if (ok) wlr_output_configuration_v1_send_succeeded(config);
    else wlr_output_configuration_v1_send_failed(config);
    wlr_output_configuration_v1_destroy(config);
}

static void handle_apply(struct wl_listener *l, void *data)
{
    manager_request(data, FALSE);
}

static void handle_test(struct wl_listener *l, void *data)
{
    manager_request(data, TRUE);
}

/* what the core asks */

guint lw_output_count(void)
{
    if (!n_areas) {
        /* no output yet: pretend there is one, so the core has a screen */
        g_free(areas);
        areas = g_new0(Rect, 1);
        RECT_SET(areas[0], 0, 0, 1024, 768);
        n_areas = 1;
    }
    return n_areas;
}

void lw_output_area(guint output, Rect *area)
{
    g_return_if_fail(output < n_areas);
    *area = areas[output];
}

const gchar *lw_output_name(guint output)
{
    GList *it;

    for (it = outputs; it; it = g_list_next(it)) {
        const WlrOutput *o = it->data;

        if (o->state.enabled && !output--) return o->output->name;
    }
    return NULL;
}

void lw_layout_size(gint *width, gint *height)
{
    guint i, n = lw_output_count();

    /* the layout starts at 0, 0 */
    *width = *height = 0;
    for (i = 0; i < n; ++i) {
        *width = MAX(*width, areas[i].x + areas[i].width);
        *height = MAX(*height, areas[i].y + areas[i].height);
    }
}

/* lifetime */

void lw_outputs_tell(gboolean tell)
{
    telling = tell;
}

void lw_outputs_startup(struct wlr_backend *b, struct wlr_allocator *a,
                        struct wlr_renderer *r)
{
    backend = b;
    allocator = a;
    renderer = r;
    scene_layout = wlr_scene_attach_output_layout(lw_scene, lw_layout);
    new_output.notify = output_new;
    wl_signal_add(&backend->events.new_output, &new_output);

    asleep_frames = wl_event_loop_add_timer(
        wl_display_get_event_loop(lw_display), asleep_frame, NULL);

    manager = wlr_output_manager_v1_create(lw_display);
    manager_apply.notify = handle_apply;
    wl_signal_add(&manager->events.apply, &manager_apply);
    manager_test.notify = handle_test;
    wl_signal_add(&manager->events.test, &manager_test);
}

void lw_outputs_shutdown(void)
{
    if (update) wl_event_source_remove(update);
    if (waking) wl_event_source_remove(waking);
    if (settling) wl_event_source_remove(settling);
    wl_event_source_remove(asleep_frames);
    update = waking = settling = NULL;
    wl_list_remove(&new_output.link);
    wl_list_remove(&manager_apply.link);
    wl_list_remove(&manager_test.link);
    while (outputs) output_free(outputs->data);
    if (connectors) g_ptr_array_free(connectors, TRUE);
    connectors = NULL;
    g_free(areas);
    areas = NULL;
    n_areas = 0;
}
