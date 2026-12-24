/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   equalizer-curve.c for the Openbox window manager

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

#include "equalizer-curve.h"

#include <math.h>
#include <string.h>

#define RATE 48000.0    /* near enough for any other */

#define PASS_Q     0.7071
#define PASS_OFF_H 0.0          /* where PipeWire's does nothing */
#define PHONES_HZ  700.0
#define PHONES_Q   0.5

/* The limiter. In samples of 48000 a second, though its times are what is
   told: it looks AHEAD, and what is loud keeps it down for HOLD. */
#define AHEAD_STEPS 8           /* 1 + 2 + 4 ... + 128 */
#define AHEAD       255
#define HOLD_STEPS  10          /* 1 + 2 + 4 ... + 512 */
#define RELEASE_HZ  4.0
#define LIMIT       0.98
#define LEFT_TO_IT  9.0         /* dB: more would be heard as such */

static const struct { gint hz; const gchar *label; } bands[EQ_BANDS] = {
    { 60, "60" }, { 150, "150" }, { 400, "400" }, { 1000, "1k" },
    { 2400, "2.4k" }, { 5000, "5k" }, { 10000, "10k" }, { 15000, "15k" }
};

#define N_(s) s         /* translated where it is drawn */
const EqPreset eq_presets[EQ_PRESETS] = {
    { N_("Flat"),   {  0,  0,  0, 0, 0, 0, 0, 0 } },
    { N_("Bass"),   {  6,  5,  3, 1, 0, 0, 0, 0 } },
    { N_("Voice"),  { -4, -2,  0, 3, 5, 4, 1, 0 } },
    { N_("Treble"), {  0,  0,  0, 0, 1, 3, 5, 6 } }
};

/* own, other, and the low part of the other */
static const gdouble sides[EQ_SPACES][3] = {
    { 1, 0, 0 }, { 1.3, -0.3, 0 }, { 0.5, 0.5, 0 }, { 0.85, 0, 0.25 }
};

static const gint high_steps[] = { 30, 40, 60, 80, 100, 120, 150, 200, 300 };
static const gint low_steps[] = { 2000, 3000, 4000, 5000, 6000, 8000, 10000,
                                  12000, 15000 };

void eq_defaults(EqSettings *s)
{
    memset(s, 0, sizeof *s);
    s->high_hz = 80;
    s->low_hz = 8000;
}

gint eq_pass_step(gboolean high, gint hz, gint dir)
{
    const gint *steps = high ? high_steps : low_steps;
    const gint n = high ? G_N_ELEMENTS(high_steps) : G_N_ELEMENTS(low_steps);
    gint i;

    if (dir > 0) {
        for (i = 0; i < n; ++i) if (steps[i] > hz) return steps[i];
        return steps[n - 1];
    }
    for (i = n - 1; i >= 0; --i) if (steps[i] < hz) return steps[i];
    return steps[0];
}

gint eq_preset_of(const gint *gains)
{
    guint i;

    for (i = 0; i < EQ_PRESETS; ++i)
        if (!memcmp(gains, eq_presets[i].gains, sizeof eq_presets[i].gains))
            return i;
    return -1;
}

const gchar *eq_band_label(guint band)
{
    return bands[band].label;
}

gint eq_band_hz(guint band)
{
    return bands[band].hz;
}

/* |b0 + b1/z + b2/z^2| squared, at the angle w of z */
static gdouble size2(gdouble b0, gdouble b1, gdouble b2, gdouble w)
{
    const gdouble re = b0 + b1 * cos(w) + b2 * cos(2 * w);
    const gdouble im = b1 * sin(w) + b2 * sin(2 * w);

    return re * re + im * im;
}

/* PipeWire's filters are the ones of the Audio EQ Cookbook: the peaking one with
   Q 1 for each band, and the passes */
