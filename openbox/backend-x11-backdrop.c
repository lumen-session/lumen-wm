/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-x11-backdrop.c for the Lumen window manager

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

/* The effects of a popup on X11. A compositor blurs and casts shadows by
   whole windows, and a popup's has room around it, so an empty window with
   the outline of its body goes with it, right below: the glass is what the
   compositor blurs behind that one, and the shadow is that one's. */

#include "backend-x11-int.h"
#include "openbox.h"
#include "obt/display.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <math.h>

typedef struct {
    Window popup;
    Window window;
    gint x, y;              /*!< the popup's place on screen */
    Rect body;              /*!< relative to the popup */
    gint radius;
    gboolean shown;
} Backdrop;

/* every backdrop, by its popup */
static GHashTable *backdrops;
/* who owns the compositor's selection: its end is the compositor's */
static Window compositor;

static Backdrop *find(Window popup)
{
    return backdrops ? g_hash_table_lookup(backdrops, &popup) : NULL;
}

Window x11_backdrop_of(Window popup)
{
    Backdrop *b = find(popup);
    return b ? b->window : None;
}

/* Whether a compositor runs, and hear when it goes. Asked once for each: the
   answer takes a round trip, and one while a popup grows would show it at its
   new size with its old picture. */
static gboolean composited(void)
{
    XWindowAttributes a;
    Window owner;

    if (compositor) return TRUE;
    if (!(owner = x11_compositor())) return FALSE;
    obt_display_ignore_errors(TRUE);
    /* it may be a window that something else here listens to */
    if (XGetWindowAttributes(obt_display, owner, &a))
        XSelectInput(obt_display, owner,
                     a.your_event_mask | StructureNotifyMask);
    obt_display_ignore_errors(FALSE);
    if (obt_display_error_occured) return FALSE;
    compositor = owner;
    return TRUE;
}

/* Cut it to its round corners, whatever radius the compositor gives them */
static void set_outline(const Backdrop *b)
{
    const gint w = b->body.width, h = b->body.height;
    const gint r = CLAMP(b->radius, 0, MIN(w, h) / 2);
    XRectangle *rows = g_new(XRectangle, 2 * r + 1);
    gint i;

    for (i = 0; i < r; ++i) {
        const gdouble dy = r - i - 0.5;
        const gint inset = r - (gint)floor(sqrt((gdouble)r * r - dy * dy) +
                                           0.5);
        XRectangle *top = &rows[i], *bottom = &rows[2 * r - i];

        top->x = bottom->x = inset;
        top->width = bottom->width = w - 2 * inset;
        top->height = bottom->height = 1;
        top->y = i;
        bottom->y = h - 1 - i;
    }
    rows[r].x = 0;
    rows[r].y = r;
    rows[r].width = w;
    rows[r].height = h - 2 * r;
    XShapeCombineRectangles(obt_display, b->window, ShapeBounding, 0, 0, rows,
                            2 * r + 1, ShapeSet, Unsorted);
    g_free(rows);
}

static void backdrop_free(gpointer data)
{
    Backdrop *b = data;

    x11_canvas_free((ObCanvasId)b->window);
    g_slice_free(Backdrop, b);
}

static Backdrop *backdrop_new(Window popup)
{
    /* the class the islands' have, which compositors are told to blur; the
       name tells a popup's from those */
    XClassHint hint = { (char*)"lumen-popup", (char*)"lumen-backdrop" };
    const Rect none = { 0, 0, 0, 0 };
    Window order[2] = { popup };
    XWindowAttributes a;
    ObCanvasId c;
    Backdrop *b;

    if (!XGetWindowAttributes(obt_display, popup, &a)) return NULL;
    c = x11_canvas_new(OB_CANVAS_BACKDROP, OB_SURFACE_NONE, OB_CANVAS_ALPHA);
    if (!x11_canvas_has_alpha(c)) {
        x11_canvas_free(c);
        return NULL;
    }
    b = g_slice_new0(Backdrop);
    b->popup = popup;
    b->window = order[1] = (Window)c;
    b->x = a.x;
    b->y = a.y;
    b->shown = a.map_state != IsUnmapped;
    XSetClassHint(obt_display, b->window, &hint);
    /* the popup leaves its shadow to this one */
    XDeleteProperty(obt_display, b->window,
                    XInternAtom(obt_display, "_COMPTON_SHADOW", False));
    x11_canvas_fill(c, 0);
    x11_canvas_set_input(c, &none, 0);
    XRestackWindows(obt_display, order, 2);

    if (!backdrops)
        backdrops = g_hash_table_new_full(g_int_hash, g_int_equal, NULL,
                                          backdrop_free);
    g_hash_table_insert(backdrops, &b->popup, b);
    return b;
}

void x11_backdrop_free(Window popup)
{
    if (backdrops) g_hash_table_remove(backdrops, &popup);
}

gboolean x11_canvas_set_effects(ObCanvasId c, const Rect *body, gint radius)
{
    const Window popup = (Window)c;
    Backdrop *b = find(popup);
    gboolean fresh = !b;

    /* without a compositor, or in a popup made before it, nothing shows
       through */
    if (!body || !x11_canvas_has_alpha(c) || !composited() ||
        (!b && !(b = backdrop_new(popup))))
    {
        x11_backdrop_free(popup);
        return FALSE;
    }
    if (fresh || !RECT_EQUAL(b->body, *body) || b->radius != radius) {
        b->body = *body;
        b->radius = radius;
        XMoveResizeWindow(obt_display, b->window, b->x + body->x,
                          b->y + body->y, body->width, body->height);
        set_outline(b);
        if (fresh && b->shown) XMapWindow(obt_display, b->window);
    }
    return TRUE;
}

void x11_backdrop_move(Window popup, gint x, gint y)
{
    Backdrop *b = find(popup);

    if (!b || (b->x == x && b->y == y)) return;
    b->x = x;
    b->y = y;
    XMoveWindow(obt_display, b->window, x + b->body.x, y + b->body.y);
}

void x11_backdrop_show(Window popup, gboolean show)
{
    Backdrop *b = find(popup);

    if (!b || b->shown == show) return;
    b->shown = show;
    if (show) XMapWindow(obt_display, b->window);
    else XUnmapWindow(obt_display, b->window);
}

void x11_backdrop_destroyed(Window w)
{
    if (!w || w != compositor) return;
    /* nobody blurs them now, and they would show as black boxes */
    compositor = None;
    if (backdrops) g_hash_table_remove_all(backdrops);
}
