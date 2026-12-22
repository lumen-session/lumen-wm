/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   bluetooth.h for the Openbox window manager

   The Bluetooth adapter and its devices, from BlueZ on the system bus,
   followed as they change. Nothing here waits for the bus.
*/

#ifndef __bluetooth_h
#define __bluetooth_h

#include <glib.h>

typedef enum {
    OB_BT_IDLE,
    OB_BT_CONNECTING,
    OB_BT_DISCONNECTING,
    OB_BT_PAIRING
} ObBtBusy;

typedef struct {
    gchar       *path;       /* BlueZ's, unique */
    gchar       *label;      /* for people */
    gchar       *icon;       /* a name of the icon themes', or NULL */
    gboolean     paired;
    gboolean     connected;
    gint         battery;    /* per cent, or -1 */
    ObBtBusy     busy;
    const gchar *error;      /* why the last thing asked of it failed, or NULL;
                                not translated */
} ObBtDevice;

/* Connect, and again whenever the bus or BlueZ goes. changed is called after
   anything below may answer something else, never from inside a call. */
void bluetooth_startup(void (*changed)(void));
void bluetooth_shutdown(void);

/* There is an adapter */
gboolean     bluetooth_present(void);
gboolean     bluetooth_powered(void);
/* Being switched on or off */
gboolean     bluetooth_switching(void);
/* Why it could not be switched or searched, or NULL */
const gchar *bluetooth_error(void);
void         bluetooth_set_powered(gboolean on);

/* The paired devices, and those found since bluetooth_search() */
guint             bluetooth_count(void);
const ObBtDevice *bluetooth_nth(guint n);
guint             bluetooth_connected(void);

/* Look for new devices for a while. They are listed until
   bluetooth_search_end(). */
void     bluetooth_search(void);
void     bluetooth_search_end(void);
gboolean bluetooth_searching(void);

/* What a click on it does: connect or disconnect a paired one, pair and
   connect a new one, or give up what is under way */
void bluetooth_use(const gchar *path);

typedef enum {
    OB_BT_ASK_CONFIRM,      /* is this code the one on the device? */
    OB_BT_ASK_ALLOW,        /* may it pair? */
    OB_BT_ASK_DIGITS,       /* the number the device shows */
    OB_BT_ASK_PIN,          /* a code of the device's: letters or digits */
    OB_BT_ASK_SHOW,         /* type this on the device: nothing to answer */
    OB_BT_ASK_SERVICE       /* may it connect? It is paired, but not trusted */
} ObBtAsk;

typedef struct {
    ObBtAsk      kind;
    guint        serial;    /* another one for each question */
    const gchar *label;     /* the device's */
    gchar        code[17];
    guint        entered;   /* how much of it was typed on the device */
    gboolean     ours;      /* bluetooth_use() started it */
} ObBtQuestion;

/* What a device being paired waits for, or NULL. One at a time. */
const ObBtQuestion *bluetooth_question(void);

/* The code that was typed, or "" to say yes. NULL refuses, and ends the
   pairing. */
void bluetooth_answer(const gchar *text);

#endif
