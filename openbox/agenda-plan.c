/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   agenda-plan.c for the Openbox window manager

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   See the COPYING file for a copy of the GNU General Public License.
*/

#include "agenda-plan.h"
#include "gettext.h"
#include <string.h>
#include <time.h>

#define _(str) gettext(str)
#define N_(str) str

/* ---- on what days --------------------------------------------------------- */

gboolean agenda_valid(guint32 day)
{
    GDate d;

    if (!g_date_valid_julian(day)) return FALSE;
    g_date_clear(&d, 1);
    g_date_set_julian(&d, day);
    return g_date_get_year(&d) >= 1900 && g_date_get_year(&d) <= 9998;
}

/* The last one of a month that doesn't have that day */
static guint32 day_of(gint year, gint month, gint day)
{
    GDate d;

    g_date_clear(&d, 1);
    g_date_set_dmy(&d, MIN(day, g_date_get_days_in_month(month, year)), month,
                   year);
    return g_date_get_julian(&d);
}

/* The one of the month, or of the year, that day is in, or of the one that is
   so many after it */
static guint32 around(const AgendaEvent *e, guint32 day, gint after)
{
    GDate first, d;
    gint y, m;

    g_date_clear(&first, 1);
    g_date_clear(&d, 1);
    g_date_set_julian(&first, e->date);
    g_date_set_julian(&d, day);
    y = g_date_get_year(&d);
    m = g_date_get_month(&d);
    if (e->repeat == AGENDA_YEAR) {
        y += after;
        m = g_date_get_month(&first);
    } else {
        m += after;
        if (m < 1) { m = 12; --y; }
        if (m > 12) { m = 1; ++y; }
    }
    return day_of(y, m, g_date_get_day(&first));
}

guint32 agenda_next_day(const AgendaEvent *e, guint32 day)
{
    guint32 on;

    if (day <= e->date) return e->date;
    switch (e->repeat) {
    case AGENDA_WEEK:
        return day + (7 - (day - e->date) % 7) % 7;
    case AGENDA_MONTH:
    case AGENDA_YEAR:
        on = around(e, day, 0);
        return on >= day ? on : around(e, day, 1);
    default:
        return 0;
    }
}

guint32 agenda_last_day(const AgendaEvent *e, guint32 day)
{
    guint32 on;

    if (day < e->date) return 0;
    switch (e->repeat) {
    case AGENDA_WEEK:
        return day - (day - e->date) % 7;
    case AGENDA_MONTH:
    case AGENDA_YEAR:
        on = around(e, day, 0);
        return on <= day ? on : around(e, day, -1);
    default:
        return e->date;
    }
}

gboolean agenda_on(const AgendaEvent *e, guint32 day)
{
    return agenda_next_day(e, day) == day;
}

gint64 agenda_over(const AgendaEvent *e, guint32 day)
{
    if (e->start == AGENDA_ALL_DAY) return alarm_time(day + 1, 0, 0);
    /* nobody said until when: it isn't over as soon as it begins */
    if (e->end == e->start)
        return alarm_time(day, e->start / 60, e->start % 60) + 3600;
    return alarm_time(day + (e->end < e->start), e->end / 60, e->end % 60);
}

/* When to tell of that day's */
static gint64 reminder(const AgendaEvent *e, guint32 day)
{
    const gint at = e->start == AGENDA_ALL_DAY ? AGENDA_MORNING : e->start;

    /* a day before is the same hour, also when the clock was changed */
    if (e->remind % AGENDA_DAY == 0)
        return alarm_time(day - e->remind / AGENDA_DAY, at / 60, at % 60);
    return alarm_time(day, at / 60, at % 60) - e->remind * 60;
}

/* The last day whose reminder's time is past, or 0 */
static guint32 reminded(const AgendaEvent *e, gint64 now)
{
    guint32 day;

    if (e->remind < 0) return 0;
    day = agenda_last_day(e, alarm_day(now) + e->remind / AGENDA_DAY + 1);
    while (day && reminder(e, day) > now)
        day = agenda_last_day(e, day - 1);
    return day;
}

guint32 agenda_due(const AgendaEvent *e, gint64 now)
{
    const guint32 day = reminded(e, now);

    if (day && !e->from && !e->behind) {
        /* nobody knows whether it was told of: not when it is over */
        if (agenda_over(e, day) > now) return day;
    } else if (day && reminder(e, day) > (e->behind ? e->behind : e->from))
        return day;
    return e->late && e->late <= now ? alarm_day(e->late) : 0;
}

gint64 agenda_late(const AgendaEvent *e, gint64 now)
{
    const gint at = e->start == AGENDA_ALL_DAY ? AGENDA_MORNING : e->start;
    const guint32 day = reminded(e, now);
    const gint64 begins = day ? alarm_time(day, at / 60, at % 60) : 0;

    return begins > now ? begins : 0;
}

