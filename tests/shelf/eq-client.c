/* The equalizer without the shelf, for tests/shelf/equalizer-client.sh: does
   what each line of its input says */
#include "openbox/audio.h"
#include "openbox/equalizer.h"
#include "openbox/equalizer-spectrum.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static GMainLoop *loop;

static void changed(void) { equalizer_follow(); }
static void ended(GPid pid, gint status, gpointer data)
{
    (void)status; (void)data;
    equalizer_child_exited(pid);
}

static void watch(GPid pid) { g_child_watch_add(pid, ended, NULL); }
static void failed(void) { puts("failed"); fflush(stdout); }

static void say(void)
{
    const ObAudioDevice *d = audio_default(OB_AUDIO_OUTPUT);
    const gint *g = equalizer_gains();
    guint i;

    printf("%s %s %s", d ? d->name : "-",
           equalizer_available() ? "can" : "cannot",
           equalizer_on() ? "on" : "off");
    for (i = 0; i < EQ_BANDS; ++i) printf(" %d", g[i]);
    printf(" of");
    for (i = 0; i < audio_count(OB_AUDIO_OUTPUT); ++i)
        printf(" %s", audio_nth(OB_AUDIO_OUTPUT, i)->name);
    puts("");
    fflush(stdout);
}

static gboolean line(GIOChannel *in, GIOCondition cond, gpointer data)
{
    EqSettings e = *equalizer_settings();
    gchar *s = NULL;
    gint a, b;

    (void)cond; (void)data;
    if (g_io_channel_read_line(in, &s, NULL, NULL, NULL) != G_IO_STATUS_NORMAL)
    {
        g_main_loop_quit(loop);
        return FALSE;
    }
    g_strstrip(s);
    if (!strcmp(s, "on")) equalizer_set_on(TRUE);
    else if (!strcmp(s, "off")) equalizer_set_on(FALSE);
    else if (!strcmp(s, "say")) say();
    else if (sscanf(s, "label %d", &a) == 1) {
        const ObAudioDevice *d = audio_nth(OB_AUDIO_OUTPUT, a);
        printf("<%s>\n", d ? d->label : "");
        fflush(stdout);
    }
    else if (sscanf(s, "choose %d", &a) == 1)
        audio_set_default(OB_AUDIO_OUTPUT, a);
    else if (sscanf(s, "listen %d", &a) == 1)
        audio_listen(a ? spectrum_feed : NULL);
    else if (sscanf(s, "graph %d", &a) == 1) {
        const gint i = a * SPECTRUM_PER_BAND + SPECTRUM_PER_BAND / 2;
        /* as long after the last one as makes it fall at once */
        spectrum_update(&e, equalizer_lowered(), 1);
        printf("%.0f %.0f\n", 100 * spectrum_before()[i],
               100 * spectrum_after()[i]);
        fflush(stdout);
    } else if (sscanf(s, "compare %d", &a) == 1) equalizer_compare(a);
    else if (sscanf(s, "high %d %d", &a, &b) == 2) {
        e.high = a; e.high_hz = b; equalizer_set(&e);
    } else if (sscanf(s, "low %d %d", &a, &b) == 2) {
        e.low = a; e.low_hz = b; equalizer_set(&e);
    } else if (sscanf(s, "space %d", &a) == 1) {
        e.space = a; equalizer_set(&e);
    } else if (!strcmp(s, "effects")) {
        printf("%d %d %d %d %d\n", e.high, e.high_hz, e.low, e.low_hz,
               e.space);
        fflush(stdout);
    }
    else if (sscanf(s, "gain %d %d", &a, &b) == 2) equalizer_set_gain(a, b);
    else if (sscanf(s, "preset %d", &a) == 1)
        equalizer_set_gains(eq_presets[a].gains);
    g_free(s);
    return TRUE;
}

int main(void)
{
    loop = g_main_loop_new(NULL, FALSE);
    equalizer_startup(failed, watch);
    audio_startup(changed);
    g_io_add_watch(g_io_channel_unix_new(0), G_IO_IN | G_IO_HUP, line, NULL);
    g_main_loop_run(loop);
    audio_shutdown();
    equalizer_shutdown();
    return 0;
}
