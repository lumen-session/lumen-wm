/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   network-panel.h for the Openbox window manager

   The rows of the network panel, its texts, and what NetworkManager's numbers
   mean: what needs neither a window nor a bus.
*/

#ifndef __network_panel_h
#define __network_panel_h

#include <glib.h>

#define NET_PANEL_W    300
#define NET_PANEL_PAD  10
#define NET_SHOWN      10       /* networks at once; the wheel shows the rest */
#define NET_LINKS_MAX  6
#define NET_ROWS_MAX   (NET_SHOWN + 2 * NET_LINKS_MAX + 6)

typedef enum {
    NET_ROW_WIFI,       /* the title and the switch */
    NET_ROW_NETWORK,    /* n is its place in the list */
    NET_ROW_NONE,       /* there are none */
    NET_ROW_RULE,
    NET_ROW_LINK,       /* an interface that is connected: n */
    NET_ROW_ADDRESS,    /* and its address */
    NET_ROW_OFFLINE,    /* there are none of those */
    NET_ROW_SETTINGS,
    NET_ROW_NAME,       /* a password is asked for: whose, */
    NET_ROW_ASK,
    NET_ROW_CODE,       /* what was typed, */
    NET_ROW_BUTTONS     /* and the answers */
} NetRowType;

typedef struct {
    NetRowType type;
    gint       n;
    gint       y, h;
} NetRow;

typedef struct {
    gboolean wifi;      /* there is a card to handle */
    gboolean powered;
    gboolean settings;  /* there is a program for them */
    gboolean asking;    /* only the password shows */
    guint    networks;
    guint    first;     /* the first one that shows */
    guint    links;
} NetView;

/* The rows from the top, no taller than max_h: then fewer networks show. first
   may be too large. rows has room for NET_ROWS_MAX. */
gint net_rows(NetRow *rows, const NetView *view, gint max_h, gint *height);

/* The row at y, or NULL */
const NetRow *net_row_at(const NetRow *rows, gint n, gint y);

/* What a network asks for */
typedef enum {
    NET_OPEN,
    NET_WEP,
    NET_PASSWORD,
    NET_SETUP           /* more than a password */
} NetSecurity;

/* From an access point's Flags, WpaFlags and RsnFlags */
NetSecurity net_security(guint flags, guint wpa, guint rsn);
/* From what a saved connection says, or NULL when it has no security */
NetSecurity net_saved_security(const gchar *key_mgmt);

/* How many waves the glyph has: 1 to 3 */
gint net_waves(guint strength);

/* The connected one first, then the saved ones, then by signal and name */
gint net_order(gboolean connected_a, gboolean saved_a, guint strength_a,
               const gchar *name_a, gboolean connected_b, gboolean saved_b,
               guint strength_b, const gchar *name_b);

/* Why it failed, for people, not translated yet: from the reason a device
   gives, or from an error of the bus. NULL when it isn't a failure. */
const gchar *net_reason_text(guint reason);
const gchar *net_error_text(const gchar *error, const gchar *message);
/* The password may have been wrong */
gboolean     net_reason_password(guint reason, NetSecurity security);
gboolean     net_error_password(const gchar *error, const gchar *message);

/* A key while a password is typed. FALSE when it changes nothing. */
gboolean net_key(GString *typed, gunichar c, gboolean backspace);
/* What was typed can be a password */
gboolean net_password_ready(const GString *typed, NetSecurity security);
/* Leave nothing of it in memory */
void     net_password_wipe(gchar *password, gsize len);

#endif
