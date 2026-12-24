/* On what days an event is, when it is told of and what is typed for one: what
   openbox/agenda-plan.c works out without a clock or a screen. */

#undef G_DISABLE_ASSERT
#include "openbox/agenda-plan.h"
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

static AgendaEvent event(guint32 date, AgendaRepeat repeat)
{
    AgendaEvent e = { 1, date, 16 * 60, 17 * 60, repeat, 10, NULL, 0, 0 };
    return e;
}

static void test_days(void)
{
    AgendaEvent e = event(day(2026, 12, 24), AGENDA_NEVER);

    g_assert_true(agenda_on(&e, e.date));
    g_assert_false(agenda_on(&e, e.date - 1));
    g_assert_false(agenda_on(&e, e.date + 7));
    e.repeat = AGENDA_WEEK;
    g_assert_true(agenda_on(&e, e.date + 7));
    g_assert_false(agenda_on(&e, e.date + 6));
    g_assert_false(agenda_on(&e, e.date - 7));
    e = event(day(2026, 1, 31), AGENDA_MONTH);
    g_assert_true(agenda_on(&e, day(2026, 2, 28)));
    g_assert_true(agenda_on(&e, day(2026, 3, 31)));
    g_assert_true(agenda_on(&e, day(2026, 4, 30)));
    g_assert_true(agenda_on(&e, day(2028, 2, 29)));
    g_assert_false(agenda_on(&e, day(2028, 2, 28)));
    e = event(day(2024, 2, 29), AGENDA_YEAR);
    g_assert_true(agenda_on(&e, day(2025, 2, 28)));
    g_assert_true(agenda_on(&e, day(2028, 2, 29)));
    g_assert_false(agenda_on(&e, day(2028, 2, 28)));
    g_assert_false(agenda_on(&e, day(2025, 3, 1)));
}

/* The next and the last ones are what going day by day finds */
static void test_next(void)
{
    const guint32 dates[] = { day(2026, 1, 31), day(2024, 2, 29),
                              day(2026, 12, 31), day(2026, 6, 15) };
    guint i, r;

    for (i = 0; i < G_N_ELEMENTS(dates); ++i)
        for (r = 0; r < AGENDA_REPEATS; ++r) {
            const AgendaEvent e = event(dates[i], r);
            guint32 d, last = 0;
            gint n = 0;

            g_assert_cmpuint(agenda_next_day(&e, e.date - 400), ==, e.date);
            for (d = e.date - 40; d < e.date + 1500; ++d) {
                const guint32 next = agenda_next_day(&e, d);
                if (next == d) { last = d; ++n; }
                else g_assert_true(!next || next > d);
                g_assert_cmpuint(agenda_last_day(&e, d), ==, last);
                if (next) g_assert_true(agenda_on(&e, next));
            }
            g_assert_cmpint(n, ==, r == AGENDA_NEVER ? 1 :
                            r == AGENDA_WEEK ? 215 :
                            r == AGENDA_MONTH ? 50 : 5);
        }
}