static gdouble pass_db(gboolean high, gdouble at, gdouble w)
{
    const gdouble w0 = 2 * G_PI * at / RATE, c = cos(w0);
    const gdouble alpha = sin(w0) / (2 * PASS_Q);
    const gdouble b = high ? (1 + c) / 2 : (1 - c) / 2;

    return 10 * log10(MAX(size2(b, high ? -2 * b : 2 * b, b, w), 1e-20) /
                      size2(1 + alpha, -2 * c, 1 - alpha, w));
}

gdouble eq_response(const EqSettings *s, gdouble hz)
{
    const gdouble w = 2 * G_PI * hz / RATE;
    gdouble db = 0;
    guint i;

    for (i = 0; i < EQ_BANDS; ++i) {
        const gdouble a = pow(10, s->gains[i] / 40.0);
        const gdouble w0 = 2 * G_PI * bands[i].hz / RATE;
        const gdouble alpha = sin(w0) / 2, c = -2 * cos(w0);

        if (s->gains[i])
            db += 10 * log10(size2(1 + alpha * a, c, 1 - alpha * a, w) /
                             size2(1 + alpha / a, c, 1 - alpha / a, w));
    }
    if (s->high) db += pass_db(TRUE, s->high_hz, w);
    if (s->low) db += pass_db(FALSE, s->low_hz, w);
    return db;
}

void eq_sides(const EqSettings *s, gdouble hz, gdouble *own, gdouble other[2])
{
    const gdouble *side = sides[s->space];

    *own = side[0];
    other[0] = side[1];
    other[1] = 0;
    if (side[2]) {
        const gdouble w = 2 * G_PI * hz / RATE;
        const gdouble w0 = 2 * G_PI * PHONES_HZ / RATE, c = cos(w0);
        const gdouble alpha = sin(w0) / (2 * PHONES_Q), b = (1 - c) / 2;
        const gdouble nr = b + 2 * b * cos(w) + b * cos(2 * w);
        const gdouble ni = -2 * b * sin(w) - b * sin(2 * w);
        const gdouble dr = 1 + alpha - 2 * c * cos(w) +
            (1 - alpha) * cos(2 * w);
        const gdouble di = 2 * c * sin(w) - (1 - alpha) * sin(2 * w);
        const gdouble d = dr * dr + di * di;

        other[0] += side[2] * (nr * dr + ni * di) / d;
        other[1] += side[2] * (ni * dr - nr * di) / d;
    }
}

/* How much of a frequency is heard, as power: BS.1770's weighting, near enough
   (what is low counts less, and what is over 1.5 kHz, 4 dB more) */
static gdouble weight(gdouble hz)
{
    const gdouble low = pow(hz / 38.0, 4), high = pow(hz / 1500.0, 4);

    return low / (1 + low) * (1 + 2.51 * high) / (1 + high);
}

#define SAME 0.8        /* of a record, what both sides have */

gdouble eq_loudness(const EqSettings *s)
{
    gdouble hz, before = 0, after = 0;

    /* of pink noise, that is as music: as much in each octave */
    for (hz = 20; hz < 20000; hz *= 1.06) {
        const gdouble w = weight(hz);
        gdouble own, other[2], same, apart;

        eq_sides(s, hz, &own, other);
        same = pow(own + other[0], 2) + pow(other[1], 2);
        apart = pow(own - other[0], 2) + pow(other[1], 2);
        before += w;
        after += w * pow(10, eq_response(s, hz) / 10) *
            (SAME * same + (1 - SAME) * apart);
    }
    return 10 * log10(MAX(after / before, 1e-12));
}

/* What it does to a frequency when both sides are at their worst */
static gdouble most(const EqSettings *s, gdouble hz)
{
    gdouble own, other[2];

    eq_sides(s, hz, &own, other);
    return eq_response(s, hz) + 20 * log10(own + hypot(other[0], other[1]));
}

gdouble eq_headroom(const EqSettings *s)
{
    gdouble hz, top = 0;
    guint i;

    for (hz = 20; hz < RATE / 2; hz *= 1.02) top = MAX(top, most(s, hz));
    for (i = 0; i < EQ_BANDS; ++i) top = MAX(top, most(s, bands[i].hz));
    return top;
}

