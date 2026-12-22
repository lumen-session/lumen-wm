/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   compose.c for the Openbox window manager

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

#include "compose.h"
#include <xkbcommon/xkbcommon-compose.h>
#include <locale.h>
#include <string.h>

static struct xkb_compose_state *state;
static gboolean tried;
static gchar made[32];

static void start(void)
{
    struct xkb_context *c = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_compose_table *t = NULL;
    const gchar *locale = setlocale(LC_CTYPE, NULL);

    tried = TRUE;
    if (!c) return;
    if (locale && strcmp(locale, "C") && strcmp(locale, "POSIX"))
        t = xkb_compose_table_new_from_locale(c, locale,
                                              XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (!t) t = xkb_compose_table_new_from_locale(
        c, "en_US.UTF-8", XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (t) {
        state = xkb_compose_state_new(t, XKB_COMPOSE_STATE_NO_FLAGS);
        xkb_compose_table_unref(t);
    }
    xkb_context_unref(c);
}

const gchar *compose_feed(guint32 keysym)
{
    enum xkb_compose_status s;

    if (!tried) start();
    /* a modifier in the middle of a sequence is no part of it */
    if (!state || xkb_compose_state_feed(state, keysym) ==
        XKB_COMPOSE_FEED_IGNORED) return NULL;
    s = xkb_compose_state_get_status(state);
    if (s == XKB_COMPOSE_NOTHING) return NULL;
    made[0] = 0;
    if (s == XKB_COMPOSE_COMPOSED)
        xkb_compose_state_get_utf8(state, made, sizeof made);
    if (s != XKB_COMPOSE_COMPOSING) xkb_compose_state_reset(state);
    return made;
}

void compose_reset(void)
{
    if (state) xkb_compose_state_reset(state);
    memset(made, 0, sizeof made);
}
