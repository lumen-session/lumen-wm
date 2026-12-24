/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   audio.c for the Openbox window manager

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

#include "audio.h"
#include "equalizer-curve.h"
#include "panel-common.h"

#ifdef USE_AUDIO

#include <string.h>
#include <pulse/pulseaudio.h>
#include <pulse/glib-mainloop.h>

#define KINDS     2
#define RETRY_S   2     /* between one try to reach the server and the next */
#define SETTLE_MS 150   /* after its answer, the server may still tell the old
                           level for a moment */
#define STREAM_MS 250   /* before a program that starts has the output that is
                           remembered for it */
#define FREE_US   (3 * G_USEC_PER_SEC)  /* for the server to have it */
#define DEFAULT_MS 500  /* before asking which device it did make the default */

typedef struct {
    ObAudioDevice d;     /* first: audio_nth() gives this */
    pa_cvolume    volume;
    guint32       index;
    gboolean      real;  /* not a filter's, nor of a program as one */
} Device;

/* What was asked for the default device and the server has not settled on */
typedef struct {
    gchar    *name;      /* of the device, or NULL */
    gint      volume;    /* -1: nothing was asked */
    gint      muted;
    gboolean  send_volume, send_muted;
    guint     ops;       /* requests with no answer yet */
    guint     gen;       /* answers to an older one are not for this */
    guint     settle_id;
} Want;

static struct {
    void             (*changed)(void);
    pa_glib_mainloop *loop;
    pa_context       *ctx;
    guint             retry_id, default_id;
    GPtrArray        *devices[KINDS];    /* NULL before they are known */
    GPtrArray        *reading[KINDS];    /* a list on its way */
    gboolean          again[KINDS];      /* it is old already */
    gchar            *chosen[KINDS];
    gboolean          server_known, pipewire;
    gboolean          filter, reading_filter;    /* the equalizer's */
    Want              want[KINDS];
    GHashTable       *freed;     /* the programs that were sent to the default
                                    output since it was chosen here, or NULL
                                    when it was not */
    gchar            *free_for;  /* to be done once the server has this one, */
    gint64            free_by;   /* if it has it by then */
    guint32           filter_index;
    void             (*heard)(const gfloat *samples, guint frames);
    pa_stream        *ear;
} A;

static void read_devices(ObAudioKind kind);
static void read_server(void);

static void device_free(gpointer data)
{
    Device *d = data;
    g_free(d->d.name);
    g_free(d->d.label);
    g_slice_free(Device, d);
}

/* ---- what is heard before the filter -------------------------------------- */

/* One that nobody wants any more, and that was not there yet: only then can it
   be told to go */
static void ear_late(pa_stream *s, void *data)
{
    const pa_stream_state_t state = pa_stream_get_state(s);

    if (state == PA_STREAM_CREATING) return;
    pa_stream_set_state_callback(s, NULL, NULL);
    if (state == PA_STREAM_READY) pa_stream_disconnect(s);
    pa_stream_unref(s);
}

static void ear_drop(void)
{
    pa_stream *s = A.ear;

    if (!s) return;
    A.ear = NULL;
    pa_stream_set_read_callback(s, NULL, NULL);
    if (pa_stream_get_state(s) == PA_STREAM_CREATING) {
        pa_stream_set_state_callback(s, ear_late, NULL);
        return;
    }
    pa_stream_set_state_callback(s, NULL, NULL);
    pa_stream_disconnect(s);
    pa_stream_unref(s);
}

static void ear_state(pa_stream *s, void *data)
{
    /* the next filter gets another one */
    if (s == A.ear && !PA_STREAM_IS_GOOD(pa_stream_get_state(s))) ear_drop();
}

static void ear_read(pa_stream *s, size_t bytes, void *data)
{
    const void *samples;

    while (s == A.ear && pa_stream_readable_size(s) > 0) {
        if (pa_stream_peek(s, &samples, &bytes) < 0 || !bytes) return;
        /* no samples: a hole */
        if (samples && A.heard) A.heard(samples, bytes / (2 * sizeof(gfloat)));
        if (s == A.ear) pa_stream_drop(s);
    }
}

