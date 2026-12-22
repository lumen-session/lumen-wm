/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   network.h for the Openbox window manager

   The Wi-Fi card and the networks around, from NetworkManager on the system
   bus, followed as they change. Nothing here waits for the bus.
*/

#ifndef __network_h
#define __network_h

#include "network-panel.h"

typedef enum {
    OB_NET_IDLE,
    OB_NET_CONNECTING,
    OB_NET_DISCONNECTING
} ObNetBusy;

typedef struct {
    gchar       *key;       /* the name and the security, unique */
    gchar       *label;     /* for people */
    guint        strength;  /* per cent */
    NetSecurity  security;
    gboolean     saved;
    gboolean     connected;
    gboolean     asks;      /* network_use() needs a password */
    ObNetBusy    busy;
    const gchar *error;     /* why the last try failed, or NULL; not
                               translated */
} ObNetwork;

/* Connect, and again whenever the bus or NetworkManager goes. changed is
   called after anything below may answer something else, never from inside a
   call. */
void network_startup(void (*changed)(void));
void network_shutdown(void);

/* NetworkManager is there */
gboolean     network_here(void);
/* and handles a Wi-Fi card */
gboolean     network_present(void);
gboolean     network_powered(void);
/* Being switched on or off */
gboolean     network_switching(void);
/* Why it could not be switched, or NULL */
const gchar *network_error(void);
void         network_set_powered(gboolean on);

guint            network_count(void);
const ObNetwork *network_nth(guint n);
const ObNetwork *network_find(const gchar *key);
/* The one the computer is connected to, or NULL */
const ObNetwork *network_connected(void);

/* Look for networks again and again until it is told not to. Meanwhile those
   that are listed keep their order, and the new ones go last. When it ends, why
   things failed was seen, and is forgotten. */
void     network_search(gboolean on);
/* It didn't end the first time */
gboolean network_searching(void);

/* What a click on it does: connect, disconnect, or give up what is under way.
   password is NULL, or what was asked for when it asks: "" tries again with the
   one that is saved. FALSE when it could not even be tried: it is gone, or it
   needs a password or a setup. */
gboolean network_use(const gchar *key, const gchar *password);

#endif
