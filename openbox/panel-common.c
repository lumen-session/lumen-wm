/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   panel-common.c for the Openbox window manager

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

#include "panel-common.h"
#include <string.h>

gchar *panel_label(const gchar *name, const gchar *none)
{
    gchar *valid = g_utf8_make_valid(name ? name : "", -1);
    GString *s = g_string_new(NULL);
    gboolean space = FALSE;
    const gchar *p;
    glong chars = 0;

    for (p = valid; *p; p = g_utf8_next_char(p)) {
        const gunichar c = g_utf8_get_char(p);
        /* before the controls: a tab or a new line is one of them too */
        if (g_unichar_isspace(c)) { space = TRUE; continue; }
        /* those that show nothing, or turn the text over */
        if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT ||
            g_unichar_type(c) == G_UNICODE_LINE_SEPARATOR ||
            g_unichar_type(c) == G_UNICODE_PARAGRAPH_SEPARATOR) continue;
        if (space && s->len) { g_string_append_c(s, ' '); ++chars; }
        space = FALSE;
        g_string_append_unichar(s, c);
        if (++chars > PANEL_NAME_MAX) break;
    }
    g_free(valid);
    if (chars > PANEL_NAME_MAX) {
        g_string_truncate(s, g_utf8_offset_to_pointer(s->str, PANEL_NAME_MAX - 1) -
                          s->str);
        g_string_append(s, "\xe2\x80\xa6");
    }
    if (!s->len) g_string_append(s, none);
    return g_string_free(s, FALSE);
}

gint panel_spots(PanelSpot *spots, gint old_n, PanelSpot *now, gint n)
{
    const gint64 time = g_get_monotonic_time();
    gint i, j;

    for (i = 0; i < n; ++i) {
        now[i].since = old_n ? time : 0;    /* nothing was there before */
        for (j = 0; j < old_n; ++j)
            if (spots[j].type == now[i].type && spots[j].y == now[i].y &&
                !g_strcmp0(spots[j].name, now[i].name))
                now[i].since = spots[j].since;
    }
    panel_spots_clear(spots, old_n);
    memcpy(spots, now, n * sizeof *now);
    return n;
}

void panel_spots_clear(PanelSpot *spots, gint n)
{
    gint i;

    for (i = 0; i < n; ++i) g_free(spots[i].name);
}

gboolean panel_settled(const PanelSpot *spot)
{
    return g_get_monotonic_time() - spot->since >= PANEL_ANSWER_US;
}
