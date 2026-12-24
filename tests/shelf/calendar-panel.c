/* When an alarm rings, what is said of it, the month and what is typed: what
   openbox/calendar-panel.c works out without a clock or a screen. */

#undef G_DISABLE_ASSERT
#include "openbox/calendar-panel.h"
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static guint32 day(gint y, gint m, gint d)
{
    GDate g;
    g_date_clear(&g, 1);
    g_date_set_dmy(&g, d, m, y);
    return g_date_get_julian(&g);
}
#define AT(y, m, d, h, mi) alarm_time(day(y, m, d), h, mi)

static void zone(const gchar *tz) { g_setenv("TZ", tz, TRUE); tzset(); }

static void test_once(void)
{
    ObAlarm a = { 1, 7, 30, 0, day(2026, 12, 24), TRUE, NULL, 0, 0, FALSE };
    const gint64 t = AT(2026, 12, 24, 7, 30);

    a.from = t - 9000;
    g_assert_cmpint(alarm_due(&a, t - 1), ==, 0);
    g_assert_cmpint(alarm_wake(&a, t - 1), ==, t);
    g_assert_cmpint(alarm_due(&a, t), ==, t);
    g_assert_cmpint(alarm_due(&a, t + 90000), ==, t);
    g_assert_cmpint(alarm_wake(&a, t), ==, 0);
    a.from = t;
    g_assert_cmpint(alarm_due(&a, t), ==, 0);
    a.from = 0;
    a.on = FALSE;
    g_assert_cmpint(alarm_due(&a, t), ==, 0);
    a.snooze = t + 600;
    g_assert_cmpint(alarm_due(&a, t + 599), ==, 0);
    g_assert_cmpint(alarm_wake(&a, t), ==, t + 600);
    g_assert_cmpint(alarm_due(&a, t + 600), ==, t + 600);
    g_assert_true(alarm_armed(&a));
}

static void test_weekly(void)
{
    /* Monday to Friday; the 25th of December of 2026 is a Friday */
    ObAlarm a = { 1, 7, 30, 0x1f, 0, TRUE, NULL, 0, 0, FALSE };
    const gint64 fri = AT(2026, 12, 25, 7, 30), mon = AT(2026, 12, 28, 7, 30);

    g_assert_cmpint(cal_weekday(day(2026, 12, 25)), ==, 4);
    g_assert_cmpint(alarm_next(&a, fri - 1), ==, fri);
    g_assert_cmpint(alarm_next(&a, fri), ==, mon);
    g_assert_cmpint(alarm_last(&a, mon - 1), ==, fri);
    g_assert_cmpint(alarm_last(&a, mon), ==, mon);
    a.days = 1 << 4;            /* a week apart, both ways */
    g_assert_cmpint(alarm_next(&a, fri), ==, AT(2027, 1, 1, 7, 30));
    g_assert_cmpint(alarm_last(&a, fri - 1), ==, AT(2026, 12, 18, 7, 30));
}

/* Where the hour changes at midnight, and at two or three */
static void test_hour_changes(void)
{
    ObAlarm a = { 1, 0, 30, ALARM_EVERY_DAY, 0, TRUE, NULL, 0, 0, FALSE };
    const gchar *zones[] = { "America/Santiago", "Europe/Madrid",
                             "America/New_York", "UTC" };
    guint z, h;

    for (z = 0; z < G_N_ELEMENTS(zones); ++z)
        for (h = 0; h < 5; ++h) {
            gint64 t = 0, was;
            guint32 on;
            gint n = 0;

            zone(zones[z]);
            a.hour = h;
            t = AT(2025, 12, 31, 12, 0);
            for (;;) {
                was = t;
                t = alarm_next(&a, t);
                g_assert_cmpint(t, >, was);
                g_assert_cmpint(alarm_last(&a, t), ==, t);
                if (n) g_assert_cmpint(ABS(t - was - 86400), <=, 3600);
                on = alarm_day(t);
                if (on > day(2026, 12, 31)) break;
                ++n;
            }
            g_assert_cmpint(n, ==, 365);
        }
    zone("America/Santiago");
}

