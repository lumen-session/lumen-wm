/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   panel-common.h for the Openbox window manager

   What the panels of the shelf whose rows come and go have in common.
*/

#ifndef __panel_common_h
#define __panel_common_h

#include <glib.h>

#define PANEL_NAME_MAX   48         /* characters of a name */
#define PANEL_ANSWER_US  600000     /* a click sooner than this is for what was
                                       there before */

/* A name from outside as it can be shown, whatever it says: one line of plain
   text, not too long; none when nothing is left of it */
gchar *panel_label(const gchar *name, const gchar *none);

/* What a click at a place is for, and since when it is there. The places count
   from the panel's bottom, which is what stays where it was. */
typedef struct {
    gint    type, y;
    gchar  *name;       /* NULL when the type says it all */
    gint64  since;
} PanelSpot;

/* Take now[n] for spots[old_n], which has room for it, with since set. The
   names change hands. */
gint     panel_spots(PanelSpot *spots, gint old_n, PanelSpot *now, gint n);
void     panel_spots_clear(PanelSpot *spots, gint n);
gboolean panel_settled(const PanelSpot *spot);

#endif
