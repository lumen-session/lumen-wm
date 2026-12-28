/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-lock.c for the Lumen window manager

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

/* ext-session-lock: a program such as swaylock locks the session. This is a
   security boundary, so it doesn't rest on that program behaving:

   - one opaque cover, larger than any layout, sits above everything else in
     the scene from the moment a lock is asked for until its client unlocks.
     Outputs that come or change have nothing to wait for: whatever they show
     of the scene is under it. Lock surfaces go on top of it.
   - the client hears it is locked once every output that is on has shown
     the cover.
   - when the client dies the cover stays, and another one may take over.
   - backend-wlr-input.c gives input to the lock surfaces alone while
     lw_locked().

   LUMEN_START_LOCKED has it locked before it shows anything, for a session
   that nobody logged in to: it is the command that locks and asks for the
   password. Until that unlocks, it is started again whenever it dies, and if
   it can't be, Lumen ends, with an error, and never uncovers. The login
   screen's picture, if there is one (backend-wlr-welcome.c), shows on the
   cover meanwhile. */

#include "backend-wlr-int.h"

#include <signal.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_session_lock_v1.h>

/* times in a row that the locker may end at once */
#define LOCKER_TRIES 5
/* ms after which it did not end at once, and between its tries */
#define LOCKER_LASTS 10000
#define LOCKER_AGAIN 200
/* and that it may take to lock */
#define LOCKER_HANGS 30000

/* from the layout's origin to each side */
#define COVER_REACH (1 << 20)

typedef struct {
    struct wlr_output *wlr;
    struct wl_listener commit, present, destroy;
    /* it showed the cover, or the commit that will is on its way */
    gboolean covered, waiting;
    guint32 seq;
} LockOutput;

typedef struct {
    struct wlr_session_lock_surface_v1 *wlr;
    struct wlr_scene_tree *tree;
    struct wl_listener map, destroy;
    gint width, height;         /* what it was last told */
} LockSurface;

static struct wlr_session_lock_manager_v1 *manager;
static struct wl_listener new_lock, new_output, layout_change;
static struct wlr_scene_tree *tree;     /* the cover and the surfaces */
static gboolean locked;
/* who locked; NULL while locked: it died */
static struct wlr_session_lock_v1 *lock;
static struct wl_listener new_surface, unlock, lock_destroy;
/* LUMEN_START_LOCKED, until it is unlocked */
static gchar *locker;
static GPid locker_pid;         /* 0: it doesn't run */
static guint locker_watch, locker_later, locker_late;
static guint32 locker_since;
static gint locker_failed;
static GList *outputs;          /* LockOutput */
static GList *surfaces;         /* LockSurface, in the order they came */

gboolean lw_locked(void)
{
    return locked;
}

/* the outputs show the cover */

static void say_locked(void)
{
    GList *it;

    if (!locked || !lock || lock->locked_sent) return;
    for (it = outputs; it; it = g_list_next(it)) {
        LockOutput *o = it->data;
        if (o->wlr->enabled && !o->covered) return;
    }
    wlr_session_lock_v1_send_locked(lock);
}

static void output_commit(struct wl_listener *l, void *data)
{
    LockOutput *o = wl_container_of(l, o, commit);
    const struct wlr_output_event_commit *e = data;

    if (!locked) return;
    if (!o->wlr->enabled) {
        o->covered = o->waiting = FALSE;
        say_locked();
    } else if (!o->covered && !o->waiting &&
               (e->state->committed & WLR_OUTPUT_STATE_BUFFER))
    {
        /* drawn since the cover is there */
        o->waiting = TRUE;
        o->seq = o->wlr->commit_seq;
    }
}

static void output_present(struct wl_listener *l, void *data)
{
    LockOutput *o = wl_container_of(l, o, present);
    const struct wlr_output_event_present *e = data;

    /* not one from before the cover */
    if (!locked || !o->waiting || (gint32)(e->commit_seq - o->seq) < 0)
        return;
    o->waiting = FALSE;
    if (e->presented) {
        o->covered = TRUE;
        say_locked();
    } else
        wlr_output_schedule_frame(o->wlr);
}

static void output_destroy(struct wl_listener *l, void *data)
{
    LockOutput *o = wl_container_of(l, o, destroy);

    wl_list_remove(&o->commit.link);
    wl_list_remove(&o->present.link);
    wl_list_remove(&o->destroy.link);
    outputs = g_list_remove(outputs, o);
    g_free(o);
    say_locked();
}