gdouble eq_lowered(const EqSettings *s, gboolean limiter)
{
    const gdouble top = eq_headroom(s);

    /* never raised: what lowers a band is not to raise the others */
    return limiter ? MAX(MAX(0, eq_loudness(s)), top - LEFT_TO_IT) : top;
}

/* A number as PipeWire reads it, whatever the locale */
static const gchar *number(gchar *buf, gsize size, const gchar *format,
                           gdouble v)
{
    return g_ascii_formatd(buf, size, format, v);
}

/* ---- the filter's graph --------------------------------------------------- */

static gdouble times(gdouble db)
{
    return pow(10, db / 20);
}

/* Each side's: what goes by its name and has a value that changes. what is
   called with "node:control". */
static void controls(const EqSettings *s, gboolean compare, gboolean limiter,
                     void (*what)(GString *to, const gchar *node, gchar side,
                                  const gchar *control, gdouble v),
                     GString *to, gchar side)
{
    const gdouble down = eq_lowered(s, limiter);
    const gdouble *part = sides[s->space];
    gchar node[8];
    guint i;

    what(to, "pre", side, "Mult", times(-down));
    for (i = 0; i < EQ_BANDS; ++i) {
        g_snprintf(node, sizeof node, "b%u", i + 1);
        what(to, node, side, "Gain", s->gains[i]);
    }
    what(to, "hp", side, "Freq", s->high ? s->high_hz : PASS_OFF_H);
    what(to, "lp", side, "Freq", s->low_hz);
    /* there is no frequency that is out of the way at every rate: it is gone
       round */
    what(to, "way", side, "Gain 1", s->low);
    what(to, "way", side, "Gain 2", !s->low);
    what(to, "mix", side, "Gain 1", compare ? 0 : part[0]);
    what(to, "mix", side, "Gain 2", compare ? 0 : part[1]);
    what(to, "mix", side, "Gain 3", compare ? 0 : part[2]);
    what(to, "mix", side, "Gain 4", !compare ? 0 :
         times(MIN(0, eq_loudness(s) - down)));
}

static void append_param(GString *to, const gchar *node, gchar side,
                         const gchar *control, gdouble v)
{
    gchar n[G_ASCII_DTOSTR_BUF_SIZE];

    g_string_append_printf(to, "\"%s%c:%s\" %s ", node, side, control,
                           number(n, sizeof n, "%.5f", v));
}

gchar *eq_props(const EqSettings *s, gboolean compare, gboolean limiter)
{
    GString *to = g_string_new("{ params = [ ");

    controls(s, compare, limiter, append_param, to, 'L');
    controls(s, compare, limiter, append_param, to, 'R');
    g_string_append(to, "] }");
    return g_string_free(to, FALSE);
}

/* As a string of PipeWire's configuration */
static void append_quoted(GString *s, const gchar *text)
{
    g_string_append_c(s, '"');
    for (; *text; ++text) {
        if (*text == '"' || *text == '\\') g_string_append_c(s, '\\');
        g_string_append_c(s, *text);
    }
    g_string_append_c(s, '"');
}

typedef struct {
    GString *nodes, *links;
} Graph;

/* controls: pairs of a name and a number, or NULL */
static void add_node(Graph *g, const gchar *label, const gchar *controls,
                     const gchar *format, ...) G_GNUC_PRINTF(4, 5);
static void add_node(Graph *g, const gchar *label, const gchar *controls,
                     const gchar *format, ...)
{
    va_list args;

    g_string_append(g->nodes, "        { type = builtin name = ");
    va_start(args, format);
    g_string_append_vprintf(g->nodes, format, args);
    va_end(args);
    g_string_append_printf(g->nodes, " label = %s", label);
    if (controls) g_string_append_printf(g->nodes, " control = { %s }",
                                         controls);
    g_string_append(g->nodes, " }\n");
}