/* The answer for an hour that is twice doesn't depend on the last question */
static void test_twice(void)
{
    ObAlarm a = { 1, 23, 30, ALARM_EVERY_DAY, 0, TRUE, NULL, 0, 0, FALSE, 0 };
    const guint32 d = day(2027, 4, 3);
    gint64 t, first;
    gint rings = 0;

    alarm_time(d - 60, 12, 0);
    first = alarm_time(d, 23, 30);
    alarm_time(d + 60, 12, 0);
    g_assert_cmpint(alarm_time(d, 23, 30), ==, first);
    g_assert_cmpint(first, ==, 1806805800);
    a.from = alarm_time(d, 12, 0);
    for (t = a.from; t < alarm_time(d + 1, 12, 0); t += 30) {
        alarm_time(d + 60, 12, 0);
        if (alarm_due(&a, t)) { ++rings; a.from = t; }
    }
    g_assert_cmpint(rings, ==, 1);
    /* one that isn't there is after it */
    g_assert_cmpint(alarm_time(day(2027, 9, 5), 0, 30), ==,
                    alarm_time(day(2027, 9, 5), 1, 30));
}

static void test_words(void)
{
    ObAlarm a = { 1, 7, 30, 0x1f, 0, TRUE, NULL, 0, 0, FALSE };
    const guint32 today = day(2026, 12, 22);
    struct { guint days; guint32 date; const gchar *is; } w[] = {
        { 0x1f, 0, "Mon\xe2\x80\x93""Fri" }, { 0x7f, 0, "Every day" },
        { 0x60, 0, "Sat, Sun" }, { 0x15, 0, "Mon, Wed, Fri" },
        { 0x02, 0, "Tue" }, { 0, 0, "Today" }, { 0, 1, "Tomorrow" },
        { 0, 2, "Thu 24 Dec" }, { 0, 10, "Fri 1 Jan 2027" } };
    guint i;
    gchar *s;

    for (i = 0; i < G_N_ELEMENTS(w); ++i) {
        a.days = w[i].days;
        a.date = today + w[i].date;
        s = alarm_when(&a, today);
        g_assert_cmpstr(s, ==, w[i].is);
        g_free(s);
    }
    s = cal_title(2026, 12);
    g_assert_cmpstr(s, ==, "December 2026");
    g_free(s);
    s = cal_day_name(6);
    g_assert_cmpstr(s, ==, "Su");
    g_free(s);
}

static void test_month(void)
{
    gint y = 2026, m = 12, i, k;

    /* it starts on a Tuesday */
    g_assert_cmpuint(cal_first(2026, 12, 0), ==, day(2026, 11, 30));
    g_assert_cmpuint(cal_first(2026, 12, 6), ==, day(2026, 11, 29));
    /* one that starts with the week, and the whole month is always there */
    g_assert_cmpuint(cal_first(2026, 6, 0), ==, day(2026, 6, 1));
    for (i = 0; i < 1200; ++i) {
        for (k = 0; k < 7; ++k) {
            const guint32 f = cal_first(y, m, k), one = day(y, m, 1);
            gint ny = y, nm = m;
            cal_step(&ny, &nm, 1);
            g_assert_cmpint(cal_weekday(f), ==, k);
            g_assert_cmpuint(f, <=, one);
            g_assert_cmpuint(one - f, <, 7);
            g_assert_cmpuint(f + CAL_WEEKS * 7, >=, day(ny, nm, 1));
        }
        cal_step(&y, &m, 1);
    }
    g_assert_cmpint(y, ==, 2126);
    cal_step(&y, &m, -1300000);
    g_assert_cmpint(y, ==, 1900);
    cal_step(&y, &m, 1300000);
    g_assert_cmpint(y, ==, 9999);
    g_assert_true(g_date_valid_dmy(1, m, y));
}

static void test_marks(void)
{
    ObAlarm a = { 1, 7, 30, 0x1f, 0, TRUE, NULL, 0, 0, FALSE };
    const guint32 today = day(2026, 12, 22);

    g_assert_cmpint(cal_mark(&a, today, today), ==, 1);
    g_assert_cmpint(cal_mark(&a, today - 1, today), ==, 0);
    g_assert_cmpint(cal_mark(&a, day(2026, 12, 26), today), ==, 0);
    a.days = 0;
    a.date = today + 2;
    g_assert_cmpint(cal_mark(&a, today + 2, today), ==, 2);
    g_assert_cmpint(cal_mark(&a, today + 1, today), ==, 0);
    a.on = FALSE;
    g_assert_cmpint(cal_mark(&a, today + 2, today), ==, 0);
}

