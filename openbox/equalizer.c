/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   equalizer.c for the Openbox window manager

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

#include "equalizer.h"
#include "audio.h"

#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#define SAVE_MS   500   /* after the last change */
#define RETRY_MS  1000  /* from one try to start the filter to the next */
#define TRIES     3
#define LASTED_US (5 * G_USEC_PER_SEC)   /* one that ran for this did start */
/* More starts than these in that time are of no use to anybody: something
   takes the filter's coming for a reason to end it */
#define STARTS    8
#define STARTS_US (10 * G_USEC_PER_SEC)

static struct {
    void   (*failed)(void);
    void   (*watch)(GPid pid);
    gchar   *output;            /* whose these are, or NULL */
    gboolean able;              /* it can have a filter */
    gboolean filter_too;        /* it is one of another's */
    gboolean on;
    EqSettings now;
    gboolean compare;
    guint    save_id;

    GPid     filter;            /* or 0 */
    gint64   started;
    guint    starts;            /* since first */
    gint64   first;
    gboolean gave_up;           /* until it is turned on again */
    guint    retry_id, tries;
    GPid     tool;              /* tells the filter its levels, or 0 */
    EqSettings told;            /* what the filter has */
    gboolean told_compare;
    gboolean plain;             /* PipeWire did not take the limiter */
} E;

static void update(void);

/* ---- the file ------------------------------------------------------------- */

static gchar *file_name(void)
{
    return g_build_filename(g_get_user_data_dir(), "lumen", "equalizer.ini",
                            NULL);
}

/* The server's name for the output, as a group can be called */
static gchar *group_name(void)
{
    return g_uri_escape_string(E.output, "+,;:=@ ", TRUE);
}

static GKeyFile *read_file(const gchar *name)
{
    GKeyFile *f = g_key_file_new();

    if (!g_key_file_load_from_file(f, name, G_KEY_FILE_NONE, NULL)) {
        /* what was understood of a damaged one is not to be trusted */
        g_key_file_free(f);
        f = g_key_file_new();
    }
    return f;
}

static const gchar *const spaces[EQ_SPACES] = {
    "none", "wide", "mono", "headphones"
};

/* What is not written, or makes no sense, is the default */
static void load_effects(GKeyFile *f, const gchar *group, EqSettings *s)
{
    gchar *space = g_key_file_get_string(f, group, "space", NULL);
    gint i;

    s->high = g_key_file_get_boolean(f, group, "highpass", NULL);
    s->low = g_key_file_get_boolean(f, group, "lowpass", NULL);
    i = g_key_file_get_integer(f, group, "highpass-hz", NULL);
    if (i > 0) s->high_hz = CLAMP(i, eq_pass_step(TRUE, 0, 1),
                                  eq_pass_step(TRUE, G_MAXINT, -1));
    i = g_key_file_get_integer(f, group, "lowpass-hz", NULL);
    if (i > 0) s->low_hz = CLAMP(i, eq_pass_step(FALSE, 0, 1),
                                 eq_pass_step(FALSE, G_MAXINT, -1));
    for (i = 0; space && i < EQ_SPACES; ++i)
        if (!strcmp(space, spaces[i])) s->space = i;
    g_free(space);
}

/* Only what is not the default */
static void save_effects(GKeyFile *f, const gchar *group, const EqSettings *s)
{
    EqSettings d;

    eq_defaults(&d);
    g_key_file_remove_key(f, group, "highpass", NULL);
    g_key_file_remove_key(f, group, "lowpass", NULL);
    g_key_file_remove_key(f, group, "highpass-hz", NULL);
    g_key_file_remove_key(f, group, "lowpass-hz", NULL);
    g_key_file_remove_key(f, group, "space", NULL);
    if (s->high) g_key_file_set_boolean(f, group, "highpass", TRUE);
    if (s->low) g_key_file_set_boolean(f, group, "lowpass", TRUE);
    if (s->high_hz != d.high_hz)
        g_key_file_set_integer(f, group, "highpass-hz", s->high_hz);
    if (s->low_hz != d.low_hz)
        g_key_file_set_integer(f, group, "lowpass-hz", s->low_hz);
    if (s->space) g_key_file_set_string(f, group, "space", spaces[s->space]);
}

static void load(void)
{
    gchar *name, *group;
    GKeyFile *f;
    gint *gains;
    gsize n = 0, i;

    E.on = FALSE;
    eq_defaults(&E.now);
    if (!E.output) return;
    name = file_name();
    group = group_name();
    f = read_file(name);
    gains = g_key_file_get_integer_list(f, group, "gains", &n, NULL);
    if (gains && n == EQ_BANDS) {
        for (i = 0; i < n; ++i)
            E.now.gains[i] = CLAMP(gains[i], -EQ_MAX, EQ_MAX);
        E.on = g_key_file_get_boolean(f, group, "on", NULL);
        load_effects(f, group, &E.now);
    }
    g_free(gains);
    g_key_file_free(f);
    g_free(group);
    g_free(name);
}

