/* Drives openbox/agenda.c for tests/shelf/agenda-client.sh, with a clock of its
   own: writes the events of its first day, a line each time they change, and
   takes commands on its input: now SECONDS (from the start of that day), set
   NAME|0 START END REPEAT REMIND DAY [NAME], del NAME, restart, die, quit. The
   times are in minutes, or -1; DAY counts from the first one, a Tuesday. */

#include "openbox/agenda.h"
#include "openbox/alarms.h"
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static GMainLoop *loop;
static gint64 zero, ahead, since;
static guint32 today;

gint64 test_clock(void);
gint64 test_clock(void)
{
    return zero + ahead + g_get_monotonic_time() - since;
}

static void show(void)
{
    guint i;

    printf("%s:", agenda_problem() ? agenda_problem() : "well");
    for (i = 0; i < agenda_count(today); ++i) {
        const AgendaEvent *e = agenda_nth(today, i);
        gchar *h = agenda_hours(e);
        g_assert_true(agenda_find(e->id) == e);
        printf(" [%s %s]", e->name ? e->name : "-", h);
        g_free(h);
    }
    g_assert_null(agenda_nth(today, i));
    printf("\n");
    fflush(stdout);
}

/* On any day up to a week from the first */
static guint named(const gchar *name)
{
    guint d, i;

    for (d = 0; d < 8; ++d)
        for (i = 0; i < agenda_count(today + d); ++i)
            if (!g_strcmp0(agenda_nth(today + d, i)->name, name))
                return agenda_nth(today + d, i)->id;
    return 0;
}

static gboolean command(GIOChannel *c, GIOCondition cond, gpointer data)
{
    gchar *l = NULL, **w;

    if (g_io_channel_read_line(c, &l, NULL, NULL, NULL) != G_IO_STATUS_NORMAL) {
        g_main_loop_quit(loop);
        return FALSE;
    }
    w = g_strsplit(g_strchomp(l), " ", 8);
    if (!strcmp(w[0], "now")) {
        ahead = g_ascii_strtoll(w[1], NULL, 10) * G_USEC_PER_SEC;
        since = g_get_monotonic_time();
    } else if (!strcmp(w[0], "set")) {
        AgendaEvent e = { 0 };
        e.id = strcmp(w[1], "0") ? named(w[1]) : 0;
        e.start = atoi(w[2]);
        e.end = atoi(w[3]);
        e.repeat = atoi(w[4]);
        e.remind = atoi(w[5]);
        e.date = today + atoi(w[6]);
        e.name = w[7];
        agenda_set(&e);
    } else if (!strcmp(w[0], "del")) agenda_remove(named(w[1]));
    else if (!strcmp(w[0], "restart")) {
        agenda_shutdown();
        g_assert_cmpuint(agenda_count(today), ==, 0);
        agenda_startup(show, TRUE);
        show();
    } else if (!strcmp(w[0], "die")) _exit(0);
    else if (!strcmp(w[0], "quit")) g_main_loop_quit(loop);
    g_strfreev(w);
    g_free(l);
    return TRUE;
}

int main(void)
{
    GIOChannel *in = g_io_channel_unix_new(0);
    GDate d;

    setlocale(LC_ALL, "");
    g_date_clear(&d, 1);
    g_date_set_dmy(&d, 22, 12, 2026);
    today = g_date_get_julian(&d);
    zero = alarm_time(today, 0, 0) * G_USEC_PER_SEC;
    since = g_get_monotonic_time();
    if (g_getenv("NOW"))
        ahead = g_ascii_strtoll(g_getenv("NOW"), NULL, 10) * G_USEC_PER_SEC;
    loop = g_main_loop_new(NULL, FALSE);
    g_io_add_watch(in, G_IO_IN | G_IO_HUP, command, NULL);
    agenda_startup(show, TRUE);
    show();
    g_main_loop_run(loop);
    agenda_shutdown();
    g_main_loop_unref(loop);
    return 0;
}
