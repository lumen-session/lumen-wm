/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   network-panel.c for the Openbox window manager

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

#include "network-panel.h"
#include <string.h>

#define N_(s) (s)       /* translated where it is drawn */

#define POWER_H   40
#define ROW_H     34
#define SMALL_H   26
#define RULE_H    11
#define NAME_H    30
#define CODE_H    48
#define BUTTONS_H 44

/* NetworkManager's, from nm-dbus-interface.h */
#define AP_PRIVACY   0x1
#define SEC_PSK      0x100
#define SEC_8021X    0x200
#define SEC_SAE      0x400
#define SEC_OWE      0x800
#define SEC_OWE_TM   0x1000
#define SEC_SUITE_B  0x2000

enum {
    REASON_NONE             = 0,
    REASON_CONFIG_FAILED    = 4,
    REASON_IP_UNAVAILABLE   = 5,
    REASON_IP_EXPIRED       = 6,
    REASON_NO_SECRETS       = 7,
    REASON_SUPP_DISCONNECT  = 8,
    REASON_SUPP_CONFIG      = 9,
    REASON_SUPP_FAILED      = 10,
    REASON_SUPP_TIMEOUT     = 11,
    REASON_DHCP_START       = 15,
    REASON_DHCP_ERROR       = 16,
    REASON_DHCP_FAILED      = 17,
    REASON_FIRMWARE         = 35,
    REASON_REMOVED          = 36,
    REASON_SLEEPING         = 37,
    REASON_USER             = 39,
    REASON_CARRIER          = 40,
    REASON_SSID_NOT_FOUND   = 53,
    REASON_NEW_ACTIVATION   = 60,
    REASON_IP_DUPLICATE     = 64
};

static void add(NetRow *rows, gint *n, gint *y, NetRowType type, gint nth,
                gint h)
{
    NetRow *r = &rows[(*n)++];

    r->type = type;
    r->n = nth;
    r->y = *y;
    r->h = h;
    *y += h;
}

gint net_rows(NetRow *rows, const NetView *v, gint max_h, gint *height)
{
    const gint links = MIN(v->links, NET_LINKS_MAX);
    gint n = 0, y = NET_PANEL_PAD, i;

    if (v->asking) {
        add(rows, &n, &y, NET_ROW_NAME, 0, NAME_H);
        add(rows, &n, &y, NET_ROW_ASK, 0, SMALL_H);
        add(rows, &n, &y, NET_ROW_CODE, 0, CODE_H);
        add(rows, &n, &y, NET_ROW_BUTTONS, 0, BUTTONS_H);
        *height = y + NET_PANEL_PAD;
        return n;
    }

    if (v->wifi) {
        add(rows, &n, &y, NET_ROW_WIFI, 0, POWER_H);
        if (v->powered) {
            const gint rest = 2 * NET_PANEL_PAD + POWER_H +
                (links ? RULE_H + links * (ROW_H + SMALL_H) : 0) +
                (v->settings ? RULE_H + ROW_H : 0);
            const guint room = CLAMP((max_h - rest) / ROW_H, 1, NET_SHOWN);
            const guint shown = MIN(room, v->networks);
            const guint first = MIN(v->first, v->networks - shown);

            for (i = 0; i < (gint)shown; ++i)
                add(rows, &n, &y, NET_ROW_NETWORK, first + i, ROW_H);
            if (!shown) add(rows, &n, &y, NET_ROW_NONE, 0, ROW_H);
        }
        if (links) add(rows, &n, &y, NET_ROW_RULE, 0, RULE_H);
    }
    for (i = 0; i < links; ++i) {
        add(rows, &n, &y, NET_ROW_LINK, i, ROW_H);
        add(rows, &n, &y, NET_ROW_ADDRESS, i, SMALL_H);
    }
    if (!links && !v->wifi) add(rows, &n, &y, NET_ROW_OFFLINE, 0, ROW_H);
    if (v->settings) {
        add(rows, &n, &y, NET_ROW_RULE, 1, RULE_H);
        add(rows, &n, &y, NET_ROW_SETTINGS, 0, ROW_H);
    }
    *height = y + NET_PANEL_PAD;
    return n;
}

const NetRow *net_row_at(const NetRow *rows, gint n, gint y)
{
    gint i;

    for (i = 0; i < n; ++i)
        if (y >= rows[i].y && y < rows[i].y + rows[i].h) return &rows[i];
    return NULL;
}

NetSecurity net_security(guint flags, guint wpa, guint rsn)
{
    const guint all = wpa | rsn;

    if (all & (SEC_PSK | SEC_SAE)) return NET_PASSWORD;
    if (all & (SEC_8021X | SEC_SUITE_B)) return NET_SETUP;
    if (all & (SEC_OWE | SEC_OWE_TM)) return NET_OPEN;
    if (all) return NET_SETUP;      /* something newer than this */
    return flags & AP_PRIVACY ? NET_WEP : NET_OPEN;
}

