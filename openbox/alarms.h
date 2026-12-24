/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   alarms.h for the Openbox window manager

   The alarms: they are kept in a file, and ring with a notification and a
   sound until they are answered. The file may be of more than one of these
   programs, a session on each screen: one of them rings, and any answers.
*/

#ifndef __alarms_h
#define __alarms_h

#include "calendar-panel.h"

#define ALARMS_MAX 100

/* changed is called, from the main loop, after any of what is below is
   another. Without a session bus there is only the sound. */
void           alarms_startup(void (*changed)(void), gboolean bus);
/* Those that ring will again after the next start, if it is soon */
void           alarms_shutdown(void);

/* In the order of the list: those that ring first, then by their hour */
guint          alarms_count(void);
const ObAlarm *alarms_nth(guint i);
const ObAlarm *alarms_find(guint id);
/* What is wrong with their file, for who set them; or NULL */
const gchar   *alarms_problem(void);

/* On, with these times and name; a new one when id is 0. Its id, or 0 when
   there is no such one or no room. */
guint          alarms_set(guint id, gint hour, gint minute, guint days,
                          guint32 date, const gchar *name);
/* Off, it doesn't ring again nor now. On, one whose day is past is for the
   next time that it is that hour. */
void           alarms_switch(guint id, gboolean on);
void           alarms_remove(guint id);
/* The answers to one that rings */
void           alarms_snooze(guint id);
void           alarms_stop(guint id);

gint64         alarms_now(void);
/* The first of these sounds, to NULL, that there is; one's own before that of
   the system. NULL when there is none. */
gchar         *alarms_sound_file(const gchar *const *names);

#endif