/* There is one while there is a filter and somebody listens */
static void ear_follow(void)
{
    static const pa_sample_spec spec = { PA_SAMPLE_FLOAT32NE, 48000, 2 };
    const pa_buffer_attr attr = {
        .maxlength = (uint32_t)-1, .tlength = (uint32_t)-1,
        .prebuf = (uint32_t)-1, .minreq = (uint32_t)-1,
        .fragsize = 1024 * 2 * sizeof(gfloat)
    };
    pa_proplist *props;

    if (!A.heard || !A.filter) { ear_drop(); return; }
    if (A.ear || !A.ctx || pa_context_get_state(A.ctx) != PA_CONTEXT_READY)
        return;
    props = pa_proplist_new();
    /* it is not to be remembered as a program that records */
    pa_proplist_sets(props, "state.restore-target", "false");
    pa_proplist_sets(props, "state.restore-props", "false");
    A.ear = pa_stream_new_with_proplist(A.ctx, "Equalizer graph", &spec, NULL,
                                        props);
    pa_proplist_free(props);
    if (!A.ear) return;
    pa_stream_set_state_callback(A.ear, ear_state, NULL);
    pa_stream_set_read_callback(A.ear, ear_read, NULL);
    if (pa_stream_connect_record(A.ear, EQ_NODE ".monitor", &attr,
                                 PA_STREAM_DONT_MOVE |
                                 PA_STREAM_ADJUST_LATENCY) < 0) ear_drop();
}

void audio_listen(void (*heard)(const gfloat *samples, guint frames))
{
    A.heard = heard;
    ear_follow();
}

static void changed(void)
{
    ear_follow();
    if (A.changed) A.changed();
}

static Device *find_device(ObAudioKind kind, const gchar *name)
{
    guint i;

    for (i = 0; name && A.devices[kind] && i < A.devices[kind]->len; ++i) {
        Device *d = g_ptr_array_index(A.devices[kind], i);
        if (!strcmp(d->d.name, name)) return d;
    }
    return NULL;
}

/* ---- what is asked of the server ------------------------------------------ */

static void want_clear(Want *w)
{
    if (w->settle_id) g_source_remove(w->settle_id);
    g_free(w->name);
    w->name = NULL;
    w->volume = w->muted = -1;
    w->send_volume = w->send_muted = FALSE;
    w->ops = w->settle_id = 0;
    ++w->gen;
}

/* The device as it was asked to be */
static void want_apply(ObAudioKind kind)
{
    const Want *w = &A.want[kind];
    Device *d = find_device(kind, w->name);

    if (!d) return;
    if (w->volume >= 0) d->d.volume = w->volume;
    if (w->muted >= 0) d->d.muted = w->muted;
}

static gboolean settled(gpointer data)
{
    const ObAudioKind kind = GPOINTER_TO_INT(data);

    A.want[kind].settle_id = 0;
    want_clear(&A.want[kind]);
    read_devices(kind);
    return FALSE;
}

static void want_send(ObAudioKind kind);

static void want_done(pa_context *c, int success, void *data)
{
    const ObAudioKind kind = GPOINTER_TO_UINT(data) & 1;
    Want *w = &A.want[kind];

    if (c != A.ctx || w->gen != GPOINTER_TO_UINT(data) >> 1 || !w->ops) return;
    if (--w->ops) return;
    if (w->send_volume || w->send_muted) want_send(kind);
    else if (!w->settle_id)
        w->settle_id = g_timeout_add(SETTLE_MS, settled, GINT_TO_POINTER(kind));
}

static void want_op(Want *w, pa_operation *o)
{
    if (!o) return;
    ++w->ops;
    pa_operation_unref(o);
}

/* One request at a time: a slider asks faster than a server answers, and only
   the last level matters */
static void want_send(ObAudioKind kind)
{
    Want *w = &A.want[kind];
    Device *d = find_device(kind, w->name);
    gpointer tag = GUINT_TO_POINTER((w->gen & (G_MAXUINT >> 1)) << 1 | kind);

    if (w->ops) return;
    if (d && w->send_volume && pa_cvolume_valid(&d->volume)) {
        pa_cvolume v = d->volume;
        pa_cvolume_scale(&v, ((guint64)PA_VOLUME_NORM * w->volume + 50) / 100);
        want_op(w, kind == OB_AUDIO_OUTPUT ?
                pa_context_set_sink_volume_by_name(A.ctx, w->name, &v,
                                                   want_done, tag) :
                pa_context_set_source_volume_by_name(A.ctx, w->name, &v,
                                                     want_done, tag));
    }
    if (d && w->send_muted)
        want_op(w, kind == OB_AUDIO_OUTPUT ?
                pa_context_set_sink_mute_by_name(A.ctx, w->name, w->muted,
                                                 want_done, tag) :
                pa_context_set_source_mute_by_name(A.ctx, w->name, w->muted,
                                                   want_done, tag));
    w->send_volume = w->send_muted = FALSE;
    /* it could not be asked: take what the server says */
    if (!w->ops && !w->settle_id)
        w->settle_id = g_timeout_add(SETTLE_MS, settled, GINT_TO_POINTER(kind));
}

