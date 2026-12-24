/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   calendar-panel.h for the Openbox window manager

   The panel of the clock: when an alarm rings, how a month is laid out, and
   what is typed for an alarm. Nothing here looks at the clock or draws.
*/

#ifndef __calendar_panel_h
#define __calendar_panel_h

#include <glib.h>

#define ALARM_NAME_MAX  60      /* characters */
#define ALARM_EVERY_DAY 0x7f

/* Days are GDate's julian ones; those of the week count from Monday, 0 */
typedef struct {
    guint     id;
    gint      hour, minute;
    guint     days;         /* 1 << day of the week; none: once, on date */
    guint32   date;
    gboolean  on;
    gchar    *name;         /* or NULL */
    gint64    from;         /* what was to ring until then is done with */
    gint64    snooze;       /* when it rings again, or 0 */
    gboolean  ringing;      /* until it is answered */
    gint64    behind;       /* the clock is before from, since then; or 0 */
} ObAlarm;

#define cal_weekday(day) (((day) - 1) % 7)

/* The time of a day's hour: the first one, when it is twice that hour. One that
   the clock skips is the one after. */
gint64   alarm_time(guint32 day, gint hour, gint minute);
guint32  alarm_day(gint64 time);
/* The last it was to ring at, up to now, or the first after; 0 when none */
gint64   alarm_last(const ObAlarm *a, gint64 now);
gint64   alarm_next(const ObAlarm *a, gint64 now);
/* What it should be ringing for and isn't done with, or 0 */
gint64   alarm_due(const ObAlarm *a, gint64 now);
/* When there is something to do for it, after now; or 0 */
gint64   alarm_wake(const ObAlarm *a, gint64 now);
gboolean alarm_armed(const ObAlarm *a);
/* The order they are listed in */
gint     alarm_compare(const ObAlarm *a, const ObAlarm *b);
/* "Tomorrow", "Mon-Fri"... */
gchar   *alarm_when(const ObAlarm *a, guint32 today);
gchar   *alarm_when_day(guint32 day, guint32 today);

/* The month's first cell */
guint32  cal_first(gint year, gint month, gint week_start);
void     cal_step(gint *year, gint *month, gint by);
gchar   *cal_day_name(gint weekday);        /* two letters at most */
gchar   *cal_title(gint year, gint month);
/* What to mark a day with: 2 an alarm for that day, 1 a weekly one, or 0 */
gint     cal_mark(const ObAlarm *a, guint32 day, guint32 today);

/* ---- the panel ---- */

#define CAL_PANEL_W     316
#define CAL_PANEL_PAD   12
#define CAL_WEEKS       6       /* always: the arrows stay where they are */
#define CAL_SHOWN       4       /* alarms, before they scroll */
#define CAL_EVENTS      3       /* events, before they scroll */
#define CAL_ROWS_MAX    28

typedef enum {
    CAL_ROW_TITLE, CAL_ROW_NAMES, CAL_ROW_WEEK, CAL_ROW_RULE, CAL_ROW_HEAD,
    CAL_ROW_ALARM, CAL_ROW_RING, CAL_ROW_NEW,
    /* the events of a day; the room of those there aren't */
    CAL_ROW_DAY, CAL_ROW_EVENT, CAL_ROW_FREE,
    /* of one alarm */
    CAL_ROW_EDIT, CAL_ROW_TIME, CAL_ROW_DAYS, CAL_ROW_DATE, CAL_ROW_LABEL,
    CAL_ROW_BUTTONS,
    /* of one event */
    CAL_ROW_EV_EDIT, CAL_ROW_EV_NAME, CAL_ROW_EV_DATE, CAL_ROW_EV_WHOLE,
    CAL_ROW_EV_TIME, CAL_ROW_EV_REPEAT, CAL_ROW_EV_REMIND, CAL_ROW_EV_BUTTONS
} CalRowType;

typedef struct {
    CalRowType type;
    gint       n;           /* the week, the alarm or the event */
    gint       y, h;
} CalRow;

typedef struct {
    gboolean editing;
    guint    alarms, ringing;   /* those that ring are the first ones */
    guint    first;             /* the alarm at the top */
    gboolean full;              /* there can't be more */
    gboolean planning;          /* one event is edited */
    guint    events;            /* of the day that shows */
    guint    first_event;
} CalView;

gint          cal_rows(CalRow *rows, const CalView *v, gint max_h, gint *h);
const CalRow *cal_row_at(const CalRow *rows, gint n, gint y);

/* ---- what is typed ---- */

typedef enum { CAL_HOUR, CAL_MINUTE, CAL_LABEL } CalField;

typedef struct {
    guint     id;           /* 0: a new one */
    gint      hour, minute;
    guint     days;
    guint32   date;
    GString  *name;
    CalField  field;
    gint      digits;       /* typed in the field */
} CalEdit;

/* The day it would ring on, when it is for once */
guint32  cal_edit_day(const CalEdit *e, gint64 now);
void     cal_edit_day_step(CalEdit *e, gint64 now, gint by);
void     cal_edit_step(CalEdit *e, CalField field, gint by);
void     cal_edit_field(CalEdit *e, gint by);
/* FALSE when it changes nothing */
gboolean cal_edit_type(CalEdit *e, gunichar c);
gboolean cal_edit_back(CalEdit *e);

#endif
