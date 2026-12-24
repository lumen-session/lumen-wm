/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   equalizer-spectrum.c for the Openbox window manager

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

#include "equalizer-spectrum.h"

#include <math.h>
#include <string.h>

#define SIZE   4096     /* samples looked at: 12 Hz apart, 85 ms */
#define FLOOR  -72.0    /* dB, a column of nothing */
#define TOP    -6.0     /* and a full one */
#define FALL   1.8      /* of the height, in a second */

/* What is done to each frequency: it is the same until the settings change */
static struct {
    gboolean   known;
    EqSettings of;
    gdouble    own[SIZE / 2 + 1], other[SIZE / 2 + 1][2], power[SIZE / 2 + 1];
} D;

static struct {
    gfloat   ring[SIZE][2];     /* the last ones, from at on */
    guint    at;
    gboolean fresh;
    gdouble  before[SPECTRUM_COLUMNS], after[SPECTRUM_COLUMNS];
} P;

void spectrum_feed(const gfloat *samples, guint frames)
{
    guint i;

    if (frames > SIZE) {
        samples += 2 * (gsize)(frames - SIZE);
        frames = SIZE;
    }
    for (i = 0; i < frames; ++i) {
        P.ring[P.at][0] = samples[2 * i];
        P.ring[P.at][1] = samples[2 * i + 1];
        P.at = (P.at + 1) % SIZE;
    }
    if (frames) P.fresh = TRUE;
}

void spectrum_reset(void)
{
    memset(&P, 0, sizeof P);
}

const gdouble *spectrum_before(void) { return P.before; }
const gdouble *spectrum_after(void) { return P.after; }

gdouble spectrum_hz(gdouble x)
{
    const gint i = CLAMP((gint)floor(x - 0.5), 0, EQ_BANDS - 2);
    const gdouble a = eq_band_hz(i), b = eq_band_hz(i + 1);

    /* as much of the row for each time as high, between one and the next */
    return CLAMP(a * pow(b / a, x - 0.5 - i), 20, 20000);
}

/* In place, SIZE complex numbers */
static void fft(gdouble (*v)[2])
{
    guint i, j = 0, len, k;

    for (i = 1; i < SIZE; ++i) {
        guint bit = SIZE >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            const gdouble re = v[i][0], im = v[i][1];
            v[i][0] = v[j][0]; v[i][1] = v[j][1];
            v[j][0] = re; v[j][1] = im;
        }
    }
    for (len = 2; len <= SIZE; len <<= 1) {
        const gdouble step = -2 * G_PI / len;
        for (k = 0; k < len / 2; ++k) {
            const gdouble c = cos(step * k), s = sin(step * k);
            for (i = k; i < SIZE; i += len) {
                gdouble *a = v[i], *b = v[i + len / 2];
                const gdouble re = b[0] * c - b[1] * s;
                const gdouble im = b[0] * s + b[1] * c;
                b[0] = a[0] - re; b[1] = a[1] - im;
                a[0] += re; a[1] += im;
            }
        }
    }
}

static gdouble size2(gdouble re, gdouble im) { return re * re + im * im; }

static void done_to(const EqSettings *s)
{
    guint k;

    if (D.known && !memcmp(&D.of, s, sizeof *s)) return;
    for (k = 1; k <= SIZE / 2; ++k) {
        const gdouble hz = (gdouble)k * SPECTRUM_RATE / SIZE;

        eq_sides(s, hz, &D.own[k], D.other[k]);
        D.power[k] = pow(10, eq_response(s, hz) / 10);
    }
    D.of = *s;
    D.known = TRUE;
}

/* The power of a frequency, before and after, from the two sides, that went
   into the transform as one complex number */
static void bin(gdouble (*v)[2], guint k, gdouble gain, gdouble *before,
                gdouble *after)
{
    const gdouble *a = v[k], *b = v[(SIZE - k) % SIZE];
    const gdouble lr = (a[0] + b[0]) / 2, li = (a[1] - b[1]) / 2;
    const gdouble rr = (a[1] + b[1]) / 2, ri = (b[0] - a[0]) / 2;
    const gdouble own = D.own[k], *o = D.other[k];

    *before = (size2(lr, li) + size2(rr, ri)) / 2;
    *after = gain * D.power[k] *
        (size2(own * lr + o[0] * rr - o[1] * ri,
               own * li + o[0] * ri + o[1] * rr) +
         size2(own * rr + o[0] * lr - o[1] * li,
               own * ri + o[0] * li + o[1] * lr)) / 2;
}

/* A column's power as how tall it is */
static gdouble tall(gdouble power, gdouble hz)
{
    /* a full tone is SIZE / 4 with this window. Music has less the higher it
       is, that would leave the right side empty: 3 dB an octave more. */
    const gdouble db = 10 * log10(power / ((gdouble)SIZE * SIZE / 16) + 1e-12)
        + 3 * log2(hz / 1000);

    return CLAMP((db - FLOOR) / (TOP - FLOOR), 0, 1);
}

static gboolean settle(gdouble *now, gdouble to, gdouble fall)
{
    const gdouble was = *now;

    *now = MAX(to, was - fall);
    return *now != was;
}

gboolean spectrum_update(const EqSettings *s, gdouble lowered,
                         gdouble seconds)
{
    static gdouble v[SIZE][2];
    const gdouble gain = pow(10, -lowered / 10), fall = FALL * seconds;
    const gboolean fresh = P.fresh;
    gboolean news = FALSE;
    guint i, k;

    P.fresh = FALSE;
    for (i = 0; fresh && i < SIZE; ++i) {
        const gfloat *in = P.ring[(P.at + i) % SIZE];
        const gdouble w = 0.5 - 0.5 * cos(2 * G_PI * i / SIZE);
        /* what is not a number would stay for good */
        v[i][0] = isfinite(in[0]) ? in[0] * w : 0;
        v[i][1] = isfinite(in[1]) ? in[1] * w : 0;
    }
    if (fresh) {
        done_to(s);
        fft(v);
    }
    for (i = 0; i < SPECTRUM_COLUMNS; ++i) {
        gdouble before = 0, after = 0, b, a;
        const gdouble x = (gdouble)i / SPECTRUM_PER_BAND;
        const gdouble hz = spectrum_hz(x + 0.5 / SPECTRUM_PER_BAND);

        if (fresh) {
            const gdouble per = (gdouble)SIZE / SPECTRUM_RATE;
            const guint from = MAX(1, (guint)(spectrum_hz(x) * per + 0.5));
            const guint to =
                spectrum_hz(x + 1.0 / SPECTRUM_PER_BAND) * per + 0.5;

            /* the most there is in it, not all: the low columns are thinner
               than what can be told apart */
            for (k = from; k <= MAX(from, to); ++k) {
                bin(v, k, gain, &b, &a);
                before = MAX(before, b);
                after = MAX(after, a);
            }
        }
        news |= settle(&P.before[i], tall(before, hz), fall);
        news |= settle(&P.after[i], tall(after, hz), fall);
    }
    return news;
}
