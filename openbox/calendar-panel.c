/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   calendar-panel.c for the Openbox window manager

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

#include "calendar-panel.h"
#include "gettext.h"
#include <string.h>
#include <time.h>

#define _(str) gettext(str)

/* ---- when it rings ------------------------------------------------------- */

gint64 alarm_time(guint32 day, gint hour, gint minute)
{
    /* what it says for an hour that is twice depends on what it was asked
       before, unless it is told which */
    static const gint isdst[] = { 1, 0, -1 };
    struct tm tm, asked;
    gint64 found = 0, t = 0;
    gboolean any = FALSE;
    guint i;
    GDate d;

    g_date_clear(&d, 1);
    g_date_set_julian(&d, day);
    memset(&asked, 0, sizeof asked);
    asked.tm_year = g_date_get_year(&d) - 1900;
    asked.tm_mon = g_date_get_month(&d) - 1;
    asked.tm_mday = g_date_get_day(&d);
    asked.tm_hour = hour;
    asked.tm_min = minute;
    for (i = 0; i < G_N_ELEMENTS(isdst); ++i) {
        tm = asked;
        tm.tm_isdst = isdst[i];
        t = mktime(&tm);
        if (tm.tm_hour == hour && tm.tm_min == minute && (!any || t < found)) {
            found = t;
            any = TRUE;
        }
    }
    if (any) return found;
    /* the clock goes over it: as if it had not, which is later */
    tm = asked;
    tm.tm_isdst = 0;
    return mktime(&tm);
}

guint32 alarm_day(gint64 time)
{
    const time_t t = time;
    struct tm tm;
    GDate d;

    localtime_r(&t, &tm);
    g_date_clear(&d, 1);
    g_date_set_dmy(&d, tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);
    return g_date_get_julian(&d);
}

gint64 alarm_last(const ObAlarm *a, gint64 now)
{
    const guint32 today = alarm_day(now);
    gint64 t;
    guint i;

    if (!a->days) {
        t = alarm_time(a->date, a->hour, a->minute);
        return t <= now ? t : 0;
    }
    for (i = 0; i <= 7; ++i)
        if (a->days & 1 << cal_weekday(today - i) &&
            (t = alarm_time(today - i, a->hour, a->minute)) <= now) return t;
    return 0;
}

gint64 alarm_next(const ObAlarm *a, gint64 now)
{
    const guint32 today = alarm_day(now);
    gint64 t;
    guint i;

    if (!a->days) {
        t = alarm_time(a->date, a->hour, a->minute);
        return t > now ? t : 0;
    }
    for (i = 0; i <= 7; ++i)
        if (a->days & 1 << cal_weekday(today + i) &&
            (t = alarm_time(today + i, a->hour, a->minute)) > now) return t;
    return 0;
}

gint64 alarm_due(const ObAlarm *a, gint64 now)
{
    const gint64 last = a->on ? alarm_last(a, now) : 0;

    if (last > (a->behind ? a->behind : a->from)) return last;
    return a->snooze && a->snooze <= now ? a->snooze : 0;
}

gint64 alarm_wake(const ObAlarm *a, gint64 now)
{
    const gint64 next = a->on ? alarm_next(a, now) : 0;

    if (a->snooze > now && (!next || a->snooze < next)) return a->snooze;
    return next;
}

gboolean alarm_armed(const ObAlarm *a)
{
    return a->on || a->snooze || a->ringing;
}

gint alarm_compare(const ObAlarm *a, const ObAlarm *b)
{
    if (a->ringing != b->ringing) return a->ringing ? -1 : 1;
    if (a->hour != b->hour) return a->hour - b->hour;
    if (a->minute != b->minute) return a->minute - b->minute;
    return a->id < b->id ? -1 : a->id > b->id;
}

/* ---- in words ------------------------------------------------------------ */