/* What is wanted of the default device, to be filled in; NULL without one */
static Want *want_begin(ObAudioKind kind)
{
    Want *w = &A.want[kind];

    if (!audio_default(kind)) return NULL;
    if (g_strcmp0(w->name, A.chosen[kind])) {
        want_clear(w);
        w->name = g_strdup(A.chosen[kind]);
    }
    if (w->settle_id) g_source_remove(w->settle_id);
    w->settle_id = 0;
    return w;
}

void audio_set_volume(ObAudioKind kind, gint percent)
{
    Want *w = want_begin(kind);

    if (!w) return;
    w->volume = MAX(0, percent);
    w->send_volume = TRUE;
    want_send(kind);
    want_apply(kind);
    changed();
}

void audio_toggle_mute(ObAudioKind kind)
{
    Want *w = want_begin(kind);

    if (!w) return;
    w->muted = !audio_default(kind)->muted;
    w->send_muted = TRUE;
    want_send(kind);
    want_apply(kind);
    changed();
}

static gboolean default_settled(gpointer data)
{
    A.default_id = 0;
    read_server();
    return FALSE;
}

/* ---- what plays ----------------------------------------------------------- */

/* The server remembers the output that a program was once given, and leaves it
   there when the default one changes. Sent to the default one by that name, it
   is forgotten: it follows it from then on. */
static void free_stream(const pa_sink_input_info *i)
{
    const gchar *id = pa_proplist_gets(i->proplist, "module-stream-restore.id");
    pa_operation *o;

    /* a filter's sound, as the equalizer's, has its place */
    if (pa_proplist_contains(i->proplist, "node.link-group") == 1) return;
    if (id) g_hash_table_add(A.freed, g_strdup(id));
    if ((o = pa_context_move_sink_input_by_name(A.ctx, i->index,
                                                "@DEFAULT_SINK@", NULL, NULL)))
        pa_operation_unref(o);
}

/* It plays on an output, and not in a filter, where somebody put it. The
   equalizer is as its output. */
static gboolean on_output(const pa_sink_input_info *i)
{
    guint n;

    /* PulseAudio's own, that join one output to another */
    if (i->client == PA_INVALID_INDEX && i->owner_module != PA_INVALID_INDEX)
        return FALSE;
    if (A.filter && i->sink == A.filter_index) return TRUE;
    for (n = 0; A.devices[0] && n < A.devices[0]->len; ++n) {
        const Device *d = g_ptr_array_index(A.devices[0], n);
        if (d->index == i->sink) return d->real;
    }
    return FALSE;
}

static void got_stream(pa_context *c, const pa_sink_input_info *i, int eol,
                       void *data)
{
    if (c == A.ctx && A.freed && !eol && on_output(i)) free_stream(i);
}

/* One that starts: once for each program. If it is given an output after that,
   it is because somebody wants it there. */
static void got_new_stream(pa_context *c, const pa_sink_input_info *i, int eol,
                           void *data)
{
    const gchar *id;

    if (c != A.ctx || !A.freed || eol) return;
    id = pa_proplist_gets(i->proplist, "module-stream-restore.id");
    if (!id || g_hash_table_contains(A.freed, id)) return;
    /* the program asks for it itself */
    if (pa_proplist_contains(i->proplist, "target.object") == 1 ||
        pa_proplist_contains(i->proplist, "node.target") == 1) return;
    if (on_output(i)) free_stream(i);
}

static gboolean new_stream(gpointer index)
{
    pa_operation *o;

    if (A.ctx && A.freed &&
        pa_context_get_state(A.ctx) == PA_CONTEXT_READY &&
        (o = pa_context_get_sink_input_info(A.ctx, GPOINTER_TO_UINT(index),
                                            got_new_stream, NULL)))
        pa_operation_unref(o);
    return FALSE;
}