static void test_reminders(void)
{
    AgendaEvent e = event(day(2026, 12, 24), AGENDA_NEVER);
    const gint64 t = AT(2026, 12, 24, 15, 50);

    g_assert_cmpint(agenda_wake(&e, t - 1), ==, t);
    g_assert_cmpint(agenda_wake(&e, t), ==, 0);
    g_assert_cmpuint(agenda_due(&e, t - 1), ==, 0);
    g_assert_cmpuint(agenda_due(&e, t), ==, e.date);
    e.from = 1;
    g_assert_cmpuint(agenda_due(&e, t + 40 * 86400), ==, e.date);
    e.from = t;
    g_assert_cmpuint(agenda_due(&e, t + 1), ==, 0);
    e.from = 0;
    e.remind = AGENDA_NO_REMINDER;
    g_assert_cmpuint(agenda_due(&e, t), ==, 0);
    g_assert_cmpint(agenda_wake(&e, t - 1), ==, 0);

    /* the day before, at the same hour, from a day it isn't on */
    e.remind = AGENDA_DAY;
    g_assert_cmpint(agenda_wake(&e, t - 40 * 86400), ==,
                    AT(2026, 12, 23, 16, 0));
    g_assert_cmpuint(agenda_due(&e, AT(2026, 12, 23, 16, 0)), ==, e.date);
    e.remind = 3 * AGENDA_DAY;
    g_assert_cmpuint(agenda_due(&e, AT(2026, 12, 21, 16, 0)), ==, e.date);
    g_assert_cmpuint(agenda_due(&e, AT(2026, 12, 21, 15, 59)), ==, 0);

    /* all day */
    e.start = e.end = AGENDA_ALL_DAY;
    e.remind = 0;
    g_assert_cmpint(agenda_wake(&e, t - 86400), ==, AT(2026, 12, 24, 9, 0));
    e.remind = AGENDA_DAY;
    g_assert_cmpint(agenda_wake(&e, t - 3 * 86400), ==,
                    AT(2026, 12, 23, 9, 0));
    g_assert_cmpint(agenda_over(&e, e.date), ==, AT(2026, 12, 25, 0, 0));
    e.start = e.end = 960;
    g_assert_cmpint(agenda_over(&e, e.date), ==, AT(2026, 12, 24, 17, 0));
    e.start = 1320;
    e.end = 60;
    g_assert_cmpint(agenda_over(&e, e.date), ==, AT(2026, 12, 25, 1, 0));

    /* made after its reminder's time it is told of when it begins */
    e = event(day(2026, 12, 24), AGENDA_NEVER);
    g_assert_cmpint(agenda_late(&e, t - 1), ==, 0);
    g_assert_cmpint(agenda_late(&e, t + 300), ==, t + 600);
    g_assert_cmpint(agenda_late(&e, t + 600), ==, 0);
    e.from = t + 300;
    e.late = t + 600;
    g_assert_cmpuint(agenda_due(&e, t + 599), ==, 0);
    g_assert_cmpint(agenda_wake(&e, t + 300), ==, t + 600);
    g_assert_cmpuint(agenda_due(&e, t + 600), ==, e.date);
    /* of one written by hand, only what isn't over */
    e.from = e.late = 0;
    g_assert_cmpuint(agenda_due(&e, t + 600), ==, e.date);
    g_assert_cmpuint(agenda_due(&e, t + 5000), ==, 0);

    /* just after midnight is told of the day before */
    e = event(day(2026, 12, 24), AGENDA_WEEK);
    e.start = e.end = 5;
    g_assert_cmpint(agenda_wake(&e, AT(2026, 12, 30, 23, 0)), ==,
                    AT(2026, 12, 30, 23, 55));
    g_assert_cmpuint(agenda_due(&e, AT(2026, 12, 30, 23, 56)), ==,
                     day(2026, 12, 31));
    /* only the last one */
    e.from = AT(2026, 12, 24, 0, 0);
    g_assert_cmpuint(agenda_due(&e, AT(2027, 2, 1, 0, 0)), ==,
                     day(2027, 1, 28));
}

/* Every one is told of once, also where the hour changes at midnight */
static void test_told_once(void)
{
    const gchar *zones[] = { "America/Santiago", "Europe/Madrid", "UTC" };
    const gint reminds[] = { 0, 10, 60, AGENDA_DAY };
    guint z, k;

    for (z = 0; z < G_N_ELEMENTS(zones); ++z)
        for (k = 0; k < G_N_ELEMENTS(reminds); ++k) {
            AgendaEvent e;
            gint64 now, end;
            gint told = 0;

            zone(zones[z]);
            e = event(day(2026, 8, 1), AGENDA_WEEK);
            e.start = e.end = 20;
            e.remind = reminds[k];
            end = AT(2027, 7, 1, 0, 0);
            for (now = e.from = AT(2026, 7, 20, 0, 0); now < end; now += 3600)
                if (agenda_due(&e, now)) { ++told; e.from = now; }
            g_assert_cmpint(told, ==, 48);
        }
    zone("America/Santiago");
}