static gchar *day_text(guint32 day, const gchar *format)
{
    gchar buf[128];
    struct tm tm;
    GDate d;

    g_date_clear(&d, 1);
    g_date_set_julian(&d, day);
    g_date_to_struct_tm(&d, &tm);
    if (!strftime(buf, sizeof buf, format, &tm) ||
        !g_utf8_validate(buf, -1, NULL)) return g_strdup("");
    return g_strdup(buf);
}

static gchar *weekday_text(gint weekday)
{
    /* the first of January of the year 1 was a Monday */
    return day_text(1 + weekday, "%a");
}

gchar *alarm_when_day(guint32 day, guint32 today)
{
    GDate d, t;

    if (day == today) return g_strdup(_("Today"));
    if (day == today + 1) return g_strdup(_("Tomorrow"));
    g_date_clear(&d, 1);
    g_date_clear(&t, 1);
    g_date_set_julian(&d, day);
    g_date_set_julian(&t, today);
    return day_text(day, g_date_get_year(&d) == g_date_get_year(&t) ?
                    "%a %-d %b" : "%a %-d %b %Y");
}

gchar *alarm_when(const ObAlarm *a, guint32 today)
{
    GString *s;
    gint i, first = -1, last = -1, n = 0;
    gchar *x, *y;

    if (!a->days) return alarm_when_day(a->date, today);
    if ((a->days & ALARM_EVERY_DAY) == ALARM_EVERY_DAY)
        return g_strdup(_("Every day"));
    for (i = 0; i < 7; ++i)
        if (a->days & 1 << i) {
            if (first < 0) first = i;
            last = i;
            ++n;
        }
    if (n > 2 && last - first == n - 1) {
        x = weekday_text(first);
        y = weekday_text(last);
        s = g_string_new(NULL);
        g_string_printf(s, "%s\xe2\x80\x93%s", x, y);
        g_free(x);
        g_free(y);
        return g_string_free(s, FALSE);
    }
    s = g_string_new(NULL);
    for (i = 0; i < 7; ++i)
        if (a->days & 1 << i) {
            x = weekday_text(i);
            g_string_append_printf(s, "%s%s", s->len ? ", " : "", x);
            g_free(x);
        }
    return g_string_free(s, FALSE);
}

/* ---- the month ----------------------------------------------------------- */

guint32 cal_first(gint year, gint month, gint week_start)
{
    GDate d;
    guint32 day;

    g_date_clear(&d, 1);
    g_date_set_dmy(&d, 1, month, year);
    day = g_date_get_julian(&d);
    return day - (cal_weekday(day) - week_start + 7) % 7;
}

void cal_step(gint *year, gint *month, gint by)
{
    const gint m = CLAMP(*year * 12 + *month - 1 + by, 1900 * 12,
                         9999 * 12 + 10);

    *year = m / 12;
    *month = m % 12 + 1;
}

gchar *cal_day_name(gint weekday)
{
    gchar *all = weekday_text(weekday), *two;

    if (g_utf8_strlen(all, -1) <= 2) return all;
    two = g_utf8_substring(all, 0, 2);
    g_free(all);
    return two;
}

gchar *cal_title(gint year, gint month)
{
    gchar *s;
    GDate d;

    g_date_clear(&d, 1);
    g_date_set_dmy(&d, 1, month, year);
    /* the month by itself, where that is another word */
    s = day_text(g_date_get_julian(&d), "%OB %Y");
    if (*s && !strchr(s, '%') && !strstr(s, "OB")) return s;
    g_free(s);
    return day_text(g_date_get_julian(&d), "%B %Y");
}

gint cal_mark(const ObAlarm *a, guint32 day, guint32 today)
{
    if (!a->on || day < today) return 0;
    if (!a->days) return a->date == day ? 2 : 0;
    return a->days & 1 << cal_weekday(day) ? 1 : 0;
}

/* ---- the panel ------------------------------------------------------------ */

#define TITLE_H     38
#define NAMES_H     24
#define WEEK_H      32
#define RULE_H      13
#define HEAD_H      26
#define ALARM_H     44
#define BUTTONS_H   46
#define NEW_H       36
#define TIME_H      92
#define DAYS_H      44
#define DATE_H      36
#define LABEL_H     48
#define DAY_H       32
#define EVENT_H     28

