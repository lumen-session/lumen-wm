/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   weather-details.h for the Openbox window manager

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

#ifndef __weather_details_h
#define __weather_details_h

#include <glib.h>

/* What the weather's command prints after an empty line, for its card. The
   texts are the command's own. */

#define WEATHER_FACTS 6
#define WEATHER_HOURS 6
#define WEATHER_DAYS  7

typedef struct { gchar *name, *value; } WeatherFact;
typedef struct { gchar *name, *temp, *glyph; } WeatherHour;
typedef struct { gchar *name, *glyph, *low, *high, *rain; } WeatherDay;

typedef struct {
    WeatherFact facts[WEATHER_FACTS];
    WeatherHour hours[WEATHER_HOURS];
    WeatherDay  days[WEATHER_DAYS];
    guint       n_facts, n_hours, n_days;
    gchar      *foot;   /* or NULL */
} WeatherDetails;

/* NULL when it printed none */
WeatherDetails *weather_details(const gchar *printed);
void weather_details_free(WeatherDetails *w);

#endif