static void add_delay(Graph *g, const gchar *name, gint samples)
{
    gchar n[G_ASCII_DTOSTR_BUF_SIZE], max[G_ASCII_DTOSTR_BUF_SIZE];

    /* a little more than whole, that is cut to whole */
    number(n, sizeof n, "%.9f", (samples + 0.25) / RATE);
    number(max, sizeof max, "%.9f", (samples + 8) / RATE);
    g_string_append_printf(g->nodes, "        { type = builtin name = %s"
                           " label = delay config = { \"max-delay\" = %s }"
                           " control = { \"Delay (s)\" = %s } }\n",
                           name, max, n);
}

static void add_link(Graph *g, const gchar *from, const gchar *format, ...)
    G_GNUC_PRINTF(3, 4);
static void add_link(Graph *g, const gchar *from, const gchar *format, ...)
{
    va_list args;

    g_string_append_printf(g->links, "        { output = \"%s:Out\""
                           " input = \"", from);
    va_start(args, format);
    g_string_append_vprintf(g->links, format, args);
    va_end(args);
    g_string_append(g->links, "\" }\n");
}

/* from, and itself some time before, in a node of two inputs: again and again
   from twice as far, that is all there was in the time of all of them. Writes
   the last one's name in from. */
static void add_window(Graph *g, const gchar *name, const gchar *label,
                       const gchar *controls, guint steps, gchar from[8])
{
    guint i;

    for (i = 0; i < steps; ++i) {
        gchar late[8];

        g_snprintf(late, sizeof late, "%sd%u", name, i);
        add_delay(g, late, 1 << i);
        add_node(g, label, controls, "%s%u", name, i);
        add_link(g, from, "%s:In", late);
        add_link(g, from, "%s%u:In 1", name, i);
        add_link(g, late, "%s%u:In 2", name, i);
        g_snprintf(from, 8, "%s%u", name, i);
    }
}

/* What follows its input slowly. Of the first order: one of the second, this
   low, is off by a half with the numbers of 32 bits it is made with. */
static void add_release(Graph *g, const gchar *name)
{
    static const gint rates[] = { 44100, 48000, 88200, 96000, 192000 };
    gchar b[G_ASCII_DTOSTR_BUF_SIZE], a[G_ASCII_DTOSTR_BUF_SIZE];
    guint i;

    g_string_append_printf(g->nodes, "        { type = builtin name = %s"
                           " label = bq_raw config = { coefficients = [",
                           name);
    for (i = 0; i < G_N_ELEMENTS(rates); ++i) {
        const gdouble k = 1 - exp(-2 * G_PI * RELEASE_HZ / rates[i]);
        g_string_append_printf(g->nodes, " { rate = %d b0 = %s b1 = 0.0"
                               " b2 = 0.0 a0 = 1.0 a1 = %s a2 = 0.0 }",
                               rates[i], number(b, sizeof b, "%.10f", k),
                               number(a, sizeof a, "%.10f", k - 1));
    }
    g_string_append(g->nodes, " ] } }\n");
}

/* From mixL and mixR to outL and outR, that never are over LIMIT. The gain is
   the one for the loudest of a time, averaged over AHEAD; what is played is
   from AHEAD before, so all that is averaged knew of it. */
static void add_limiter(Graph *g)
{
    static const gchar both[] = "LR";
    gchar last[8] = "size", n[G_ASCII_DTOSTR_BUF_SIZE];
    gchar *c;
    guint i;

    for (i = 0; i < 2; ++i) {
        gchar mix[] = "mixL", late[] = "lateL";

        mix[3] = late[4] = both[i];
        add_node(g, "mult", NULL, "sq%c", both[i]);
        add_link(g, mix, "sq%c:In 1", both[i]);
        add_link(g, mix, "sq%c:In 2", both[i]);
        add_delay(g, late, AHEAD);
        add_link(g, mix, "%s:In", late);
        add_node(g, "mult", NULL, "out%c", both[i]);
        add_link(g, late, "out%c:In 1", both[i]);
    }
    add_node(g, "max", NULL, "sq");
    add_link(g, "sqL", "sq:In 1");
    add_link(g, "sqR", "sq:In 2");
    add_node(g, "sqrt", NULL, "size");
    add_link(g, "sq", "size:In");
    add_window(g, "h", "max", NULL, HOLD_STEPS, last);
    add_release(g, "slow");
    add_link(g, last, "slow:In");
    add_node(g, "max", NULL, "top");
    add_link(g, last, "top:In 1");
    add_link(g, "slow", "top:In 2");
    c = g_strdup_printf("\"Mult\" = %s \"Add\" = 0.0",
                        number(n, sizeof n, "%.6f", 1 / LIMIT));
    add_node(g, "linear", c, "over");
    g_free(c);
    add_link(g, "top", "over:In");
    add_node(g, "clamp", "\"Min\" = 1.0 \"Max\" = 1000.0", "one");
    add_link(g, "over", "one:In");
    add_node(g, "recip", NULL, "gain");
    add_link(g, "one", "gain:In");
    strcpy(last, "gain");
    add_window(g, "a", "mixer", "\"Gain 1\" = 0.5 \"Gain 2\" = 0.5",
               AHEAD_STEPS, last);
    add_link(g, last, "outL:In 2");
    add_link(g, last, "outR:In 2");
}