static void add(CalRow *rows, gint *n, gint *y, CalRowType type, gint which,
                gint h)
{
    if (*n >= CAL_ROWS_MAX) return;
    rows[*n].type = type;
    rows[*n].n = which;
    rows[*n].y = *y;
    rows[*n].h = h;
    ++*n;
    *y += h;
}

gint cal_rows(CalRow *rows, const CalView *v, gint max_h, gint *h)
{
    gint rest = 2 * CAL_PANEL_PAD + TITLE_H + NAMES_H + CAL_WEEKS * WEEK_H +
        RULE_H + DAY_H + RULE_H + HEAD_H + (v->full ? 0 : NEW_H);
    gint n = 0, y = CAL_PANEL_PAD, i, room, slots = CAL_EVENTS;
    guint a, first, shown;

    if (v->editing) {
        add(rows, &n, &y, CAL_ROW_EDIT, 0, TITLE_H);
        add(rows, &n, &y, CAL_ROW_TIME, 0, TIME_H);
        add(rows, &n, &y, CAL_ROW_DAYS, 0, DAYS_H);
        add(rows, &n, &y, CAL_ROW_DATE, 0, DATE_H);
        add(rows, &n, &y, CAL_ROW_LABEL, 0, LABEL_H);
        add(rows, &n, &y, CAL_ROW_BUTTONS, 0, BUTTONS_H);
        *h = y + CAL_PANEL_PAD;
        return n;
    }

    if (v->planning) {
        add(rows, &n, &y, CAL_ROW_EV_EDIT, 0, TITLE_H);
        add(rows, &n, &y, CAL_ROW_EV_NAME, 0, LABEL_H);
        add(rows, &n, &y, CAL_ROW_EV_DATE, 0, DATE_H);
        add(rows, &n, &y, CAL_ROW_EV_WHOLE, 0, DATE_H);
        add(rows, &n, &y, CAL_ROW_EV_TIME, 0, TIME_H);
        add(rows, &n, &y, CAL_ROW_EV_REPEAT, 0, DATE_H);
        add(rows, &n, &y, CAL_ROW_EV_REMIND, 0, DATE_H);
        add(rows, &n, &y, CAL_ROW_EV_BUTTONS, 0, BUTTONS_H);
        *h = y + CAL_PANEL_PAD;
        return n;
    }

    /* the same whatever events the day has: the month isn't to move when
       another day is chosen */
    while (slots > 1 && rest + slots * EVENT_H +
           (gint)MIN(v->alarms, 2) * ALARM_H +
           (gint)MIN(v->ringing, 2) * BUTTONS_H > max_h) --slots;
    rest += slots * EVENT_H;

    add(rows, &n, &y, CAL_ROW_TITLE, 0, TITLE_H);
    add(rows, &n, &y, CAL_ROW_NAMES, 0, NAMES_H);
    for (i = 0; i < CAL_WEEKS; ++i) add(rows, &n, &y, CAL_ROW_WEEK, i, WEEK_H);
    add(rows, &n, &y, CAL_ROW_RULE, 0, RULE_H);
    add(rows, &n, &y, CAL_ROW_DAY, 0, DAY_H);
    first = v->events > (guint)slots ?
        MIN(v->first_event, v->events - slots) : 0;
    for (a = first; a < first + slots; ++a)
        add(rows, &n, &y, a < v->events ? CAL_ROW_EVENT : CAL_ROW_FREE, a,
            EVENT_H);
    add(rows, &n, &y, CAL_ROW_RULE, 1, RULE_H);
    add(rows, &n, &y, CAL_ROW_HEAD, 0, HEAD_H);

    room = max_h - rest;
    /* the last ones, when it would be past them */
    shown = 0;
    for (first = v->alarms; first > 0 && shown < CAL_SHOWN; --first, ++shown) {
        room -= ALARM_H + (first - 1 < v->ringing ? BUTTONS_H : 0);
        if (shown && room < 0) break;
    }
    first = MIN(v->first, first);
    shown = MIN(v->alarms - first, CAL_SHOWN);
    room = max_h - rest;
    for (a = first; a < first + shown; ++a) {
        const gint need = ALARM_H + (a < v->ringing ? BUTTONS_H : 0);
        /* one at least */
        if (a > first && need > room) break;
        add(rows, &n, &y, CAL_ROW_ALARM, a, ALARM_H);
        if (a < v->ringing) add(rows, &n, &y, CAL_ROW_RING, a, BUTTONS_H);
        room -= need;
    }
    if (!v->full) add(rows, &n, &y, CAL_ROW_NEW, 0, NEW_H);
    *h = y + CAL_PANEL_PAD;
    return n;
}