static void output_new(struct wl_listener *l, void *data)
{
    LockOutput *o = g_new0(LockOutput, 1);

    o->wlr = data;
    o->commit.notify = output_commit;
    wl_signal_add(&o->wlr->events.commit, &o->commit);
    o->present.notify = output_present;
    wl_signal_add(&o->wlr->events.present, &o->present);
    o->destroy.notify = output_destroy;
    wl_signal_add(&o->wlr->events.destroy, &o->destroy);
    outputs = g_list_append(outputs, o);
}

/* the lock's surfaces */

static void surface_place(LockSurface *s)
{
    struct wlr_box box;

    wlr_output_layout_get_box(lw_layout, s->wlr->output, &box);
    /* its output is off: it keeps its size until it is on again, out of the
       way of the one that may be there now */
    wlr_scene_node_set_enabled(&s->tree->node, !wlr_box_empty(&box));
    if (wlr_box_empty(&box)) return;
    wlr_scene_node_set_position(&s->tree->node, box.x, box.y);
    if (box.width == s->width && box.height == s->height) return;
    s->width = box.width;
    s->height = box.height;
    wlr_session_lock_surface_v1_configure(s->wlr, s->width, s->height);
}

/*! The lock surfaces are others, or elsewhere. */
static void surfaces_changed(void)
{
    if (!locked) return;
    lw_keyboard_refocus();
    lw_pointer_refresh(0);
}

static void surface_map(struct wl_listener *l, void *data)
{
    surfaces_changed();
}

static void surface_destroy(struct wl_listener *l, void *data)
{
    LockSurface *s = wl_container_of(l, s, destroy);

    wl_list_remove(&s->map.link);
    wl_list_remove(&s->destroy.link);
    wlr_scene_node_destroy(&s->tree->node);
    surfaces = g_list_remove(surfaces, s);
    g_free(s);
    surfaces_changed();
}

static void surface_new(struct wl_listener *l, void *data)
{
    LockSurface *s = g_new0(LockSurface, 1);

    s->wlr = data;
    s->tree = wlr_scene_subsurface_tree_create(tree, s->wlr->surface);
    s->map.notify = surface_map;
    wl_signal_add(&s->wlr->surface->events.map, &s->map);
    s->destroy.notify = surface_destroy;
    wl_signal_add(&s->wlr->events.destroy, &s->destroy);
    surfaces = g_list_append(surfaces, s);
    surface_place(s);
}

static void layout_changed(struct wl_listener *l, void *data)
{
    GList *it;

    for (it = surfaces; it; it = g_list_next(it))
        surface_place(it->data);
    surfaces_changed();
}

struct wlr_surface *lw_lock_surface_at(gdouble x, gdouble y, gdouble *sx,
                                       gdouble *sy)
{
    struct wlr_scene_node *n = wlr_scene_node_at(&tree->node, x, y, sx, sy);
    struct wlr_scene_surface *s;

    if (!n || n->type != WLR_SCENE_NODE_BUFFER) return NULL;
    s = wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(n));
    return s ? s->surface : NULL;
}

struct wlr_surface *lw_lock_keyboard(void)
{
    struct wlr_surface *first = NULL;
    struct wlr_output *under;
    GList *it;
    gint x, y;

    lw_pointer_position(&x, &y);
    under = wlr_output_layout_output_at(lw_layout, x, y);
    for (it = surfaces; it; it = g_list_next(it)) {
        LockSurface *s = it->data;
        if (!s->wlr->surface->mapped) continue;
        if (s->wlr->output == under) return s->wlr->surface;
        if (!first) first = s->wlr->surface;
    }
    return first;
}

/* the locker of a session that starts locked */

static gboolean locker_run(gpointer data);

static void locker_again(void)
{
    if (!locked || !locker || locker_pid || locker_later) return;
    if (locker_failed >= LOCKER_TRIES) {
        g_message("Nothing can unlock the session: \"%s\" ends without "
                  "asking for the password", locker);
        lw_give_up();
        return;
    }
    locker_later = g_timeout_add(LOCKER_AGAIN * (locker_failed + 1),
                                 locker_run, NULL);
}

static void locker_ended(GPid pid, gint status, gpointer data)
{
    g_spawn_close_pid(pid);
    locker_pid = 0;
    locker_watch = 0;
    if (!locker_late && lw_now() - locker_since >= LOCKER_LASTS)
        locker_failed = 0;
    if (locker_late) g_source_remove(locker_late);
    locker_late = 0;
    ++locker_failed;
    /* another may have the session; or this one's end isn't known yet. It is
       for lock_gone() then */
    if (!lock) locker_again();
}