static void append_control(GString *to, const gchar *node, gchar side,
                           const gchar *control, gdouble v)
{
    gchar n[G_ASCII_DTOSTR_BUF_SIZE];

    (void)side;
    number(n, sizeof n, "%.5f", v);
    if (!strcmp(node, "pre"))
        g_string_append_printf(to, "%s \"%s\" = %s \"Add\" = 0.0", node,
                               control, n);
    else g_string_append_printf(to, "\n%s \"%s\" = %s", node, control, n);
}

/* What of controls() is this node's, from append_control()'s lines */
static gchar *controls_of(const gchar *all, const gchar *node)
{
    GString *s = g_string_new(NULL);
    gchar **lines = g_strsplit(all, "\n", -1);
    guint i;

    for (i = 0; lines[i]; ++i)
        if (g_str_has_prefix(lines[i], node) &&
            lines[i][strlen(node)] == ' ')
            g_string_append(s, lines[i] + strlen(node));
    g_strfreev(lines);
    return g_string_free(s, FALSE);
}

/* A side, up to its mixer: the other one's is mixed in there */
static void add_side(Graph *g, const EqSettings *s, gboolean compare,
                     gboolean limiter, gchar side)
{
    const gchar other = side == 'L' ? 'R' : 'L';
    GString *all = g_string_new(NULL);
    gchar node[8], from[8], *c, *more;
    guint i;

    controls(s, compare, limiter, append_control, all, side);
    add_node(g, "copy", NULL, "in%c", side);
    c = controls_of(all->str, "pre");
    add_node(g, "linear", c, "pre%c", side);
    g_free(c);
    g_snprintf(from, sizeof from, "in%c", side);
    add_link(g, from, "pre%c:In", side);
    g_snprintf(from, sizeof from, "pre%c", side);
    for (i = 0; i < EQ_BANDS; ++i) {
        g_snprintf(node, sizeof node, "b%u", i + 1);
        c = controls_of(all->str, node);
        more = g_strdup_printf("\"Freq\" = %d.0 \"Q\" = 1.0%s", bands[i].hz,
                               c);
        add_node(g, "bq_peaking", more, "%s%c", node, side);
        g_free(more);
        g_free(c);
        add_link(g, from, "%s%c:In", node, side);
        g_snprintf(from, sizeof from, "%s%c", node, side);
    }
    for (i = 0; i < 2; ++i) {
        const gchar *name = i ? "lp" : "hp";
        c = controls_of(all->str, name);
        more = g_strdup_printf("\"Q\" = " G_STRINGIFY(PASS_Q) "%s", c);
        add_node(g, i ? "bq_lowpass" : "bq_highpass", more, "%s%c", name,
                 side);
        g_free(more);
        g_free(c);
        add_link(g, from, "%s%c:In", name, side);
        g_snprintf(from, sizeof from, "%s%c", name, side);
    }
    c = controls_of(all->str, "way");
    add_node(g, "mixer", c, "way%c", side);
    g_free(c);
    add_link(g, from, "way%c:In 1", side);
    g_snprintf(from, sizeof from, "hp%c", side);
    add_link(g, from, "way%c:In 2", side);
    g_snprintf(from, sizeof from, "way%c", side);
    add_node(g, "bq_lowpass", "\"Freq\" = " G_STRINGIFY(PHONES_HZ) " \"Q\" = "
             G_STRINGIFY(PHONES_Q), "low%c", side);
    add_link(g, from, "low%c:In", side);
    c = controls_of(all->str, "mix");
    add_node(g, "mixer", c, "mix%c", side);
    g_free(c);
    add_link(g, from, "mix%c:In 1", side);
    add_link(g, from, "mix%c:In 2", other);
    g_snprintf(from, sizeof from, "low%c", side);
    add_link(g, from, "mix%c:In 3", other);
    g_snprintf(from, sizeof from, "in%c", side);
    add_link(g, from, "mix%c:In 4", side);
    g_string_free(all, TRUE);
}

