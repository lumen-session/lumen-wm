/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   bluetooth-panel.c for the Openbox window manager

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

#include "bluetooth-panel.h"
#include <string.h>

#define N_(s) (s)       /* translated where it is drawn */

#define POWER_H   40
#define ROW_H     34
#define RULE_H    11
#define NAME_H    30
#define ASK_H     26
#define CODE_H    48
#define BUTTONS_H 44

static void add(BtRow *rows, gint *n, gint *y, BtRowType type, gint nth,
                gint h)
{
    BtRow *r = &rows[(*n)++];

    r->type = type;
    r->n = nth;
    r->y = *y;
    r->h = h;
    *y += h;
}

gint bt_rows(BtRow *rows, const BtView *view, gint max_h, gint *height)
{
    gint n = 0, y = BT_PANEL_PAD, i, room;

    if (view->asking) {
        add(rows, &n, &y, BT_ROW_NAME, 0, NAME_H);
        add(rows, &n, &y, BT_ROW_ASK, 0, ASK_H);
        if (view->code) add(rows, &n, &y, BT_ROW_CODE, 0, CODE_H);
        if (view->buttons) add(rows, &n, &y, BT_ROW_BUTTONS, 0, BUTTONS_H);
        *height = y + BT_PANEL_PAD;
        return n;
    }

    add(rows, &n, &y, BT_ROW_POWER, 0, POWER_H);
    if (view->powered) {
        room = max_h - 2 * BT_PANEL_PAD - POWER_H - RULE_H - ROW_H -
            (view->settings ? ROW_H : 0);
        room = CLAMP(room / ROW_H, 1, BT_ROWS_MAX - 5);
        for (i = 0; i < room && i < (gint)MIN(view->devices, G_MAXINT); ++i)
            add(rows, &n, &y, BT_ROW_DEVICE, i, ROW_H);
        if (!view->devices) add(rows, &n, &y, BT_ROW_NONE, 0, ROW_H);
    }
    if (view->powered || view->settings)
        add(rows, &n, &y, BT_ROW_RULE, 0, RULE_H);
    if (view->powered) add(rows, &n, &y, BT_ROW_SEARCH, 0, ROW_H);
    if (view->settings) add(rows, &n, &y, BT_ROW_SETTINGS, 0, ROW_H);
    *height = y + BT_PANEL_PAD;
    return n;
}

const BtRow *bt_row_at(const BtRow *rows, gint n, gint y)
{
    gint i;

    for (i = 0; i < n; ++i)
        if (y >= rows[i].y && y < rows[i].y + rows[i].h) return &rows[i];
    return NULL;
}

gchar *bt_label(const gchar *name, const gchar *address)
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
        if (++chars > BT_NAME_MAX) break;
    }
    g_free(valid);
    if (chars > BT_NAME_MAX) {
        g_string_truncate(s, g_utf8_offset_to_pointer(s->str, BT_NAME_MAX - 1) -
                          s->str);
        g_string_append(s, "\xe2\x80\xa6");
    }
    if (!s->len) g_string_append(s, address);
    return g_string_free(s, FALSE);
}

gint bt_order(gboolean paired_a, const gchar *name_a,
              gboolean paired_b, const gchar *name_b)
{
    gchar *a, *b;
    gint r;

    if (!paired_a != !paired_b) return paired_a ? -1 : 1;
    a = g_utf8_casefold(name_a, -1);
    b = g_utf8_casefold(name_b, -1);
    r = g_utf8_collate(a, b);
    g_free(a);
    g_free(b);
    return r;
}

const gchar *bt_error_text(const gchar *error, const gchar *message)
{
    static const struct { const gchar *in, *text; } known[] = {
        /* what BlueZ says inside the message; sooner than the error's name,
           which is Failed for most of them */
        { "key-missing",         N_("Forget it and pair it again") },
        { "profile-unavailable", N_("There is nothing to connect it to") },
        { "page-timeout",        N_("It is off or too far away") },
        { "Host is down",        N_("It is off or too far away") },
        { "connection-timeout",  N_("It is off or too far away") },
        { "by-local",            N_("It is off or too far away") },
        { "refused",             N_("The device refused") },
        { "by-remote",           N_("The device refused") },
        { "terminated-by-peer",  N_("The device refused") },
        { "rfkill",              N_("Blocked: airplane mode or a switch") },
        { "busy",                N_("Busy: try again") }
    }, named[] = {
        { "AuthenticationFailed",    N_("The code was not right") },
        { "AuthenticationRejected",  N_("The device refused") },
        { "AuthenticationTimeout",   N_("The device did not answer") },
        { "ConnectionAttemptFailed", N_("It is off or too far away") },
        { "NotReady",                N_("Bluetooth is off") },
        { "InProgress",              N_("Busy: try again") }
    };
    const gchar *name = error ? strrchr(error, '.') : NULL;
    guint i;

    name = name ? name + 1 : "";
    if (!strcmp(name, "AlreadyConnected") || !strcmp(name, "AlreadyExists") ||
        !strcmp(name, "AuthenticationCanceled")) return NULL;
    for (i = 0; message && i < G_N_ELEMENTS(known); ++i)
        if (strstr(message, known[i].in)) return known[i].text;
    for (i = 0; i < G_N_ELEMENTS(named); ++i)
        if (!strcmp(name, named[i].in)) return named[i].text;
    return N_("It did not work");
}

gboolean bt_code_key(GString *typed, gboolean numeric, gunichar c,
                     gboolean backspace)
{
    if (backspace) {
        if (!typed->len) return FALSE;
        g_string_truncate(typed, typed->len - 1);
        return TRUE;
    }
    if (c > 127 || typed->len >= (numeric ? 6 : 16) ||
        !(numeric ? g_ascii_isdigit(c) : g_ascii_isalnum(c))) return FALSE;
    g_string_append_c(typed, c);
    return TRUE;
}

gboolean bt_code_ready(const GString *typed, gboolean numeric)
{
    return typed->len > 0;
}
