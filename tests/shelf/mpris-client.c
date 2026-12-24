/* openbox/mpris.c alone, for tests/shelf/mpris-client.sh: told what to do on
   its standard input, it prints what it knows whenever that changes. */
#include "openbox/mpris.h"
#include <stdio.h>
#include <string.h>

static void say(void)
{
    const MprisNow *n = mpris_now();
    guint i;

    if (!n) printf("none");
    else {
        printf("%s|%s|%s|%d|%s%s", n->title, n->artist, n->album,
               (gint)(n->length / 1000000), n->playing ? "playing" : "paused",
               n->shuffle ? "|shuffle" : "");
        for (i = 0; i < n->next->len; ++i) {
            const MprisTrack *t = g_ptr_array_index(n->next, i);
            printf("|>%s/%s", t->title, t->artist);
        }
    }
    printf("\n");
    fflush(stdout);
}

static gboolean told(GIOChannel *ch, GIOCondition cond, gpointer loop)
{
    gchar *line = NULL;

    (void)cond;
    if (g_io_channel_read_line(ch, &line, NULL, NULL, NULL) !=
        G_IO_STATUS_NORMAL) { mpris_close(); g_main_loop_quit(loop); return FALSE; }
    g_strstrip(line);
    if (g_str_has_prefix(line, "open ")) mpris_open(line + 5, say);
    else if (!strcmp(line, "close")) mpris_close();
    else if (g_str_has_prefix(line, "play "))
        mpris_play(g_ascii_strtoull(line + 5, NULL, 10));
    else if (!strcmp(line, "at")) {
        printf("at %d\n", (gint)(mpris_position() / 100000));
        fflush(stdout);
    } else if (!strcmp(line, "say")) say();
    g_free(line);
    return TRUE;
}

int main(void)
{
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    GIOChannel *ch = g_io_channel_unix_new(0);

    g_io_add_watch(ch, G_IO_IN | G_IO_HUP, told, loop);
    g_main_loop_run(loop);
    return 0;
}
