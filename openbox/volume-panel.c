/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   volume-panel.c for the Openbox window manager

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

#include "volume-panel.h"

#define TITLE_H   26
#define SLIDER_H  36
#define DEVICE_H  30
#define RULE_H    13
#define KIND_MAX  20      /* devices listed of each kind, however tall it may be */

/* The copy grows from its place when the volume goes up. When it goes down it
   falls into it from as large: shrinking inside the glyph would hardly show. */
#define ZOOM_LARGE 2.0
#define ZOOM_SMALL 0.6

gint volume_step(gint now, gint by)
{
    if (by > 0) return MAX(now, MIN(100, now + by));
    return MAX(0, now + by);
}

gboolean volume_zoom(gint64 elapsed, gint dir, gdouble *scale, gdouble *alpha)
{
    gdouble t, e;

    if (elapsed < 0 || elapsed >= VOLUME_ZOOM_US) return FALSE;
    t = (gdouble)elapsed / VOLUME_ZOOM_US;
    e = 1 - (1 - t) * (1 - t);     /* fast at first */
    *scale = dir > 0 ? 1 + (ZOOM_LARGE - 1) * e :
        ZOOM_LARGE + (ZOOM_SMALL - ZOOM_LARGE) * e;
    *alpha = 1 - t;
    return TRUE;
}

static void add(VolumeRow *rows, gint *n, gint *y, VolumeRowType type,
                gint kind, gint nth, gint h)
{
    VolumeRow *r = &rows[(*n)++];

    r->type = type;
    r->kind = kind;
    r->n = nth;
    r->y = *y;
    r->h = h;
    *y += h;
}

gint volume_rows(VolumeRow *rows, const guint count[2], const gint chosen[2],
                 gboolean settings, gint max_h, gint *height)
{
    gint n = 0, y = VOLUME_PANEL_PAD, k, i, room, show[2];

    /* the devices share what the rest leaves; one asks for less, the other
       gets it */
    room = max_h - 2 * VOLUME_PANEL_PAD - 2 * (TITLE_H + SLIDER_H) - RULE_H -
        (settings ? RULE_H + DEVICE_H : 0);
    room = MAX(2, room / DEVICE_H);
    show[0] = MIN((gint)MIN(count[0], KIND_MAX),
                  MAX(room - room / 2, room - (gint)MIN(count[1], KIND_MAX)));
    show[1] = MIN((gint)MIN(count[1], KIND_MAX), room - show[0]);

    for (k = 0; k < 2; ++k) {
        if (k) add(rows, &n, &y, VOLUME_ROW_RULE, k - 1, 0, RULE_H);
        add(rows, &n, &y, VOLUME_ROW_TITLE, k, 0, TITLE_H);
        if (!count[k]) {
            add(rows, &n, &y, VOLUME_ROW_NONE, k, 0, DEVICE_H);
            continue;
        }
        add(rows, &n, &y, VOLUME_ROW_SLIDER, k, 0, SLIDER_H);
        for (i = 0; i < show[k]; ++i)
            /* the last one shown makes room for the default one */
            add(rows, &n, &y, VOLUME_ROW_DEVICE, k,
                i == show[k] - 1 && chosen[k] > i ? chosen[k] : i, DEVICE_H);
    }
    if (settings) {
        add(rows, &n, &y, VOLUME_ROW_RULE, 1, 0, RULE_H);
        add(rows, &n, &y, VOLUME_ROW_SETTINGS, 1, 0, DEVICE_H);
    }
    *height = y + VOLUME_PANEL_PAD;
    return n;
}

const VolumeRow *volume_row_at(const VolumeRow *rows, gint n, gint y)
{
    gint i;

    for (i = 0; i < n; ++i)
        if (y >= rows[i].y && y < rows[i].y + rows[i].h) return &rows[i];
    return NULL;
}

gint volume_slider_value(gint x)
{
    return CLAMP((x - VOLUME_SLIDER_X) * 100 / VOLUME_SLIDER_W, 0, 100);
}