static gboolean save(gpointer data)
{
    gchar *name = file_name(), *dir = g_path_get_dirname(name);
    gchar *group = group_name(), *text;
    /* another Lumen may have written since */
    GKeyFile *f = read_file(name);
    GError *err = NULL;

    (void)data;
    E.save_id = 0;
    g_key_file_set_boolean(f, group, "on", E.on);
    g_key_file_set_integer_list(f, group, "gains", E.now.gains, EQ_BANDS);
    save_effects(f, group, &E.now);
    text = g_key_file_to_data(f, NULL, NULL);
    g_mkdir_with_parents(dir, 0700);
    if (!g_file_set_contents(name, text, -1, &err)) {
        g_message("Can't save the equalizer: %s", err->message);
        g_error_free(err);
    }
    g_free(text);
    g_key_file_free(f);
    g_free(group);
    g_free(dir);
    g_free(name);
    return FALSE;
}

static void save_now(void)
{
    if (!E.save_id) return;
    g_source_remove(E.save_id);
    save(NULL);
}

static void save_later(void)
{
    if (E.save_id) g_source_remove(E.save_id);
    E.save_id = g_timeout_add(SAVE_MS, save, NULL);
}

/* ---- the filter ----------------------------------------------------------- */

/* In the filter's process: it is not to be left behind, however this ends */
static void with_parent(gpointer data)
{
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    /* it may have ended before that */
    if (getppid() != (pid_t)GPOINTER_TO_INT(data)) _exit(1);
#else
    (void)data;
#endif
}

static gboolean spawn(gchar **argv, GPid *pid)
{
    GError *err = NULL;

    if (g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH |
                      G_SPAWN_DO_NOT_REAP_CHILD |
                      G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      with_parent, GINT_TO_POINTER((gint)getpid()), pid, &err))
    {
        E.watch(*pid);
        return TRUE;
    }
    g_message("Can't start the equalizer: %s", err->message);
    g_error_free(err);
    *pid = 0;
    return FALSE;
}

static gboolean retry(gpointer data)
{
    (void)data;
    E.retry_id = 0;
    update();
    return FALSE;
}

static void did_not_last(void)
{
    /* it may be an older one, without what the limiter is made of */
    if (++E.tries == TRIES - 1 && !E.plain) E.plain = TRUE;
    if (E.tries < TRIES) {
        if (!E.retry_id) E.retry_id = g_timeout_add(RETRY_MS, retry, NULL);
        return;
    }
    g_message("The equalizer does not start");
    if (E.failed) E.failed();
}

static void filter_gone(void)
{
    E.filter = 0;
    if (g_get_monotonic_time() - E.started > LASTED_US) E.tries = 0;
    did_not_last();
}

static void start(void)
{
    gchar *name = g_build_filename(g_get_user_runtime_dir(),
                                   "lumen-equalizer.conf", NULL);
    gchar *argv[] = { "pipewire", "-c", name, NULL };
    gchar *text = eq_config(&E.now, E.filter_too ? NULL : E.output,
                            E.compare, !E.plain);
    GError *err = NULL;

    E.started = g_get_monotonic_time();
    if (E.started - E.first > STARTS_US) {
        E.first = E.started;
        E.starts = 0;
    }
    ++E.starts;
    /* one that is late to tell the filter before would tell this one */
    if (E.tool) kill(E.tool, SIGKILL);
    E.tool = 0;
    if (!g_file_set_contents(name, text, -1, &err)) {
        g_message("Can't start the equalizer: %s", err->message);
        g_error_free(err);
    } else if (spawn(argv, &E.filter)) {
        E.told = E.now;
        E.told_compare = E.compare;
    }
    g_free(text);
    g_free(name);
    if (!E.filter) did_not_last();
}

static void stop(void)
{
    if (E.retry_id) g_source_remove(E.retry_id);
    E.retry_id = 0;
    if (E.filter) kill(E.filter, SIGTERM);
    E.filter = 0;
}

/* One at a time: a slider moves faster than this, and only the last levels
   matter */
static void tell(void)
{
    gchar *argv[] = { "pw-cli", "set-param", EQ_NODE, "Props", NULL, NULL };

    if (E.tool || !E.filter || !audio_filter() ||
        (!memcmp(&E.told, &E.now, sizeof E.told) &&
         E.told_compare == E.compare)) return;
    argv[4] = eq_props(&E.now, E.compare, !E.plain);
    E.told = E.now;
    E.told_compare = E.compare;
    spawn(argv, &E.tool);
    g_free(argv[4]);
}

