/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   agenda-plan.h for the Openbox window manager

   The events of the calendar: on what days they are, when to remind of them,
   and what is typed for one. Nothing here looks at the clock or draws.
*/

#ifndef __agenda_plan_h
#define __agenda_plan_h

#include "calendar-panel.h"

#define AGENDA_DAY      (24 * 60)
#define AGENDA_ALL_DAY  -1          /* for a start */
#define AGENDA_NO_REMINDER -1
#define AGENDA_REMIND_MAX (28 * AGENDA_DAY)
#define AGENDA_MORNING  (9 * 60)    /* when those of all day are told */

typedef enum {
    AGENDA_NEVER, AGENDA_WEEK, AGENDA_MONTH, AGENDA_YEAR, AGENDA_REPEATS
} AgendaRepeat;

/* Days are GDate's julian ones, as for the alarms */
typedef struct {
    guint        id;
    guint32      date;      /* the first */
    gint         start;     /* minutes of the day, or AGENDA_ALL_DAY */
    gint         end;       /* as start: none; before it: the day after */
    AgendaRepeat repeat;
    gint         remind;    /* minutes before, or AGENDA_NO_REMINDER */
    gchar       *name;      /* or NULL */
    gint64       from;      /* what was to be told until then is done with; 0
                               when that isn't known */
    gint64       late;      /* told of then, too: the reminder of the first was
                               past when it was made; or 0 */
    gint64       behind;    /* the clock is before from, since then; or 0 */
} AgendaEvent;

/* Whether an event can be on that day: some year from 1900 */
gboolean agenda_valid(guint32 day);
/* The first day it is on from day on, and the last up to it; 0 when none */
guint32  agenda_next_day(const AgendaEvent *e, guint32 day);
guint32  agenda_last_day(const AgendaEvent *e, guint32 day);
gboolean agenda_on(const AgendaEvent *e, guint32 day);
/* When the one of that day is over */
gint64   agenda_over(const AgendaEvent *e, guint32 day);
/* What day's it should tell of now, or 0 */
guint32  agenda_due(const AgendaEvent *e, gint64 now);
/* What late is for one that is made now */
gint64   agenda_late(const AgendaEvent *e, gint64 now);
/* When there is something to tell, after now; or 0 */
gint64   agenda_wake(const AgendaEvent *e, gint64 now);
/* The order of those of a day */
gint     agenda_compare(const AgendaEvent *a, const AgendaEvent *b);

/* "16:00-17:00", "All day" */
gchar       *agenda_hours(const AgendaEvent *e);
const gchar *agenda_repeat_text(AgendaRepeat repeat);
gchar       *agenda_remind_text(gint remind, gboolean all_day);

/* ---- what is typed ---- */

typedef enum {
    AGENDA_NAME, AGENDA_HOUR, AGENDA_MINUTE, AGENDA_END_HOUR,
    AGENDA_END_MINUTE, AGENDA_FIELDS
} AgendaField;

typedef struct {
    guint        id;            /* 0: a new one */
    guint32      date;
    gboolean     all_day;
    gint         start, end;    /* kept while it is all day */
    AgendaRepeat repeat;
    gint         remind;
    gboolean     remind_set;    /* by who types, not by what it is */
    GString     *name;
    AgendaField  field;
    gint         digits;        /* typed in the field */
} AgendaEdit;

/* One for that day; the hour is the next one when it is today */
void     agenda_edit_new(AgendaEdit *e, guint32 day, gint64 now);
void     agenda_edit_from(AgendaEdit *e, const AgendaEvent *of);
/* What was typed; the name is still the edit's */
void     agenda_edit_result(const AgendaEdit *e, AgendaEvent *to);
void     agenda_edit_clear(AgendaEdit *e);
void     agenda_edit_all_day(AgendaEdit *e, gboolean all_day);
gint     agenda_edit_value(const AgendaEdit *e, AgendaField field);
void     agenda_edit_step(AgendaEdit *e, AgendaField field, gint by);
void     agenda_edit_day(AgendaEdit *e, gint by);
void     agenda_edit_repeat(AgendaEdit *e, gint by);
void     agenda_edit_remind(AgendaEdit *e, gint by);
void     agenda_edit_field(AgendaEdit *e, gint by);
/* FALSE when it changes nothing */
gboolean agenda_edit_type(AgendaEdit *e, gunichar c);
gboolean agenda_edit_back(AgendaEdit *e);

#endif
