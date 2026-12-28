/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-constraints.c for the Lumen window manager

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

/* Pointer capture, for games: relative motion, and the constraints that
   lock the pointer or confine it to a region of a surface.

   A constraint holds only while its client has both the pointer and the
   keyboard, and the core has neither: a key binding, a menu, a drag or the
   screen lock takes the pointer out of it, and it comes back after.
   lw_constraints_check() compares what holds with what should; whatever
   changes one of those calls it. */

#include "backend-wlr-int.h"

#include <math.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_seat.h>

typedef struct {
    struct wlr_pointer_constraint_v1 *wlr;
    struct wl_listener commit, destroy;
} Constraint;

static struct wlr_relative_pointer_manager_v1 *relative;
static struct wlr_pointer_constraints_v1 *constraints;
static struct wl_listener new_constraint;
/* the one that holds the pointer, or NULL */
static Constraint *active;
static struct wl_event_source *check_later;

/* where things are */

typedef struct {
    struct wlr_surface *surface;
    gint x, y;
    gboolean found;
} Place;

static void find_surface(struct wlr_scene_buffer *b, int x, int y, void *data)
{
    struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(b);
    Place *p = data;

    if (!ss || ss->surface != p->surface) return;
    p->x = x;
    p->y = y;
    p->found = TRUE;
}

/*! Where a surface is on the layout; FALSE if it doesn't show. Asked each
  time, as windows move and subsurfaces in them. */
gboolean lw_surface_place(struct wlr_surface *s, gint *x, gint *y)
{
    Place p = { s, 0, 0, FALSE };

    if (!s->mapped) return FALSE;
    wlr_scene_node_for_each_buffer(&lw_scene->tree.node, find_surface, &p);
    *x = p.x;
    *y = p.y;
    return p.found;
}

/*! Where a constraint lets the pointer be, on the layout: its region, as far
  as it is on an output. */
static void layout_region(Constraint *c, pixman_region32_t *r)
{
    struct wlr_output_layout_output *lo;
    pixman_region32_t outputs;
    gint x, y;

    pixman_region32_init(r);
    if (!lw_surface_place(c->wlr->surface, &x, &y)) return;
    pixman_region32_copy(r, &c->wlr->region);
    pixman_region32_translate(r, x, y);

    pixman_region32_init(&outputs);
    wl_list_for_each(lo, &lw_layout->outputs, link) {
        struct wlr_box b;

        wlr_output_layout_get_box(lw_layout, lo->output, &b);
        pixman_region32_union_rect(&outputs, &outputs, b.x, b.y, b.width,
                                   b.height);
    }
    pixman_region32_intersect(r, r, &outputs);
    pixman_region32_fini(&outputs);
}

static gboolean inside(pixman_region32_t *r, gdouble x, gdouble y)
{
    return pixman_region32_contains_point(r, floor(x), floor(y), NULL);
}

/*! Moves x, y to the nearest point of r; FALSE if it is empty. */
static gboolean nearest(pixman_region32_t *r, gdouble *x, gdouble *y)
{
    gdouble best = INFINITY, bx = 0, by = 0;
    const pixman_box32_t *b;
    gint i, n;

    b = pixman_region32_rectangles(r, &n);
    for (i = 0; i < n; ++i) {
        gdouble cx = CLAMP(*x, b[i].x1, b[i].x2 - 1);
        gdouble cy = CLAMP(*y, b[i].y1, b[i].y2 - 1);
        gdouble d = hypot(cx - *x, cy - *y);

        if (d < best) {
            best = d;
            bx = cx;
            by = cy;
        }
    }
    if (!n) return FALSE;
    *x = bx;
    *y = by;
    return TRUE;
}

/* which one holds */