gint64 agenda_wake(const AgendaEvent *e, gint64 now)
{
    const gint64 late = e->late > now ? e->late : 0;
    guint32 day;
    gint64 t;

    if (e->remind < 0) return late;
    day = agenda_next_day(e, alarm_day(now));
    while (day && reminder(e, day) <= now)
        day = agenda_next_day(e, day + 1);
    t = day ? reminder(e, day) : 0;
    return late && (!t || late < t) ? late : t;
}

gint agenda_compare(const AgendaEvent *a, const AgendaEvent *b)
{
    if (a->start != b->start) return a->start - b->start;
    if (a->end != b->end) return a->end - b->end;
    return a->id < b->id ? -1 : a->id > b->id;
}

/* ---- in words ------------------------------------------------------------- */

gchar *agenda_hours(const AgendaEvent *e)
{
    if (e->start == AGENDA_ALL_DAY) return g_strdup(_("All day"));
    if (e->end == e->start)
        return g_strdup_printf("%02d:%02d", e->start / 60, e->start % 60);
    return g_strdup_printf("%02d:%02d\xe2\x80\x93%02d:%02d", e->start / 60,
                           e->start % 60, e->end / 60, e->end % 60);
}

const gchar *agenda_repeat_text(AgendaRepeat repeat)
{
    static const gchar *names[] = { N_("Doesn't repeat"), N_("Every week"),
                                    N_("Every month"), N_("Every year") };

    return _(names[repeat]);
}

gchar *agenda_remind_text(gint remind, gboolean all_day)
{
    if (remind < 0) return g_strdup(_("No reminder"));
    if (all_day && !remind) return g_strdup(_("Reminder that day at 9:00"));
    if (all_day && remind == AGENDA_DAY)
        return g_strdup(_("Reminder the day before at 9:00"));
    if (!remind) return g_strdup(_("Reminder at the time"));
    if (remind % AGENDA_DAY == 0)
        return g_strdup_printf(ngettext("Reminder %d day before",
                                        "Reminder %d days before",
                                        remind / AGENDA_DAY),
                               remind / AGENDA_DAY);
    if (remind % 60 == 0)
        return g_strdup_printf(ngettext("Reminder %d hour before",
                                        "Reminder %d hours before",
                                        remind / 60), remind / 60);
    return g_strdup_printf(_("Reminder %d min before"), remind);
}

/* ---- what is typed -------------------------------------------------------- */

#define USUAL_REMINDER 10

void agenda_edit_new(AgendaEdit *e, guint32 day, gint64 now)
{
    const time_t t = now;
    struct tm tm;

    memset(e, 0, sizeof *e);
    e->name = g_string_new(NULL);
    e->date = agenda_valid(day) ? day : alarm_day(now);
    e->start = AGENDA_MORNING;
    if (e->date == alarm_day(now)) {
        localtime_r(&t, &tm);
        e->start = (tm.tm_hour + 1) % 24 * 60;
        /* the next o'clock is tomorrow's */
        if (!e->start) ++e->date;
    }
    e->end = (e->start + 60) % AGENDA_DAY;
    e->remind = USUAL_REMINDER;
}

void agenda_edit_from(AgendaEdit *e, const AgendaEvent *of)
{
    memset(e, 0, sizeof *e);
    e->id = of->id;
    e->name = g_string_new(of->name);
    e->date = of->date;
    e->all_day = of->start == AGENDA_ALL_DAY;
    e->start = e->all_day ? AGENDA_MORNING : of->start;
    e->end = e->all_day ? AGENDA_MORNING + 60 : of->end;
    e->repeat = of->repeat;
    e->remind = of->remind;
    e->remind_set = TRUE;
}

void agenda_edit_result(const AgendaEdit *e, AgendaEvent *to)
{
    memset(to, 0, sizeof *to);
    to->id = e->id;
    to->name = e->name->str;
    to->date = e->date;
    to->start = e->all_day ? AGENDA_ALL_DAY : e->start;
    to->end = e->all_day ? AGENDA_ALL_DAY : e->end;
    to->repeat = e->repeat;
    to->remind = e->remind;
}

void agenda_edit_clear(AgendaEdit *e)
{
    if (e->name) g_string_free(e->name, TRUE);
    e->name = NULL;
}

void agenda_edit_all_day(AgendaEdit *e, gboolean all_day)
{
    if (e->all_day == !!all_day) return;
    e->all_day = !!all_day;
    if (!e->remind_set)
        e->remind = all_day ? AGENDA_NO_REMINDER : USUAL_REMINDER;
    /* minutes before mean nothing for a day */
    else if (all_day && e->remind > 0) e->remind -= e->remind % AGENDA_DAY;
    if (all_day && e->field != AGENDA_NAME) {
        e->field = AGENDA_NAME;
        e->digits = 0;
    }
}

