/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   snap.h for the Openbox window manager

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

#ifndef __snap_h
#define __snap_h

#include "geom.h"

#include <glib.h>

struct _ObClient;

/*! A drag begins with the pointer at x, y. */
void snap_drag_start(gint x, gint y);

/*! The snap layouts, offered while a window is dragged with the pointer: the
  pointer is now at x, y. Shows the bar near the top of a monitor, lights up
  the zone under the pointer and shows where the window would go, or hides. At
  a side of a monitor it shows the half or the quarter the window would take;
  where another monitor is beside it, once the pointer has stayed a moment. */
void snap_drag_motion(struct _ObClient *c, gint x, gint y);

/*! The zone under the pointer, if there is one: the frame the window is to
  take, or that it is the whole screen. Hides everything either way. */
gboolean snap_drag_take(Rect *frame, gboolean *whole);

/*! Hide everything, when the drag ends. */
void snap_drag_end(void);

/*! Whether the edge the pointer is at is taken: the bar shows, or where a side
  would put the window, or it is about to. */
gboolean snap_drag_has_edge(void);

#endif