static gboolean has_keyboard(struct wlr_surface *s)
{
    struct wlr_surface *k = lw_seat->keyboard_state.focused_surface;
    WlrSurface *w = lw_surface_of(s);

    if (!k) return FALSE;
    /* any surface of the window will do; what isn't a window (a layer
       surface, an X11 menu) has to have it itself */
    if (w) return w == lw_surface_of(k);
    return wlr_surface_get_root_surface(s) == wlr_surface_get_root_surface(k);
}

/*! The constraint that may hold the pointer now, wherever it is. */
static Constraint *wanted(void)
{
    struct wlr_surface *s = lw_seat->pointer_state.focused_surface;
    struct wlr_pointer_constraint_v1 *c;

    if (!s || !s->mapped || lw_input_taken() || !has_keyboard(s)) return NULL;
    c = wlr_pointer_constraints_v1_constraint_for_surface(constraints, s,
                                                          lw_seat);
    /* one being destroyed is still listed, without its data */
    return c ? c->data : NULL;
}

/*! Where a client that lets go of the lock had its own cursor. Not when it
  lost the pointer: that is somewhere else by then, or the core's. */
static gboolean cursor_hint(Constraint *c, gdouble *x, gdouble *y)
{
    struct wlr_surface *s = c->wlr->surface;
    gdouble hx = c->wlr->current.cursor_hint.x;
    gdouble hy = c->wlr->current.cursor_hint.y;
    gint sx, sy;

    if (c->wlr->type != WLR_POINTER_CONSTRAINT_V1_LOCKED ||
        !c->wlr->current.cursor_hint.enabled || lw_input_taken() ||
        lw_seat->pointer_state.focused_surface != s ||
        hx < 0 || hy < 0 || hx >= s->current.width ||
        hy >= s->current.height || !lw_surface_place(s, &sx, &sy))
        return FALSE;
    *x = sx + hx;
    *y = sy + hy;
    return TRUE;
}

static void deactivate(void)
{
    Constraint *c = active;
    gdouble x, y;
    gboolean hint = cursor_hint(c, &x, &y);

    active = NULL;
    /* a oneshot one is destroyed here */
    wlr_pointer_constraint_v1_send_deactivated(c->wlr);
    if (hint) lw_cursor_place(x, y);
}

void lw_constraints_check(void)
{
    pixman_region32_t r;
    Constraint *c;
    gdouble x, y;
    gboolean in;

    if (!constraints) return;
    c = wanted();
    if (active && active != c) {
        deactivate();
        c = wanted();
    }
    /* the core isn't done: the focus may be on its way elsewhere */
    if (!c || (!active && check_later)) return;
    /* a lock's region only says where it may begin */
    if (c == active && c->wlr->type == WLR_POINTER_CONSTRAINT_V1_LOCKED)
        return;

    layout_region(c, &r);
    lw_cursor_at(&x, &y);
    in = inside(&r, x, y);
    if (c != active) {
        if (in) {
            active = c;
            wlr_pointer_constraint_v1_send_activated(c->wlr);
        }
    } else if (!in) {
        /* the region changed, or the window moved */
        if (nearest(&r, &x, &y))
            lw_cursor_place(x, y);
        else
            deactivate();
    }
    pixman_region32_fini(&r);
}

static void check_now(void *data)
{
    check_later = NULL;
    lw_constraints_check();
}

void lw_constraints_check_later(void)
{
    if (constraints && !check_later)
        check_later = wl_event_loop_add_idle(
            wl_display_get_event_loop(lw_display), check_now, NULL);
}

/*! Moves x, y towards to_x, to_y, a pixel at a time and along the edges it
  meets, without leaving r. wlr_region_confine() is not used, as in wlroots
  0.18 some regions keep it going around for ever. */