/* The default output is the one that was chosen */
static void free_streams(void)
{
    pa_operation *o;

    g_free(A.free_for);
    A.free_for = NULL;
    if (A.freed) g_hash_table_destroy(A.freed);
    A.freed = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if ((o = pa_context_get_sink_input_info_list(A.ctx, got_stream, NULL)))
        pa_operation_unref(o);
}

void audio_set_default(ObAudioKind kind, guint n)
{
    const ObAudioDevice *d = audio_nth(kind, n);
    pa_operation *o;

    if (!d) return;
    if (!g_strcmp0(d->name, A.chosen[kind])) {
        /* what plays elsewhere is to come all the same */
        if (kind == OB_AUDIO_OUTPUT && g_strcmp0(A.free_for, d->name))
            free_streams();
        return;
    }
    o = kind == OB_AUDIO_OUTPUT ?
        pa_context_set_default_sink(A.ctx, d->name, NULL, NULL) :
        pa_context_set_default_source(A.ctx, d->name, NULL, NULL);
    if (!o) return;
    pa_operation_unref(o);
    /* what is sent to "the default one" before it is this one would be given
       the old one, and stay there */
    if (kind == OB_AUDIO_OUTPUT) {
        g_free(A.free_for);
        A.free_for = g_strdup(d->name);
        A.free_by = g_get_monotonic_time() + FREE_US;
    }
    g_free(A.chosen[kind]);
    A.chosen[kind] = g_strdup(d->name);
    if (A.default_id) g_source_remove(A.default_id);
    A.default_id = g_timeout_add(DEFAULT_MS, default_settled, NULL);
    changed();
}

/* ---- what the server says ------------------------------------------------- */

static Device *got_device(ObAudioKind kind, const char *name,
                          const char *label, const pa_cvolume *volume,
                          int muted)
{
    Device *d;

    if (!A.reading[kind] || !name) return NULL;
    d = g_slice_new0(Device);
    d->d.name = g_strdup(name);
    /* some headsets have a line break in theirs */
    d->d.label = panel_label(label, name);
    d->d.volume = ((guint64)pa_cvolume_max(volume) * 100 + PA_VOLUME_NORM / 2) /
        PA_VOLUME_NORM;
    d->d.muted = !!muted;
    d->d.channels = volume->channels;
    d->volume = *volume;
    g_ptr_array_add(A.reading[kind], d);
    return d;
}

static void got_all(ObAudioKind kind, gboolean failed)
{
    GPtrArray *list = A.reading[kind];

    if (!list) return;
    A.reading[kind] = NULL;
    if (failed) {
        g_ptr_array_free(list, TRUE);
    } else {
        if (A.devices[kind]) g_ptr_array_free(A.devices[kind], TRUE);
        A.devices[kind] = list;
        want_apply(kind);
    }
    if (A.again[kind]) read_devices(kind);
    if (!failed) changed();
}

static void got_sink(pa_context *c, const pa_sink_info *i, int eol, void *data)
{
    if (c != A.ctx) return;
    if (eol) {
        if (eol > 0) A.filter = A.reading_filter;
        got_all(OB_AUDIO_OUTPUT, eol < 0);
    } else if (!g_strcmp0(i->name, EQ_NODE)) {
        A.reading_filter = TRUE;
        A.filter_index = i->index;
    } else {
        Device *d = got_device(OB_AUDIO_OUTPUT, i->name, i->description,
                               &i->volume, i->mute);
        if (!d) return;
        d->index = i->index;
        /* PipeWire says that of all but the virtual ones */
        d->real = !!(i->flags & PA_SINK_HARDWARE);
        d->d.filter =
            pa_proplist_contains(i->proplist, "node.link-group") == 1;
    }
}

static void got_source(pa_context *c, const pa_source_info *i, int eol,
                       void *data)
{
    if (c != A.ctx) return;
    if (eol) got_all(OB_AUDIO_INPUT, eol < 0);
    /* what an output plays is no microphone */
    else if (i->monitor_of_sink == PA_INVALID_INDEX)
        got_device(OB_AUDIO_INPUT, i->name, i->description, &i->volume,
                   i->mute);
}

static void read_devices(ObAudioKind kind)
{
    pa_operation *o;

    if (!A.ctx || pa_context_get_state(A.ctx) != PA_CONTEXT_READY) return;
    A.again[kind] = !!A.reading[kind];
    if (A.reading[kind]) return;
    A.reading[kind] = g_ptr_array_new_with_free_func(device_free);
    if (kind == OB_AUDIO_OUTPUT) A.reading_filter = FALSE;
    o = kind == OB_AUDIO_OUTPUT ?
        pa_context_get_sink_info_list(A.ctx, got_sink, NULL) :
        pa_context_get_source_info_list(A.ctx, got_source, NULL);
    if (o) {
        pa_operation_unref(o);
    } else {
        g_ptr_array_free(A.reading[kind], TRUE);
        A.reading[kind] = NULL;
    }
}

