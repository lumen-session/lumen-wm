/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   mpris.h for the Openbox window manager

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

#ifndef __mpris_h
#define __mpris_h

#include <glib.h>

/* The player that the media island shows, over the session bus (MPRIS), while
   its card is open. Nothing here waits: what is known is told by changed(). */

typedef struct {
    gchar *id;                      /* its object path */
    gchar *title, *artist;          /* "" when it has none */
} MprisTrack;

typedef struct {
    gchar     *title, *artist, *album;
    gint64     length;              /* in microseconds, or 0 */
    gboolean   playing, shuffle;
    GPtrArray *next;                /* MprisTrack, after the one that plays;
                                       empty when the player has no list */
} MprisNow;

/* The player whose title is this one. Again with another title, it is looked
   for anew. */
void mpris_open(const gchar *title, void (*changed)(void));
void mpris_close(void);

/* NULL until one was found */
const MprisNow *mpris_now(void);
/* How far it is, in microseconds, or -1 */
gint64 mpris_position(void);
void mpris_play(guint next);

#endif
