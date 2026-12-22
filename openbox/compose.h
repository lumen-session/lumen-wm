/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   compose.h for the Openbox window manager

   Dead keys and Compose, for what is typed in a window of Lumen's own.
*/

#ifndef __compose_h
#define __compose_h

#include <glib.h>

/* A keysym as it was typed. NULL when it is a key like any other, to be taken
   as it is; "" when it is part of something not finished, or that is nothing;
   else what they make together, until the next call. */
const gchar *compose_feed(guint32 keysym);
/* Forget what was begun, and what was typed */
void         compose_reset(void);

#endif
