/* Drives openbox/network.c for tests/shelf/network-client.sh: writes what it
   knows, a line each time it changes, and takes commands on its input:
   use NAME [PASSWORD], power on|off, search, end, restart, quit */

#include "openbox/network.h"
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

static GMainLoop *loop;
static gboolean inside;

static void show(void)
{
    static const gchar *busy[] = { "", " connecting", " disconnecting" };
    static const gchar *kind[] = { "open", "wep", "password", "setup" };
    guint i;

    if (inside) printf("REENTERED ");
    printf("here=%d present=%d powered=%d switching=%d searching=%d "
           "connected=%s error=%s", network_here(), network_present(),
           network_powered(), network_switching(), network_searching(),
           network_connected() ? network_connected()->label : "-",
           network_error() ? network_error() : "-");
    for (i = 0; i < network_count(); ++i) {
        const ObNetwork *n = network_nth(i);
        g_assert(network_find(n->key) == n);
        printf(" [%s %u %s%s%s%s%s%s%s]", n->label, n->strength,
               kind[n->security], n->saved ? " saved" : "",
               n->connected ? " connected" : "", n->asks ? " asks" : "",
               busy[n->busy], n->error ? " !" : "", n->error ? n->error : "");
    }
    printf("\n");
    fflush(stdout);
}

static gboolean command(GIOChannel *c, GIOCondition cond, gpointer data)
{
    gchar *l = NULL, **w;
    guint i;

    if (g_io_channel_read_line(c, &l, NULL, NULL, NULL) !=
        G_IO_STATUS_NORMAL) { g_main_loop_quit(loop); return FALSE; }
    w = g_strsplit(g_strstrip(l), " ", 3);
    inside = TRUE;
    if (!strcmp(w[0], "use")) {
        if (w[1] && w[2] && !strcmp(w[2], "\"\"")) *w[2] = 0;
        gboolean ok = FALSE;
        for (i = 0; i < network_count(); ++i)
            if (!strcmp(network_nth(i)->label, w[1])) {
                ok = network_use(network_nth(i)->key, w[2]);
                break;
            }
        if (!ok) { printf("refused %s\n", w[1]); inside = FALSE; show(); }
    }
    else if (!strcmp(l, "power on")) network_set_powered(TRUE);
    else if (!strcmp(l, "power off")) network_set_powered(FALSE);
    else if (!strcmp(l, "search")) network_search(TRUE);
    else if (!strcmp(l, "end")) network_search(FALSE);
    else if (!strcmp(l, "restart")) {
        network_shutdown();
        network_startup(show);
    } else if (!strcmp(l, "quit")) g_main_loop_quit(loop);
    inside = FALSE;
    g_strfreev(w);
    g_free(l);
    return TRUE;
}

int main(void)
{
    loop = g_main_loop_new(NULL, FALSE);
    g_io_add_watch(g_io_channel_unix_new(0), G_IO_IN | G_IO_HUP, command, NULL);
    network_startup(show);
    g_main_loop_run(loop);
    network_shutdown();
    g_main_loop_unref(loop);
    printf("bye\n");
    return 0;
}