static void test_rows(void)
{
    CalRow r[CAL_ROWS_MAX];
    CalView v = { FALSE, 0, 0, 0, FALSE, FALSE, 0, 0 };
    guint a, ringing, first;
    gint h, n, i, max, alarms;

    for (max = 100; max < 1000; max += 50)
        for (a = 0; a < 9; ++a)
            for (ringing = 0; ringing <= a; ++ringing)
                for (first = 0; first < 12; ++first) {
                    v.alarms = a; v.ringing = ringing; v.first = first;
                    n = cal_rows(r, &v, max, &h);
                    g_assert_cmpint(n, <=, CAL_ROWS_MAX);
                    g_assert_cmpint(r[n - 1].type, ==, CAL_ROW_NEW);
                    g_assert_cmpint(r[n - 1].y + r[n - 1].h + CAL_PANEL_PAD,
                                    ==, h);
                    for (i = 1, alarms = 0; i < n; ++i) {
                        g_assert_cmpint(r[i].y, ==, r[i - 1].y + r[i - 1].h);
                        if (r[i].type != CAL_ROW_ALARM) continue;
                        ++alarms;
                        g_assert_cmpint(r[i].n, <, a);
                        g_assert_cmpint(r[i + 1].type == CAL_ROW_RING, ==,
                                        r[i].n < (gint)ringing);
                    }
                    g_assert_cmpint(alarms, >=, MIN(a, 1));
                    if (max > 800) g_assert_cmpint(h, <=, max);
                    /* the wheel gets to the last one, and leaves no room */
                    if (first >= a && a)
                        g_assert_cmpint(r[n - 2].n, ==, a - 1);
                }
    /* the events take the same room however many the day has */
    for (max = 100; max < 1000; max += 50)
        for (a = 0; a < 5; ++a) {
            gint empty, slots = 0;
            guint k;
            v.alarms = a; v.ringing = 0; v.first = 0;
            v.events = 0;
            cal_rows(r, &v, max, &empty);
            for (k = 0; k < 9; ++k)
                for (first = 0; first < 10; ++first) {
                    gint shown = 0, last = -1;
                    v.events = k; v.first_event = first;
                    n = cal_rows(r, &v, max, &h);
                    g_assert_cmpint(h, ==, empty);
                    for (i = 0, slots = 0; i < n; ++i) {
                        slots += r[i].type == CAL_ROW_EVENT ||
                            r[i].type == CAL_ROW_FREE;
                        if (r[i].type != CAL_ROW_EVENT) continue;
                        ++shown;
                        last = r[i].n;
                    }
                    g_assert_cmpint(slots, >=, 1);
                    g_assert_cmpint(shown, ==, MIN((gint)k, slots));
                    if (first >= k && k) g_assert_cmpint(last, ==, k - 1);
                }
            /* a screen of 768 has room for all, with an alarm or two */
            if (max >= 650 && a < 3) {
                g_assert_cmpint(h, <=, max);
                g_assert_cmpint(slots, ==, CAL_EVENTS);
            }
        }
    /* nor does one that rings put it out of a low one */
    v.events = v.first_event = 0;
    v.alarms = v.ringing = 1;
    for (max = 520; max < 700; max += 10) {
        cal_rows(r, &v, max, &h);
        g_assert_cmpint(h, <=, max);
    }
    v.planning = TRUE;
    n = cal_rows(r, &v, 700, &h);
    g_assert_cmpint(r[n - 1].type, ==, CAL_ROW_EV_BUTTONS);
    g_assert_cmpint(cal_row_at(r, n, r[4].y)->type, ==, CAL_ROW_EV_TIME);
    v.planning = FALSE;
    v.editing = TRUE;
    n = cal_rows(r, &v, 700, &h);
    g_assert_cmpint(cal_row_at(r, n, r[1].y)->type, ==, CAL_ROW_TIME);
    g_assert_null(cal_row_at(r, n, h));
}

