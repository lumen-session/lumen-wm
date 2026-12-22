/* Drives openbox/bluetooth.c for tests/shelf/bluetooth-client.sh: writes what
   it knows, a line each time it changes, and takes commands on its input:
   use NAME, power on|off, search, end, yes, answer CODE, reject, restart, quit */

#include "openbox/bluetooth.h"
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

static GMainLoop *loop;
static gboolean inside;

static void show(void)
{
    static const gchar *busy[] = { "", "connecting", "disconnecting",
                                   "pairing" };
    guint i;

    if (inside) printf("REENTERED ");
    printf("present=%d powered=%d switching=%d searching=%d connected=%u "
           "error=%s", bluetooth_present(), bluetooth_powered(),
           bluetooth_switching(), bluetooth_searching(), bluetooth_connected(),
           bluetooth_error() ? bluetooth_error() : "-");
    for (i = 0; i < bluetooth_count(); ++i) {
        const ObBtDevice *d = bluetooth_nth(i);
        printf(" [%s%s%s %d %s%s%s]", d->label, d->paired ? " paired" : " new",
               d->connected ? " connected" : "", d->battery, busy[d->busy],
               d->error ? "!" : "", d->error ? d->error : "");
    }
    if (bluetooth_question()) {
        static const gchar *ask[] = { "confirm", "allow", "digits", "pin",
                                      "show", "service" };
        const ObBtQuestion *q = bluetooth_question();
        printf(" ask=%s:%s:%s:%u:%s", ask[q->kind], q->label, q->code,
               q->entered, q->ours ? "ours" : "theirs");
    }
    printf("\n");
    fflush(stdout);
}

static gboolean command(GIOChannel *c, GIOCondition cond, gpointer data)
{
    gchar *l = NULL;
    guint i;

    if (g_io_channel_read_line(c, &l, NULL, NULL, NULL) !=
        G_IO_STATUS_NORMAL) { g_main_loop_quit(loop); return FALSE; }
    g_strstrip(l);
    inside = TRUE;
    if (g_str_has_prefix(l, "use "))
        for (i = 0; i < bluetooth_count(); ++i) {
            const ObBtDevice *d = bluetooth_nth(i);
            if (strcmp(d->label, l + 4)) continue;
            bluetooth_use(d->path);
            break;
        }
    else if (!strcmp(l, "power on")) bluetooth_set_powered(TRUE);
    else if (!strcmp(l, "power off")) bluetooth_set_powered(FALSE);
    else if (!strcmp(l, "search")) bluetooth_search();
    else if (!strcmp(l, "end")) bluetooth_search_end();
    else if (!strcmp(l, "reject")) bluetooth_answer(NULL);
    else if (!strcmp(l, "yes")) bluetooth_answer("");
    else if (g_str_has_prefix(l, "answer ")) bluetooth_answer(l + 7);
    else if (!strcmp(l, "restart")) {
        bluetooth_shutdown();
        bluetooth_startup(show);
    } else if (!strcmp(l, "quit")) g_main_loop_quit(loop);
    inside = FALSE;
    g_free(l);
    return TRUE;
}

int main(void)
{
    loop = g_main_loop_new(NULL, FALSE);
    g_io_add_watch(g_io_channel_unix_new(0), G_IO_IN | G_IO_HUP, command, NULL);
    bluetooth_startup(show);
    g_main_loop_run(loop);
    bluetooth_shutdown();
    g_main_loop_unref(loop);
    printf("bye\n");
    return 0;
}
