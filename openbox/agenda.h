/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   agenda.h for the Openbox window manager

   The events of the calendar: they are kept in a file, and are told of with a
   notification and one sound. The file may be of more than one of these
   programs, as that of the alarms: one of them tells.
*/

#ifndef __agenda_h
#define __agenda_h

#include "agenda-plan.h"

#define AGENDA_MAX 500

/* changed is called, from the main loop, after any of what is below is
   another. Without a session bus nothing is told of. */
void               agenda_startup(void (*changed)(void), gboolean bus);
void               agenda_shutdown(void);

/* Those of a day, in their order */
guint              agenda_count(guint32 day);
const AgendaEvent *agenda_nth(guint32 day, guint n);
const AgendaEvent *agenda_find(guint id);
gboolean           agenda_full(void);
/* What is wrong with their file, for who writes them; or NULL */
const gchar       *agenda_problem(void);

/* As it says, or a new one when its id is 0. Its id, or 0 when there is no
   such one or no room. */
guint              agenda_set(const AgendaEvent *event);
void               agenda_remove(guint id);

#endif