static void type(CalEdit *e, const gchar *s)
{
    for (; *s; s = g_utf8_next_char(s)) cal_edit_type(e, g_utf8_get_char(s));
}

static void test_typing(void)
{
    struct { const gchar *typed; gint h, m; const gchar *name; } t[] = {
        { "0730Gym", 7, 30, "Gym" }, { "730Gym 2", 7, 30, "Gym 2" },
        { "7:5", 7, 5, "" }, { "2359", 23, 59, "" }, { "12", 12, 0, "" },
        { "25", 2, 0, "" }, { "9", 9, 0, "" }, { "Caf\xc3\xa9", 12, 0, "Caf\xc3\xa9" },
        { "18:00 de", 18, 0, " de" } };
    CalEdit e;
    guint i;

    for (i = 0; i < G_N_ELEMENTS(t); ++i) {
        memset(&e, 0, sizeof e);
        e.hour = 12;
        e.name = g_string_new(NULL);
        type(&e, t[i].typed);
        g_assert_cmpint(e.hour, ==, t[i].h);
        g_assert_cmpint(e.minute, ==, t[i].m);
        g_assert_cmpstr(e.name->str, ==, t[i].name);
        g_string_free(e.name, TRUE);
    }
    memset(&e, 0, sizeof e);
    e.name = g_string_new("a\xc3\xb1");
    e.field = CAL_LABEL;
    g_assert_true(cal_edit_back(&e));
    g_assert_cmpstr(e.name->str, ==, "a");
    for (i = 0; i < 200; ++i) cal_edit_type(&e, 0xf1);
    g_assert_cmpint(g_utf8_strlen(e.name->str, -1), ==, ALARM_NAME_MAX);
    g_assert_false(cal_edit_type(&e, 7));
    g_string_free(e.name, TRUE);
}

static void test_steps(void)
{
    struct { gint from, by, to; } s[] = {
        { 30, 5, 35 }, { 32, 5, 35 }, { 32, -5, 30 }, { 30, -5, 25 },
        { 58, 5, 0 }, { 0, -5, 55 }, { 59, 1, 0 }, { 0, -1, 59 } };
    CalEdit e = { 0 };
    const guint32 today = day(2026, 12, 22);
    const gint64 now = alarm_time(today, 12, 0);
    guint i;

    for (i = 0; i < G_N_ELEMENTS(s); ++i) {
        e.minute = s[i].from;
        cal_edit_step(&e, CAL_MINUTE, s[i].by);
        g_assert_cmpint(e.minute, ==, s[i].to);
    }
    e.hour = 0;
    cal_edit_step(&e, CAL_HOUR, -1);
    g_assert_cmpint(e.hour, ==, 23);

    /* a time that is past today is for tomorrow */
    e.date = today; e.hour = 11; e.minute = 0;
    g_assert_cmpuint(cal_edit_day(&e, now), ==, today + 1);
    cal_edit_day_step(&e, now, -1);
    g_assert_cmpuint(cal_edit_day(&e, now), ==, today + 1);
    cal_edit_day_step(&e, now, 1);
    g_assert_cmpuint(cal_edit_day(&e, now), ==, today + 2);
    cal_edit_day_step(&e, now, -1);
    g_assert_cmpuint(cal_edit_day(&e, now), ==, today + 1);
    e.hour = 13;
    cal_edit_day_step(&e, now, -1);
    g_assert_cmpuint(cal_edit_day(&e, now), ==, today);
    e.date = 0;
    g_assert_cmpuint(cal_edit_day(&e, now), ==, today);
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "C.UTF-8");
    zone("America/Santiago");
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/calendar/once", test_once);
    g_test_add_func("/calendar/weekly", test_weekly);
    g_test_add_func("/calendar/hour-changes", test_hour_changes);
    g_test_add_func("/calendar/twice", test_twice);
    g_test_add_func("/calendar/words", test_words);
    g_test_add_func("/calendar/month", test_month);
    g_test_add_func("/calendar/marks", test_marks);
    g_test_add_func("/calendar/rows", test_rows);
    g_test_add_func("/calendar/typing", test_typing);
    g_test_add_func("/calendar/steps", test_steps);
    return g_test_run();
}