static void test_words(void)
{
    AgendaEvent e = event(day(2026, 12, 24), AGENDA_NEVER);
    struct { gint start, end; const gchar *is; } w[] = {
        { 960, 1020, "16:00\xe2\x80\x93""17:00" }, { 5, 5, "00:05" },
        { 1320, 60, "22:00\xe2\x80\x93""01:00" }, { -1, -1, "All day" } };
    struct { gint remind; gboolean all; const gchar *is; } r[] = {
        { -1, FALSE, "No reminder" }, { 0, FALSE, "Reminder at the time" },
        { 10, FALSE, "Reminder 10 min before" },
        { 60, FALSE, "Reminder 1 hour before" },
        { 120, FALSE, "Reminder 2 hours before" },
        { 1440, FALSE, "Reminder 1 day before" },
        { 0, TRUE, "Reminder that day at 9:00" },
        { 1440, TRUE, "Reminder the day before at 9:00" } };
    guint i;
    gchar *s;

    for (i = 0; i < G_N_ELEMENTS(w); ++i) {
        e.start = w[i].start;
        e.end = w[i].end;
        s = agenda_hours(&e);
        g_assert_cmpstr(s, ==, w[i].is);
        g_free(s);
    }
    for (i = 0; i < G_N_ELEMENTS(r); ++i) {
        s = agenda_remind_text(r[i].remind, r[i].all);
        g_assert_cmpstr(s, ==, r[i].is);
        g_free(s);
    }
    g_assert_cmpstr(agenda_repeat_text(AGENDA_YEAR), ==, "Every year");
}

static void type(AgendaEdit *e, const gchar *s)
{
    for (; *s; s = g_utf8_next_char(s))
        agenda_edit_type(e, g_utf8_get_char(s));
}