static void got_server(pa_context *c, const pa_server_info *i, void *data)
{
    if (c != A.ctx || !i) return;
    if (A.free_for && g_get_monotonic_time() > A.free_by) {
        /* it was not done: what happens later is something else */
        g_free(A.free_for);
        A.free_for = NULL;
    } else if (A.free_for && !g_strcmp0(i->default_sink_name, A.free_for))
        free_streams();
    /* a device was just chosen: this may be from before it */
    if (A.default_id) return;
    /* the equalizer's filter taken for an output: it plays on the one that was
       the default, and that is still the one to show and to follow */
    if (g_strcmp0(i->default_sink_name, EQ_NODE)) {
        g_free(A.chosen[OB_AUDIO_OUTPUT]);
        A.chosen[OB_AUDIO_OUTPUT] = g_strdup(i->default_sink_name);
    }
    g_free(A.chosen[OB_AUDIO_INPUT]);
    A.chosen[OB_AUDIO_INPUT] = g_strdup(i->default_source_name);
    A.server_known = TRUE;
    /* "PulseAudio (on PipeWire 1.4.2)" */
    A.pipewire = i->server_name && strstr(i->server_name, "PipeWire");
    changed();
}

static void read_server(void)
{
    pa_operation *o;

    if (!A.ctx || pa_context_get_state(A.ctx) != PA_CONTEXT_READY) return;
    if ((o = pa_context_get_server_info(A.ctx, got_server, NULL)))
        pa_operation_unref(o);
}

static void happened(pa_context *c, pa_subscription_event_type_t t,
                     uint32_t index, void *data)
{
    if (c != A.ctx) return;
    switch (t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) {
    case PA_SUBSCRIPTION_EVENT_SINK:   read_devices(OB_AUDIO_OUTPUT); break;
    case PA_SUBSCRIPTION_EVENT_SOURCE: read_devices(OB_AUDIO_INPUT); break;
    case PA_SUBSCRIPTION_EVENT_SERVER: read_server(); break;
    case PA_SUBSCRIPTION_EVENT_SINK_INPUT:
        if ((t & PA_SUBSCRIPTION_EVENT_TYPE_MASK) ==
            PA_SUBSCRIPTION_EVENT_NEW && A.freed && A.pipewire)
            g_timeout_add(STREAM_MS, new_stream, GUINT_TO_POINTER(index));
        break;
    default: break;
    }
}

/* ---- the connection ------------------------------------------------------- */

static void forget(void)
{
    gint k;

    if (A.default_id) g_source_remove(A.default_id);
    A.default_id = 0;
    for (k = 0; k < KINDS; ++k) {
        if (A.devices[k]) g_ptr_array_free(A.devices[k], TRUE);
        if (A.reading[k]) g_ptr_array_free(A.reading[k], TRUE);
        A.devices[k] = A.reading[k] = NULL;
        A.again[k] = FALSE;
        g_free(A.chosen[k]);
        A.chosen[k] = NULL;
        want_clear(&A.want[k]);
    }
    A.server_known = A.pipewire = A.filter = FALSE;
    g_free(A.free_for);
    A.free_for = NULL;
}

static void drop_context(void)
{
    pa_context *c = A.ctx;

    ear_drop();
    if (!c) return;
    A.ctx = NULL;
    pa_context_set_state_callback(c, NULL, NULL);
    pa_context_set_subscribe_callback(c, NULL, NULL);
    pa_context_disconnect(c);
    pa_context_unref(c);
}

static gboolean reach(gpointer data);

