/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   bluetooth-panel.h for the Openbox window manager

   The rows of the Bluetooth panel and its texts: what needs neither a window
   nor a bus.
*/

#ifndef __bluetooth_panel_h
#define __bluetooth_panel_h

#include <glib.h>

#define BT_PANEL_W    300
#define BT_PANEL_PAD  10
#define BT_ROWS_MAX   64
#define BT_NAME_MAX   48        /* characters of a device's name */

typedef enum {
    BT_ROW_POWER,       /* the title and the switch */
    BT_ROW_DEVICE,      /* n is its place in the list */
    BT_ROW_NONE,        /* there are none */
    BT_ROW_RULE,
    BT_ROW_SEARCH,
    BT_ROW_SETTINGS,
    BT_ROW_NAME,        /* a code is asked for: whose, what for, */
    BT_ROW_ASK,
    BT_ROW_CODE,        /* the code, */
    BT_ROW_BUTTONS      /* and the answers */
} BtRowType;

typedef struct {
    BtRowType type;
    gint      n;
    gint      y, h;
} BtRow;

typedef struct {
    gboolean powered;
    gboolean settings;  /* there is a program for them */
    gboolean asking;    /* a device waits for an answer: only that shows */
    gboolean code;      /* with a code to show or to type */
    gboolean buttons;
    guint    devices;
} BtView;

/* The rows from the top, no taller than max_h: then the last devices are left
   out. rows has room for BT_ROWS_MAX. */
gint bt_rows(BtRow *rows, const BtView *view, gint max_h, gint *height);

/* The row at y, or NULL */
const BtRow *bt_row_at(const BtRow *rows, gint n, gint y);

/* A device's name as it can be shown, whatever it says: one line of plain
   text, not too long; without one, the address */
gchar *bt_label(const gchar *name, const gchar *address);

/* The order they show in: the paired ones first, then by name. It doesn't
   change as they connect, so that no row moves from under the pointer. */
gint bt_order(gboolean paired_a, const gchar *name_a,
              gboolean paired_b, const gchar *name_b);

/* Why it failed, for people, from what BlueZ says (not translated yet). NULL
   when it isn't a failure: it was done already, or taken back. */
const gchar *bt_error_text(const gchar *error, const gchar *message);

/* A key while a code is typed: digits (6 of them) when numeric, otherwise
   letters too (16). FALSE when it changes nothing. */
gboolean bt_code_key(GString *typed, gboolean numeric, gunichar c,
                     gboolean backspace);

/* What was typed can be sent */
gboolean bt_code_ready(const GString *typed, gboolean numeric);

#endif