/*! It runs, but there is no lock: locker_ended() is next. */
static gboolean locker_hangs(gpointer data)
{
    if (lock) {
        locker_late = 0;
        return G_SOURCE_REMOVE;
    }
    kill(locker_pid, SIGKILL);
    return G_SOURCE_CONTINUE;
}

static gboolean locker_run(gpointer data)
{
    gchar **argv = NULL;
    GError *e = NULL;

    locker_later = 0;
    if (!locked || !locker || locker_pid || lock) return G_SOURCE_REMOVE;
    locker_since = lw_now();
    if (g_shell_parse_argv(locker, NULL, &argv, &e) &&
        g_spawn_async(NULL, argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
                      NULL, NULL, &locker_pid, &e))
    {
        locker_watch = g_child_watch_add(locker_pid, locker_ended, NULL);
        locker_late = g_timeout_add(LOCKER_HANGS, locker_hangs, NULL);
    }
    else {
        g_message("Could not start the screen locker: %s", e->message);
        g_error_free(e);
        locker_pid = 0;
        ++locker_failed;
        locker_again();
    }
    g_strfreev(argv);
    return G_SOURCE_REMOVE;
}

void lw_lock_run(void)
{
    locker_run(NULL);
}

/* locking and unlocking */

static void lock_unlock(struct wl_listener *l, void *data)
{
    locked = FALSE;
    g_free(locker);
    locker = NULL;
    lw_welcome_uncover();
    wlr_scene_node_set_enabled(&tree->node, FALSE);
    lw_input_unlock();
}

/*! It unlocked, or its client is gone: only lock_unlock() uncovers. */
static void lock_gone(struct wl_listener *l, void *data)
{
    wl_list_remove(&new_surface.link);
    wl_list_remove(&unlock.link);
    wl_list_remove(&lock_destroy.link);
    lock = NULL;
    locker_again();
}

static void lock_new(struct wl_listener *l, void *data)
{
    struct wlr_session_lock_v1 *w = data;
    GList *it;

    if (lock) {
        /* refused: one is alive */
        wlr_session_lock_v1_destroy(w);
        return;
    }
    lock = w;
    new_surface.notify = surface_new;
    wl_signal_add(&lock->events.new_surface, &new_surface);
    unlock.notify = lock_unlock;
    wl_signal_add(&lock->events.unlock, &unlock);
    lock_destroy.notify = lock_gone;
    wl_signal_add(&lock->events.destroy, &lock_destroy);

    if (!locked) {
        locked = TRUE;
        wlr_scene_node_raise_to_top(&tree->node);
        wlr_scene_node_set_enabled(&tree->node, TRUE);
        for (it = outputs; it; it = g_list_next(it)) {
            LockOutput *o = it->data;
            o->covered = o->waiting = FALSE;
            wlr_output_schedule_frame(o->wlr);
        }
        lw_input_lock();
    }
    /* no output is on, or the lock before this one covered them all */
    say_locked();
}

void lw_lock_startup(struct wlr_backend *backend)
{
    static const float black[4] = { 0, 0, 0, 1 };
    struct wlr_scene_rect *cover;

    tree = wlr_scene_tree_create(&lw_scene->tree);
    wlr_scene_node_set_enabled(&tree->node, FALSE);
    cover = wlr_scene_rect_create(tree, 2 * COVER_REACH, 2 * COVER_REACH,
                                  black);
    wlr_scene_node_set_position(&cover->node, -COVER_REACH, -COVER_REACH);

    manager = wlr_session_lock_manager_v1_create(lw_display);
    new_lock.notify = lock_new;
    wl_signal_add(&manager->events.new_lock, &new_lock);
    new_output.notify = output_new;
    wl_signal_add(&backend->events.new_output, &new_output);
    layout_change.notify = layout_changed;
    wl_signal_add(&lw_layout->events.change, &layout_change);

    locker = g_strdup(g_getenv("LUMEN_START_LOCKED"));
    /* not for a Lumen started from this one */
    g_unsetenv("LUMEN_START_LOCKED");
    if (!locker) return;
    /* nothing has had any input yet, so there is none to take away */
    locked = TRUE;
    wlr_scene_node_set_enabled(&tree->node, TRUE);
    lw_welcome_cover(tree);
}

void lw_lock_shutdown(void)
{
    /* the outputs' go with the outputs */
    wl_list_remove(&new_lock.link);
    wl_list_remove(&new_output.link);
    wl_list_remove(&layout_change.link);
    if (locker_watch) g_source_remove(locker_watch);
    if (locker_later) g_source_remove(locker_later);
    if (locker_late) g_source_remove(locker_late);
    locker_watch = locker_later = locker_late = 0;
    g_free(locker);
    locker = NULL;
}