NetSecurity net_saved_security(const gchar *key_mgmt)
{
    if (!key_mgmt || !strcmp(key_mgmt, "owe")) return NET_OPEN;
    if (!strcmp(key_mgmt, "none")) return NET_WEP;
    if (!strcmp(key_mgmt, "wpa-psk") || !strcmp(key_mgmt, "sae"))
        return NET_PASSWORD;
    return NET_SETUP;
}

gint net_waves(guint strength)
{
    return strength >= 67 ? 3 : strength >= 34 ? 2 : 1;
}

gint net_order(gboolean connected_a, gboolean saved_a, guint strength_a,
               const gchar *name_a, gboolean connected_b, gboolean saved_b,
               guint strength_b, const gchar *name_b)
{
    if (!connected_a != !connected_b) return connected_a ? -1 : 1;
    if (!saved_a != !saved_b) return saved_a ? -1 : 1;
    if (strength_a != strength_b) return strength_a > strength_b ? -1 : 1;
    return g_utf8_collate(name_a, name_b);
}

const gchar *net_reason_text(guint reason)
{
    switch (reason) {
    case REASON_NONE:
    case REASON_REMOVED:
    case REASON_SLEEPING:
    case REASON_USER:
    case REASON_NEW_ACTIVATION:
        return NULL;
    case REASON_NO_SECRETS:
        /* it says so too when the network goes in the middle of it */
        return N_("Wrong password, or a weak signal");
    case REASON_SUPP_DISCONNECT:
    case REASON_SUPP_CONFIG:
    case REASON_SUPP_FAILED:
        return N_("It did not let this computer in");
    case REASON_SUPP_TIMEOUT:
        return N_("It did not answer");
    case REASON_IP_UNAVAILABLE:
    case REASON_IP_EXPIRED:
    case REASON_DHCP_START:
    case REASON_DHCP_ERROR:
    case REASON_DHCP_FAILED:
    case REASON_IP_DUPLICATE:
        return N_("It gave no address");
    case REASON_FIRMWARE:
        return N_("The card needs its firmware");
    case REASON_SSID_NOT_FOUND:
    case REASON_CARRIER:
        return N_("It is out of reach");
    default:
        return N_("It did not work");
    }
}

const gchar *net_error_text(const gchar *error, const gchar *message)
{
    const gchar *name = error ? strrchr(error, '.') : NULL;

    name = name ? name + 1 : "";
    if (!strcmp(name, "PermissionDenied") || !strcmp(name, "NotAuthorized") ||
        !strcmp(name, "AccessDenied"))
        return N_("Not allowed to change the network");
    if (net_error_password(error, message))
        return N_("That can't be its password");
    if (strstr(name, "InvalidProperty") || strstr(name, "MissingProperty") ||
        strstr(name, "InvalidSetting"))
        return N_("It needs the network settings");
    if (!strcmp(name, "UnknownConnection") || !strcmp(name, "UnknownDevice") ||
        !strcmp(name, "ConnectionNotAvailable") ||
        !strcmp(name, "SpecificObjectNotFound"))
        return N_("It is out of reach");
    if (!strcmp(name, "Blocked"))   /* not the bus's: network.c says so */
        return N_("Blocked: airplane mode or a switch");
    return N_("It did not work");
}

gboolean net_error_password(const gchar *error, const gchar *message)
{
    return error && message && g_str_has_suffix(error, ".InvalidProperty") &&
        (strstr(message, ".psk") || strstr(message, ".wep-key"));
}

gboolean net_reason_password(guint reason, NetSecurity security)
{
    if (security == NET_WEP)
        /* nothing else tells that a WEP key is wrong */
        return net_reason_text(reason) != NULL &&
            reason != REASON_SSID_NOT_FOUND && reason != REASON_FIRMWARE;
    return security == NET_PASSWORD && reason == REASON_NO_SECRETS;
}

gboolean net_key(GString *typed, gunichar c, gboolean backspace)
{
    gchar buf[6];
    gint n;

    if (backspace) {
        if (!typed->len) return FALSE;
        g_string_truncate(typed, g_utf8_find_prev_char(
            typed->str, typed->str + typed->len) - typed->str);
        return TRUE;
    }
    if (!g_unichar_isprint(c)) return FALSE;
    n = g_unichar_to_utf8(c, buf);
    if (typed->len + n > 64) return FALSE;
    g_string_append_len(typed, buf, n);
    return TRUE;
}

static gboolean hex(const gchar *s)
{
    while (g_ascii_isxdigit(*s)) ++s;
    return !*s;
}

gboolean net_password_ready(const GString *typed, NetSecurity security)
{
    const gsize n = typed->len;

    if (security == NET_WEP)
        return n == 5 || n == 13 || ((n == 10 || n == 26) && hex(typed->str));
    return (n >= 8 && n < 64) || (n == 64 && hex(typed->str));
}

void net_password_wipe(gchar *password, gsize len)
{
    volatile gchar *p = password;

    while (len--) *p++ = 0;
}