static void test_typing(void)
{
    const guint32 d = day(2026, 12, 24);
    AgendaEdit e;
    AgendaEvent to;
    guint i;

    /* the next o'clock, today; the morning, another day */
    agenda_edit_new(&e, d, AT(2026, 12, 24, 15, 20));
    g_assert_cmpint(e.start, ==, 960);
    agenda_edit_clear(&e);
    agenda_edit_new(&e, d, AT(2026, 12, 24, 23, 20));
    g_assert_cmpint(e.start, ==, 0);
    g_assert_cmpuint(e.date, ==, d + 1);
    agenda_edit_clear(&e);
    agenda_edit_new(&e, d, AT(2026, 12, 22, 23, 20));
    g_assert_cmpint(e.start, ==, 540);
    g_assert_cmpint(e.end, ==, 600);

    type(&e, "Caf\xc3\xa9 2");
    g_assert_cmpstr(e.name->str, ==, "Caf\xc3\xa9 2");
    agenda_edit_field(&e, 1);
    type(&e, "1630");
    /* it lasts the same */
    g_assert_cmpint(e.start, ==, 990);
    g_assert_cmpint(e.end, ==, 1050);
    type(&e, "18:5");
    g_assert_cmpint(e.end, ==, 18 * 60 + 5);
    g_assert_cmpint(e.start, ==, 990);
    type(&e, "x");
    g_assert_cmpstr(e.name->str, ==, "Caf\xc3\xa9 2x");
    g_assert_true(agenda_edit_back(&e));
    agenda_edit_result(&e, &to);
    g_assert_cmpint(to.start, ==, 990);
    g_assert_cmpint(to.end, ==, 1085);
    g_assert_cmpint(to.remind, ==, 10);
    g_assert_cmpstr(to.name, ==, "Caf\xc3\xa9 2");

    /* a start past the end's midnight takes it along */
    agenda_edit_step(&e, AGENDA_END_HOUR, 0);
    e.start = 23 * 60; e.end = 23 * 60 + 30;
    agenda_edit_step(&e, AGENDA_HOUR, 1);
    g_assert_cmpint(e.start, ==, 0);
    g_assert_cmpint(e.end, ==, 30);
    agenda_edit_step(&e, AGENDA_END_MINUTE, 5);
    g_assert_cmpint(e.end, ==, 35);

    /* all day keeps no time, and another reminder while none was chosen */
    agenda_edit_all_day(&e, TRUE);
    g_assert_cmpint(e.remind, ==, AGENDA_NO_REMINDER);
    agenda_edit_result(&e, &to);
    g_assert_cmpint(to.start, ==, AGENDA_ALL_DAY);
    agenda_edit_field(&e, 1);
    g_assert_cmpint(e.field, ==, AGENDA_NAME);
    agenda_edit_all_day(&e, FALSE);
    g_assert_cmpint(e.remind, ==, 10);
    g_assert_cmpint(e.end, ==, 35);
    agenda_edit_remind(&e, 1);
    g_assert_cmpint(e.remind, ==, 60);
    agenda_edit_all_day(&e, TRUE);
    g_assert_cmpint(e.remind, ==, 0);
    agenda_edit_clear(&e);

    /* around the usual reminders, from one that isn't */
    memset(&e, 0, sizeof e);
    e.remind = 30;
    agenda_edit_remind(&e, 1);
    g_assert_cmpint(e.remind, ==, 60);
    e.remind = 30;
    agenda_edit_remind(&e, -1);
    g_assert_cmpint(e.remind, ==, 10);
    e.remind = AGENDA_DAY;
    agenda_edit_remind(&e, 1);
    g_assert_cmpint(e.remind, ==, AGENDA_NO_REMINDER);
    agenda_edit_remind(&e, -1);
    g_assert_cmpint(e.remind, ==, AGENDA_DAY);
    agenda_edit_repeat(&e, -1);
    g_assert_cmpint(e.repeat, ==, AGENDA_YEAR);
    agenda_edit_repeat(&e, 1);
    g_assert_cmpint(e.repeat, ==, AGENDA_NEVER);
    e.date = day(1900, 1, 1);
    agenda_edit_day(&e, -1);
    g_assert_cmpuint(e.date, ==, day(1900, 1, 1));
    agenda_edit_day(&e, 1);
    g_assert_cmpuint(e.date, ==, day(1900, 1, 2));
    /* the first month there is shows days of the one before */
    agenda_edit_new(&e, day(1899, 12, 31), AT(2026, 12, 24, 9, 0));
    g_assert_cmpuint(e.date, ==, day(2026, 12, 24));
    agenda_edit_clear(&e);

    e.name = g_string_new(NULL);
    for (i = 0; i < 200; ++i) agenda_edit_type(&e, 0xf1);
    g_assert_cmpint(g_utf8_strlen(e.name->str, -1), ==, ALARM_NAME_MAX);
    agenda_edit_clear(&e);
}

static void test_order(void)
{
    AgendaEvent a = event(1, 0), b = event(1, 0);

    b.id = 2;
    g_assert_cmpint(agenda_compare(&a, &b), <, 0);
    a.start = 970;
    g_assert_cmpint(agenda_compare(&a, &b), >, 0);
    a.start = AGENDA_ALL_DAY;
    g_assert_cmpint(agenda_compare(&a, &b), <, 0);
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "C.UTF-8");
    zone("America/Santiago");
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/agenda/days", test_days);
    g_test_add_func("/agenda/next", test_next);
    g_test_add_func("/agenda/reminders", test_reminders);
    g_test_add_func("/agenda/told-once", test_told_once);
    g_test_add_func("/agenda/words", test_words);
    g_test_add_func("/agenda/typing", test_typing);
    g_test_add_func("/agenda/order", test_order);
    return g_test_run();
}
