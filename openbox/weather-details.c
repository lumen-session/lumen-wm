/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   weather-details.c for the Openbox window manager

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

#include "weather-details.h"
#include <string.h>

/* The fields of a line after its first, or NULL when they are not so many.
   Free them with g_free(), and the array too. */
static gchar **fields(const gchar *line, const gchar *kind, guint n)
{
    gchar **v = g_strsplit(line, "|", 0);
    gchar **r = NULL;
    guint i;

    if (g_strv_length(v) == n + 1 && !strcmp(g_strstrip(v[0]), kind)) {
        r = g_new0(gchar*, n + 1);
        for (i = 0; i < n; ++i) r[i] = g_strdup(g_strstrip(v[i + 1]));
    }
    g_strfreev(v);
    return r;
}

static void add(WeatherDetails *w, const gchar *line)
{
    gchar **v;

    if (w->n_facts < WEATHER_FACTS && (v = fields(line, "fact", 2))) {
        const WeatherFact f = { v[0], v[1] };
        w->facts[w->n_facts++] = f;
    } else if (w->n_hours < WEATHER_HOURS && (v = fields(line, "hour", 3))) {
        const WeatherHour h = { v[0], v[1], v[2] };
        w->hours[w->n_hours++] = h;
    } else if (w->n_days < WEATHER_DAYS && (v = fields(line, "day", 5))) {
        const WeatherDay d = { v[0], v[1], v[2], v[3], v[4] };
        w->days[w->n_days++] = d;
    } else if (!w->foot && (v = fields(line, "foot", 1)))
        w->foot = v[0];
    else return;
    g_free(v);
}

WeatherDetails *weather_details(const gchar *printed)
{
    WeatherDetails *w;
    gchar **lines;
    gboolean after = FALSE;
    guint i;

    if (!printed) return NULL;
    w = g_new0(WeatherDetails, 1);
    lines = g_strsplit(printed, "\n", 0);
    for (i = 0; lines[i]; ++i) {
        if (after) add(w, lines[i]);
        else after = !*g_strstrip(lines[i]);
    }
    g_strfreev(lines);
    if (w->n_facts || w->n_hours || w->n_days || w->foot) return w;
    weather_details_free(w);
    return NULL;
}

void weather_details_free(WeatherDetails *w)
{
    guint i;

    if (!w) return;
    for (i = 0; i < w->n_facts; ++i) {
        g_free(w->facts[i].name); g_free(w->facts[i].value);
    }
    for (i = 0; i < w->n_hours; ++i) {
        g_free(w->hours[i].name); g_free(w->hours[i].temp);
        g_free(w->hours[i].glyph);
    }
    for (i = 0; i < w->n_days; ++i) {
        g_free(w->days[i].name); g_free(w->days[i].glyph);
        g_free(w->days[i].low); g_free(w->days[i].high);
        g_free(w->days[i].rain);
    }
    g_free(w->foot);
    g_free(w);
}
