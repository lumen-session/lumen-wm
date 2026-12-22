/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   sysbus.h for the Openbox window manager

   A service of the system bus that tells its objects (BlueZ, NetworkManager),
   followed as they change. It connects again whenever the bus or the service
   goes. Nothing here waits for the bus.
*/

#ifndef __sysbus_h
#define __sysbus_h

#include <gio/gio.h>

typedef struct _SysBus SysBus;

typedef struct {
    /* the service is there; its objects come after */
    void (*here)(const gchar *owner);
    /* it isn't any more, or sysbus_free() was called. What was asked of it ends
       as cancelled only when the bus went too. */
    void (*gone)(void);
    /* an object, or more interfaces of it: a{sa{sv}} */
    void (*object)(const gchar *path, GVariant *ifaces);
    void (*dropped)(const gchar *path, const gchar *iface);
    /* of any object of the service, also of those never told */
    void (*props)(const gchar *path, const gchar *iface, GVariant *props);
    /* other signals of the interface signals_of, or of any; may be NULL */
    void (*signal)(const gchar *path, const gchar *iface, const gchar *name,
                   GVariant *args);
    const gchar *signals_of;
} SysBusCalls;

/* manager is the object with the ObjectManager. The strings and calls stay. */
SysBus  *sysbus_new(const gchar *name, const gchar *manager,
                    const SysBusCalls *calls);
void     sysbus_free(SysBus *b);
gboolean sysbus_here(const SysBus *b);

/* The rest, only while it is here */
GDBusConnection *sysbus_connection(const SysBus *b);
void sysbus_call(SysBus *b, const gchar *path, const gchar *iface,
                 const gchar *method, GVariant *args, gint ms,
                 GAsyncReadyCallback done, gpointer data);
void sysbus_set_bool(SysBus *b, const gchar *path, const gchar *iface,
                     const gchar *name, gboolean value,
                     GAsyncReadyCallback done, gpointer data);

/* In done: FALSE when it was cancelled, and nothing of the caller's is to be
   touched. name is NULL when it went well, else the error's ("" when it isn't
   the service's), with its message: free both. reply may be NULL. */
gboolean sysbus_finish(GObject *src, GAsyncResult *res, GVariant **reply,
                       gchar **name, gchar **message);

#endif