static void state_changed(pa_context *c, void *data)
{
    pa_operation *o;

    if (c != A.ctx) return;
    switch (pa_context_get_state(c)) {
    case PA_CONTEXT_READY:
        pa_context_set_subscribe_callback(c, happened, NULL);
        if ((o = pa_context_subscribe(c, PA_SUBSCRIPTION_MASK_SINK |
                                      PA_SUBSCRIPTION_MASK_SOURCE |
                                      PA_SUBSCRIPTION_MASK_SINK_INPUT |
                                      PA_SUBSCRIPTION_MASK_SERVER, NULL,
                                      NULL)))
            pa_operation_unref(o);
        read_server();
        read_devices(OB_AUDIO_OUTPUT);
        read_devices(OB_AUDIO_INPUT);
        break;
    case PA_CONTEXT_FAILED:
    case PA_CONTEXT_TERMINATED:
        if (!A.retry_id) A.retry_id = g_timeout_add_seconds(RETRY_S, reach, NULL);
        forget();
        changed();
        break;
    default:
        break;
    }
}

static gboolean reach(gpointer data)
{
    /* with this one libpulse asks the X server, and waits for it: that may be
       an Xwayland only this process can start */
    gchar *ssh = g_strdup(g_getenv("SSH_CONNECTION"));

    A.retry_id = 0;
    drop_context();
    if (ssh) g_unsetenv("SSH_CONNECTION");
    A.ctx = pa_context_new(pa_glib_mainloop_get_api(A.loop), "Lumen");
    if (ssh) g_setenv("SSH_CONNECTION", ssh, TRUE);
    g_free(ssh);
    if (!A.ctx) {
        A.retry_id = g_timeout_add_seconds(RETRY_S, reach, NULL);
    } else {
        pa_context_set_state_callback(A.ctx, state_changed, NULL);
        /* one that fails at once has told state_changed() */
        pa_context_connect(A.ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL);
    }
    return FALSE;
}

void audio_startup(void (*func)(void))
{
    gint k;

    if (A.loop) return;
    A.changed = func;
    for (k = 0; k < KINDS; ++k) want_clear(&A.want[k]);
    A.loop = pa_glib_mainloop_new(NULL);
    reach(NULL);
}

void audio_shutdown(void)
{
    if (!A.loop) return;
    A.changed = NULL;
    if (A.retry_id) g_source_remove(A.retry_id);
    A.retry_id = 0;
    drop_context();
    forget();
    if (A.freed) g_hash_table_destroy(A.freed);
    A.freed = NULL;
    pa_glib_mainloop_free(A.loop);
    A.loop = NULL;
}

/* ---- the answers ---------------------------------------------------------- */

gboolean audio_ready(void)
{
    return A.server_known && A.devices[0] && A.devices[1];
}

gboolean audio_waiting(void)
{
    return A.ctx && pa_context_get_state(A.ctx) == PA_CONTEXT_READY &&
        !audio_ready();
}

guint audio_count(ObAudioKind kind)
{
    return audio_ready() ? A.devices[kind]->len : 0;
}

const ObAudioDevice *audio_nth(ObAudioKind kind, guint n)
{
    return n < audio_count(kind) ?
        &((Device*)g_ptr_array_index(A.devices[kind], n))->d : NULL;
}

gint audio_chosen(ObAudioKind kind)
{
    guint i;

    for (i = 0; i < audio_count(kind); ++i)
        if (!g_strcmp0(audio_nth(kind, i)->name, A.chosen[kind])) return i;
    return -1;
}

const ObAudioDevice *audio_default(ObAudioKind kind)
{
    const gint n = audio_chosen(kind);
    return n < 0 ? NULL : audio_nth(kind, n);
}

gboolean audio_pipewire(void) { return A.pipewire; }
gboolean audio_filter(void) { return A.filter; }

#else /* !USE_AUDIO */

void audio_startup(void (*changed)(void)) { (void)changed; }
void audio_shutdown(void) {}
gboolean audio_ready(void) { return FALSE; }
gboolean audio_waiting(void) { return FALSE; }
guint audio_count(ObAudioKind kind) { (void)kind; return 0; }
const ObAudioDevice *audio_nth(ObAudioKind kind, guint n)
{
    (void)kind; (void)n;
    return NULL;
}
gint audio_chosen(ObAudioKind kind) { (void)kind; return -1; }
const ObAudioDevice *audio_default(ObAudioKind kind) { (void)kind; return NULL; }
void audio_set_volume(ObAudioKind kind, gint percent) { (void)kind; (void)percent; }
void audio_toggle_mute(ObAudioKind kind) { (void)kind; }
void audio_set_default(ObAudioKind kind, guint n) { (void)kind; (void)n; }
gboolean audio_pipewire(void) { return FALSE; }
gboolean audio_filter(void) { return FALSE; }
void audio_listen(void (*heard)(const gfloat *samples, guint frames))
{
    (void)heard;
}

#endif