static void slide(pixman_region32_t *r, gdouble x, gdouble y, gdouble *to_x,
                  gdouble *to_y)
{
    const pixman_box32_t *e = pixman_region32_extents(r);
    /* further than across it is the same */
    gdouble dx = CLAMP(*to_x - x, e->x1 - e->x2, e->x2 - e->x1);
    gdouble dy = CLAMP(*to_y - y, e->y1 - e->y2, e->y2 - e->y1);
    gint i, n = ceil(MAX(fabs(dx), fabs(dy)));
    gboolean stop_x = FALSE, stop_y = FALSE, straight = TRUE;

    for (i = 0; i < n && !(stop_x && stop_y); ++i) {
        gdouble nx = x + dx / n, ny = y + dy / n;

        stop_x = stop_y = FALSE;
        if (!inside(r, nx, ny)) {
            straight = FALSE;
            if (inside(r, nx, y)) stop_y = TRUE;
            else {
                stop_x = TRUE;
                stop_y = !inside(r, x, ny);
            }
        }
        if (!stop_x) x = nx;
        if (!stop_y) y = ny;
    }
    /* all the way, without what the steps rounded */
    if (straight && inside(r, *to_x, *to_y)) return;
    /* to the edge itself, at the pixel it is in */
    *to_x = stop_x ? floor(x) : x;
    *to_y = stop_y ? floor(y) : y;
}

gboolean lw_constrain_motion(gdouble x, gdouble y, gdouble *to_x,
                             gdouble *to_y)
{
    pixman_region32_t r;

    if (!active) return TRUE;
    if (active->wlr->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) return FALSE;
    layout_region(active, &r);
    if (inside(&r, x, y))
        slide(&r, x, y, to_x, to_y);
    else
        nearest(&r, to_x, to_y);
    pixman_region32_fini(&r);
    return TRUE;
}

void lw_relative_motion(guint32 time, gdouble dx, gdouble dy, gdouble raw_dx,
                        gdouble raw_dy)
{
    if (lw_input_taken()) return;
    wlr_relative_pointer_manager_v1_send_relative_motion(relative, lw_seat,
        (guint64)time * 1000, dx, dy, raw_dx, raw_dy);
}

/* the clients' side */

static void constraint_commit(struct wl_listener *l, void *data)
{
    lw_constraints_check();
}

static void constraint_destroy(struct wl_listener *l, void *data)
{
    Constraint *c = wl_container_of(l, c, destroy);
    gdouble x, y;
    gboolean hint = c == active && cursor_hint(c, &x, &y);

    if (c == active) active = NULL;
    c->wlr->data = NULL;
    wl_list_remove(&c->commit.link);
    wl_list_remove(&c->destroy.link);
    g_free(c);
    if (hint) lw_cursor_place(x, y);
}

static void constraint_new(struct wl_listener *l, void *data)
{
    struct wlr_pointer_constraint_v1 *wlr = data;
    Constraint *c = g_new0(Constraint, 1);

    c->wlr = wlr;
    wlr->data = c;
    /* the region it is made with counts from the start; wlroots waits for
       the surface's next commit, as for one set later */
    if (pixman_region32_not_empty(&wlr->pending.region))
        pixman_region32_intersect(&wlr->region, &wlr->surface->input_region,
                                  &wlr->pending.region);
    /* after wlroots' own listener, which works out the region */
    c->commit.notify = constraint_commit;
    wl_signal_add(&wlr->surface->events.commit, &c->commit);
    c->destroy.notify = constraint_destroy;
    wl_signal_add(&wlr->events.destroy, &c->destroy);
    lw_constraints_check();
}

void lw_constraints_startup(void)
{
    relative = wlr_relative_pointer_manager_v1_create(lw_display);
    constraints = wlr_pointer_constraints_v1_create(lw_display);
    new_constraint.notify = constraint_new;
    wl_signal_add(&constraints->events.new_constraint, &new_constraint);
}

void lw_constraints_shutdown(void)
{
    /* the constraints went with the clients */
    if (check_later) wl_event_source_remove(check_later);
    check_later = NULL;
    wl_list_remove(&new_constraint.link);
    constraints = NULL;
}