gint agenda_edit_value(const AgendaEdit *e, AgendaField field)
{
    switch (field) {
    case AGENDA_HOUR:       return e->start / 60;
    case AGENDA_MINUTE:     return e->start % 60;
    case AGENDA_END_HOUR:   return e->end / 60;
    case AGENDA_END_MINUTE: return e->end % 60;
    default:                return 0;
    }
}

/* It lasts the same when its start is another */
static void set_value(AgendaEdit *e, AgendaField field, gint v)
{
    const gint lasts = e->end - e->start + AGENDA_DAY;

    switch (field) {
    case AGENDA_HOUR:       e->start = v * 60 + e->start % 60; break;
    case AGENDA_MINUTE:     e->start += v - e->start % 60; break;
    case AGENDA_END_HOUR:   e->end = v * 60 + e->end % 60; break;
    case AGENDA_END_MINUTE: e->end += v - e->end % 60; break;
    default: return;
    }
    if (field == AGENDA_HOUR || field == AGENDA_MINUTE)
        e->end = (e->start + lasts) % AGENDA_DAY;
}

static gboolean is_hour(AgendaField field)
{
    return field == AGENDA_HOUR || field == AGENDA_END_HOUR;
}

void agenda_edit_step(AgendaEdit *e, AgendaField field, gint by)
{
    CalEdit c = { 0 };
    const CalField which = is_hour(field) ? CAL_HOUR : CAL_MINUTE;

    if (field == AGENDA_NAME || e->all_day) return;
    /* as the time of an alarm */
    c.hour = c.minute = agenda_edit_value(e, field);
    cal_edit_step(&c, which, by);
    set_value(e, field, which == CAL_HOUR ? c.hour : c.minute);
    e->digits = 0;
}

void agenda_edit_day(AgendaEdit *e, gint by)
{
    if (agenda_valid(e->date + by)) e->date += by;
}

void agenda_edit_repeat(AgendaEdit *e, gint by)
{
    e->repeat = (e->repeat + AGENDA_REPEATS + by % AGENDA_REPEATS) %
        AGENDA_REPEATS;
}

/* To the next of the usual ones, from any that the file may have */
void agenda_edit_remind(AgendaEdit *e, gint by)
{
    static const gint timed[] = { AGENDA_NO_REMINDER, 0, 10, 60, AGENDA_DAY };
    static const gint whole[] = { AGENDA_NO_REMINDER, 0, AGENDA_DAY };
    const gint *all = e->all_day ? whole : timed;
    const gint n = e->all_day ? G_N_ELEMENTS(whole) : G_N_ELEMENTS(timed);
    gint i;

    if (by > 0) {
        for (i = 0; i < n && all[i] <= e->remind; ++i);
        e->remind = all[i % n];
    } else {
        for (i = n - 1; i >= 0 && all[i] >= e->remind; --i);
        e->remind = all[i < 0 ? n - 1 : i];
    }
    e->remind_set = TRUE;
}

void agenda_edit_field(AgendaEdit *e, gint by)
{
    if (!e->all_day)
        e->field = (e->field + AGENDA_FIELDS + by) % AGENDA_FIELDS;
    e->digits = 0;
}

static gboolean type_digit(AgendaEdit *e, gint d)
{
    const gint most = is_hour(e->field) ? 23 : 59;
    const gint v = agenda_edit_value(e, e->field);

    if (!e->digits) set_value(e, e->field, d);
    else if (v * 10 + d <= most) set_value(e, e->field, v * 10 + d);
    else return FALSE;
    /* no more digits fit */
    if (++e->digits == 2 || d * 10 > most) {
        if (e->field == AGENDA_END_MINUTE) e->digits = 0;
        else agenda_edit_field(e, 1);
    }
    return TRUE;
}

gboolean agenda_edit_type(AgendaEdit *e, gunichar c)
{
    gchar buf[6];

    if (!g_unichar_isprint(c)) return FALSE;
    if (e->field != AGENDA_NAME) {
        if (g_unichar_isdigit(c))
            return type_digit(e, g_unichar_digit_value(c));
        if (c == ':' || c == '.' || c == ' ' || c == '-') {
            /* after "7" it is at the next one already */
            if (!e->digits || e->field == AGENDA_END_MINUTE) return FALSE;
            agenda_edit_field(e, 1);
            return TRUE;
        }
        /* a letter is for the name */
        e->field = AGENDA_NAME;
        e->digits = 0;
    }
    if (g_utf8_strlen(e->name->str, -1) >= ALARM_NAME_MAX) return FALSE;
    g_string_append_len(e->name, buf, g_unichar_to_utf8(c, buf));
    return TRUE;
}

gboolean agenda_edit_back(AgendaEdit *e)
{
    if (e->field != AGENDA_NAME) {
        if (!e->digits) return FALSE;
        set_value(e, e->field, 0);
        e->digits = 0;
        return TRUE;
    }
    if (!e->name->len) return FALSE;
    g_string_truncate(e->name, g_utf8_find_prev_char(
        e->name->str, e->name->str + e->name->len) - e->name->str);
    return TRUE;
}
