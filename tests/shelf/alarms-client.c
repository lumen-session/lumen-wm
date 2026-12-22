/* Drives openbox/alarms.c for tests/shelf/alarms-client.sh, with a clock of its
   own: writes what it knows, a line each time it changes, and takes commands on
   its input: now SECONDS (from the start of its day), set ID HH:MM DAYS DAY
   [NAME], on|off|del|snooze|stop NAME, restart, die, quit. DAY counts from the
   first one, a Tuesday. */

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

    printf("%s:", alarms_problem() ? alarms_problem() : "well");
    for (i = 0; i < alarms_count(); ++i) {
        const ObAlarm *a = alarms_nth(i);
        gchar *w = alarm_when(a, today);
        g_assert_true(alarms_find(a->id) == a);
        printf(" [%s %02d:%02d %s%s%s%s]", a->name ? a->name : "-", a->hour,
               a->minute, w, a->on ? " on" : " off",
               a->snooze ? " snoozed" : "", a->ringing ? " ringing" : "");
        g_free(w);
    }
    printf("\n");
    fflush(stdout);
}

static guint named(const gchar *name)
{
    guint i;

    for (i = 0; i < alarms_count(); ++i)
        if (!g_strcmp0(alarms_nth(i)->name, name)) return alarms_nth(i)->id;
    return 0;
}

static gboolean command(GIOChannel *c, GIOCondition cond, gpointer data)
{
    gchar *l = NULL, **w;
    gint h, m;

    if (g_io_channel_read_line(c, &l, NULL, NULL, NULL) != G_IO_STATUS_NORMAL) {
        g_main_loop_quit(loop);
        return FALSE;
    }
    w = g_strsplit(g_strchomp(l), " ", 6);
    if (!strcmp(w[0], "now")) {
        ahead = g_ascii_strtoll(w[1], NULL, 10) * G_USEC_PER_SEC;
        since = g_get_monotonic_time();
        alarms_stop(0);         /* it looks at the clock */
    } else if (!strcmp(w[0], "set")) {
        sscanf(w[2], "%d:%d", &h, &m);
        alarms_set(strcmp(w[1], "0") ? named(w[1]) : 0, h, m,
                   strtol(w[3], NULL, 0), today + atoi(w[4]), w[5]);
    } else if (!strcmp(w[0], "on") || !strcmp(w[0], "off"))
        alarms_switch(named(w[1]), w[0][1] == 'n');
    else if (!strcmp(w[0], "del")) alarms_remove(named(w[1]));
    else if (!strcmp(w[0], "snooze")) alarms_snooze(named(w[1]));
    else if (!strcmp(w[0], "stop")) alarms_stop(named(w[1]));
    else if (!strcmp(w[0], "restart")) {
        alarms_shutdown();
        g_assert_cmpuint(alarms_count(), ==, 0);
        alarms_startup(show, TRUE);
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
    alarms_startup(show, TRUE);
    show();
    g_main_loop_run(loop);
    alarms_shutdown();
    g_main_loop_unref(loop);
    return 0;
}
