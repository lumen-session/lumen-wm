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

/* |b0 + b1/z + b2/z^2| squared, at the angle w of z */
static gdouble size2(gdouble b0, gdouble b1, gdouble b2, gdouble w)
{
    const gdouble re = b0 + b1 * cos(w) + b2 * cos(2 * w);
    const gdouble im = b1 * sin(w) + b2 * sin(2 * w);

    return re * re + im * im;
}

/* PipeWire's peaking filter with Q 1, that is the one of the Audio EQ
   Cookbook, once for each band */
gdouble eq_response(const gint *gains, gdouble hz)
{
    const gdouble w = 2 * G_PI * hz / RATE;
    gdouble db = 0;
    guint i;

    for (i = 0; i < EQ_BANDS; ++i) {
        const gdouble a = pow(10, gains[i] / 40.0);
        const gdouble w0 = 2 * G_PI * bands[i].hz / RATE;
        const gdouble alpha = sin(w0) / 2, c = -2 * cos(w0);

        if (gains[i])
            db += 10 * log10(size2(1 + alpha * a, c, 1 - alpha * a, w) /
                             size2(1 + alpha / a, c, 1 - alpha / a, w));
    }
    return db;
}

gdouble eq_headroom(const gint *gains)
{
    gdouble hz, top = 0;
    guint i;

    for (hz = 20; hz < RATE / 2; hz *= 1.02)
        top = MAX(top, eq_response(gains, hz));
    for (i = 0; i < EQ_BANDS; ++i)
        top = MAX(top, eq_response(gains, bands[i].hz));
    return top;
}

/* A number as PipeWire reads it, whatever the locale */
static const gchar *number(gchar *buf, gsize size, const gchar *format,
                           gdouble v)
{
    return g_ascii_formatd(buf, size, format, v);
}

/* What the whole is multiplied by */
static gdouble pre(const gint *gains)
{
    return pow(10, -eq_headroom(gains) / 20);
}

gchar *eq_props(const gint *gains)
{
    GString *s = g_string_new("{ params = [ ");
    gchar n[G_ASCII_DTOSTR_BUF_SIZE];
    guint i;

    g_string_append_printf(s, "\"pre:Mult\" %s ",
                           number(n, sizeof n, "%.5f", pre(gains)));
    for (i = 0; i < EQ_BANDS; ++i)
        g_string_append_printf(s, "\"b%u:Gain\" %d.0 ", i + 1, gains[i]);
    g_string_append(s, "] }");
    return g_string_free(s, FALSE);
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

gchar *eq_config(const gint *gains, const gchar *output)
{
    GString *s = g_string_new(
        "# Made by Lumen each time it starts the equalizer\n"
        "context.spa-libs = {\n"
        "  audio.convert.* = audioconvert/libspa-audioconvert\n"
        "  support.* = support/libspa-support\n"
        "}\n"
        "context.modules = [\n"
        "  { name = libpipewire-module-rt args = { }"
        " flags = [ ifexists nofail ] }\n"
        "  { name = libpipewire-module-protocol-native }\n"
        "  { name = libpipewire-module-client-node }\n"
        "  { name = libpipewire-module-adapter }\n"
        "  { name = libpipewire-module-filter-chain args = {\n"
        "    node.description = \"Lumen equalizer\"\n"
        "    media.name = \"Lumen equalizer\"\n"
        "    filter.graph = {\n"
        "      nodes = [\n");
    gchar n[G_ASCII_DTOSTR_BUF_SIZE];
    guint i;

    g_string_append_printf(s, "        { type = builtin name = pre"
                           " label = linear control ="
                           " { \"Mult\" = %s \"Add\" = 0.0 } }\n",
                           number(n, sizeof n, "%.5f", pre(gains)));
    for (i = 0; i < EQ_BANDS; ++i)
        g_string_append_printf(s, "        { type = builtin name = b%u"
                               " label = bq_peaking control = { \"Freq\" ="
                               " %d.0 \"Q\" = 1.0 \"Gain\" = %d.0 } }\n",
                               i + 1, bands[i].hz, gains[i]);
    g_string_append(s, "      ]\n      links = [\n"
                    "        { output = \"pre:Out\" input = \"b1:In\" }\n");
    for (i = 1; i < EQ_BANDS; ++i)
        g_string_append_printf(s, "        { output = \"b%u:Out\""
                               " input = \"b%u:In\" }\n", i, i + 1);
    /* smart: WirePlumber puts it before the output, and nobody has to choose
       it. Without a target it would be only for the programs that have no
       output of their own: one that was once given this one, which WirePlumber
       remembers, would go past it */
    g_string_append(s, "      ]\n    }\n"
                    "    audio.channels = 2\n"
                    "    audio.position = [ FL FR ]\n"
                    "    capture.props = {\n"
                    "      node.name = " EQ_NODE "\n"
                    "      media.class = Audio/Sink\n"
                    "      filter.smart = true\n"
                    "      filter.smart.name = " EQ_NODE "\n"
                    "      filter.smart.target = { node.name = ");
    append_quoted(s, output);
    g_string_append(s, " }\n"
                    "      priority.session = 0\n"
                    "    }\n"
                    "    playback.props = {\n"
                    "      node.name = " EQ_NODE "_out\n"
                    "      node.passive = true\n"
                    "    }\n"
                    "  } }\n"
                    "]\n");
    return g_string_free(s, FALSE);
}