const CalRow *cal_row_at(const CalRow *rows, gint n, gint y)
{
    gint i;

    for (i = 0; i < n; ++i)
        if (y >= rows[i].y && y < rows[i].y + rows[i].h) return &rows[i];
    return NULL;
}

/* ---- what is typed -------------------------------------------------------- */

guint32 cal_edit_day(const CalEdit *e, gint64 now)
{
    const guint32 today = alarm_day(now), day = MAX(e->date, today);

    return alarm_time(day, e->hour, e->minute) > now ? day : day + 1;
}

void cal_edit_day_step(CalEdit *e, gint64 now, gint by)
{
    const guint32 day = cal_edit_day(e, now);

    /* the first it can be is what cal_edit_day makes of today */
    e->date = by < 0 && day - alarm_day(now) < (guint32)-by ?
        alarm_day(now) : day + by;
}

void cal_edit_step(CalEdit *e, CalField field, gint by)
{
    if (field == CAL_HOUR) e->hour = (e->hour + by % 24 + 24) % 24;
    else if (field == CAL_MINUTE) {
        gint m = e->minute + by;
        /* by more than one, to where the round ones are */
        if (by > 1) m -= m % by;
        else if (by < -1 && e->minute % by) m = e->minute - e->minute % by;
        e->minute = (m + 60) % 60;
    }
    e->digits = 0;
}

void cal_edit_field(CalEdit *e, gint by)
{
    e->field = (e->field + by + 3) % 3;
    e->digits = 0;
}

static gboolean type_digit(CalEdit *e, gint d)
{
    gint *v = e->field == CAL_HOUR ? &e->hour : &e->minute;
    const gint most = e->field == CAL_HOUR ? 23 : 59;

    if (!e->digits) *v = d;
    else if (*v * 10 + d <= most) *v = *v * 10 + d;
    else return FALSE;
    /* no more digits fit */
    if (++e->digits == 2 || d * 10 > most) cal_edit_field(e, 1);
    return TRUE;
}

gboolean cal_edit_type(CalEdit *e, gunichar c)
{
    gchar buf[6];

    if (!g_unichar_isprint(c)) return FALSE;
    if (e->field != CAL_LABEL) {
        if (g_unichar_isdigit(c))
            return type_digit(e, g_unichar_digit_value(c));
        if (c == ':' || c == '.' || c == ' ') {
            /* after "7" it is at the minutes already */
            if (e->field == CAL_MINUTE && !e->digits) return FALSE;
            cal_edit_field(e, 1);
            return TRUE;
        }
        /* a letter is for the name */
        e->field = CAL_LABEL;
        e->digits = 0;
    }
    if (g_utf8_strlen(e->name->str, -1) >= ALARM_NAME_MAX) return FALSE;
    g_string_append_len(e->name, buf, g_unichar_to_utf8(c, buf));
    return TRUE;
}

gboolean cal_edit_back(CalEdit *e)
{
    if (e->field != CAL_LABEL) {
        if (!e->digits) return FALSE;
        *(e->field == CAL_HOUR ? &e->hour : &e->minute) = 0;
        e->digits = 0;
        return TRUE;
    }
    if (!e->name->len) return FALSE;
    g_string_truncate(e->name, g_utf8_find_prev_char(
        e->name->str, e->name->str + e->name->len) - e->name->str);
    return TRUE;
}