gchar *eq_config(const EqSettings *settings, const gchar *output,
                 gboolean compare, gboolean limiter)
{
    Graph g = { g_string_new(NULL), g_string_new(NULL) };
    const gchar *end = limiter ? "out" : "mix";
    /* the portal takes the request for a real time thread and may do nothing,
       and then the sound breaks up when the computer is busy: RTKit is asked,
       as who starts before there is a portal does */
    GString *s = g_string_new(
        "# Made by Lumen each time it starts the equalizer\n"
        "context.spa-libs = {\n"
        "  audio.convert.* = audioconvert/libspa-audioconvert\n"
        "  support.* = support/libspa-support\n"
        "}\n"
        "context.modules = [\n"
        "  { name = libpipewire-module-rt"
        " args = { rtportal.enabled = false }"
        " flags = [ ifexists nofail ] }\n"
        "  { name = libpipewire-module-protocol-native }\n"
        "  { name = libpipewire-module-client-node }\n"
        "  { name = libpipewire-module-adapter }\n"
        "  { name = libpipewire-module-filter-chain args = {\n"
        "    node.description = \"Lumen equalizer\"\n"
        "    media.name = \"Lumen equalizer\"\n"
        "    filter.graph = {\n");

    add_side(&g, settings, compare, limiter, 'L');
    add_side(&g, settings, compare, limiter, 'R');
    if (limiter) add_limiter(&g);
    g_string_append_printf(s, "      nodes = [\n%s      ]\n"
                           "      links = [\n%s      ]\n"
                           "      inputs = [ \"inL:In\" \"inR:In\" ]\n"
                           "      outputs = [ \"%sL:Out\" \"%sR:Out\" ]\n",
                           g.nodes->str, g.links->str, end, end);
    g_string_free(g.nodes, TRUE);
    g_string_free(g.links, TRUE);
    /* smart: WirePlumber puts it before the output, and nobody has to choose
       it. Without a target it would be only for the programs that have no
       output of their own: one that was once given this one, which WirePlumber
       remembers, would go past it */
    g_string_append(s, "    }\n"
                    "    audio.channels = 2\n"
                    "    audio.position = [ FL FR ]\n"
                    "    capture.props = {\n"
                    "      node.name = " EQ_NODE "\n"
                    "      media.class = Audio/Sink\n"
                    "      filter.smart = true\n"
                    "      filter.smart.name = " EQ_NODE "\n");
    if (output) {
        g_string_append(s, "      filter.smart.target = { node.name = ");
        append_quoted(s, output);
        g_string_append(s, " }\n");
    }
    g_string_append(s, "      priority.session = 0\n"
                    "    }\n"
                    "    playback.props = {\n"
                    "      node.name = " EQ_NODE "_out\n"
                    "      node.passive = true\n"
                    /* it plays on its output, whatever is moved */
                    "      node.dont-move = true\n"
                    "      state.restore-target = false\n"
                    "      state.restore-props = false\n"
                    "    }\n"
                    "  } }\n"
                    "]\n");
    return g_string_free(s, FALSE);
}