void equalizer_child_exited(GPid pid)
{
    if (pid && pid == E.filter) filter_gone();
    else if (pid && pid == E.tool) {
        E.tool = 0;
        tell();
    }
}

/* The filter as it should be now */
static void update(void)
{
    if (!equalizer_on()) {
        stop();
        return;
    }
    /* one that was told to end is there for a moment more, and another
       Lumen's may be: two would be heard one over the other */
    if (!E.filter && !E.retry_id && !audio_filter()) {
        if (E.starts >= STARTS &&
            g_get_monotonic_time() - E.first <= STARTS_US) {
            g_message("The equalizer is stopped as soon as it starts");
            E.tries = TRIES;
            E.gave_up = TRUE;
            if (E.failed) E.failed();
            return;
        }
        start();
    }
    tell();
}

/* ---- the answers ---------------------------------------------------------- */

/* The programs, and a WirePlumber (0.5) that knows where the filter goes: an
   older one would leave it unused */
static gboolean installed(void)
{
    const gchar *const *dir = g_get_system_data_dirs();
    gchar *a = g_find_program_in_path("pipewire");
    gchar *b = g_find_program_in_path("pw-cli");
    gboolean yes = FALSE;

    for (; a && b && !yes && *dir; ++dir) {
        gchar *f = g_build_filename(*dir, "wireplumber", "scripts", "lib",
                                    "filter-utils.lua", NULL);
        yes = g_file_test(f, G_FILE_TEST_EXISTS);
        g_free(f);
    }
    g_free(a);
    g_free(b);
    return yes;
}

void equalizer_follow(void)
{
    const ObAudioDevice *d = audio_default(OB_AUDIO_OUTPUT);

    /* not that there is no output: which one isn't known yet */
    if (audio_waiting()) return;
    if (g_strcmp0(E.output, d ? d->name : NULL)) {
        save_now();
        stop();     /* it is for that output alone */
        E.compare = FALSE;
        g_free(E.output);
        E.output = d ? g_strdup(d->name) : NULL;
        if (!E.gave_up) E.tries = 0;
        /* the filter plays two channels: more would be lost */
        /* and what stands for no sound device goes when there is a filter */
        E.able = d && d->channels <= 2 && strcmp(d->name, "auto_null") &&
            audio_pipewire() && installed();
        /* WirePlumber takes none of those as a target */
        E.filter_too = d && d->filter;
        load();
    }
    update();
}

gboolean equalizer_available(void)
{
    return E.output && E.able;
}

gboolean equalizer_on(void)
{
    return equalizer_available() && E.on && E.tries < TRIES;
}

const gint *equalizer_gains(void)
{
    return E.now.gains;
}

const EqSettings *equalizer_settings(void)
{
    return &E.now;
}

gdouble equalizer_lowered(void)
{
    return eq_lowered(&E.now, !E.plain);
}

void equalizer_set_on(gboolean on)
{
    if (!equalizer_available()) return;
    E.on = on;
    E.tries = E.starts = 0;
    E.gave_up = E.plain = FALSE;
    save_later();
    update();
}

void equalizer_set(const EqSettings *settings)
{
    guint i;

    if (!equalizer_available()) return;
    E.now = *settings;
    for (i = 0; i < EQ_BANDS; ++i)
        E.now.gains[i] = CLAMP(E.now.gains[i], -EQ_MAX, EQ_MAX);
    save_later();
    update();
}

void equalizer_set_gains(const gint *gains)
{
    EqSettings s = E.now;

    memcpy(s.gains, gains, sizeof s.gains);
    equalizer_set(&s);
}

void equalizer_compare(gboolean compare)
{
    if (E.compare == !!compare) return;
    E.compare = !!compare;
    update();
}

gboolean equalizer_comparing(void)
{
    return E.compare;
}

void equalizer_set_gain(guint band, gint db)
{
    gint gains[EQ_BANDS];

    if (band >= EQ_BANDS) return;
    memcpy(gains, E.now.gains, sizeof gains);
    gains[band] = db;
    equalizer_set_gains(gains);
}

void equalizer_startup(void (*failed)(void), void (*watch)(GPid pid))
{
    E.failed = failed;
    E.watch = watch;
}

void equalizer_shutdown(void)
{
    const GPid was = E.filter, tool = E.tool;
    gint i;

    save_now();
    stop();
    /* a restart in place keeps its children: none is to be left unreaped */
    for (i = 0; was && i < 40 && waitpid(was, NULL, WNOHANG) == 0; ++i)
        g_usleep(5000);
    for (i = 0; tool && i < 40 && waitpid(tool, NULL, WNOHANG) == 0; ++i)
        g_usleep(5000);
    E.tool = 0;
    g_free(E.output);
    E.output = NULL;
    E.failed = NULL;
}
