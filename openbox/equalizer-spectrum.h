/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   equalizer-spectrum.h for the Openbox window manager

   What the graph of the equalizer shows: how much there is of each frequency
   before it, and after, that is computed. Needs no sound server.
*/

#ifndef __equalizer_spectrum_h
#define __equalizer_spectrum_h

#include "equalizer-curve.h"

#define SPECTRUM_PER_BAND 7
#define SPECTRUM_COLUMNS  (EQ_BANDS * SPECTRUM_PER_BAND)
#define SPECTRUM_RATE     48000

/* The sound that comes in: pairs of the left and the right one */
void     spectrum_feed(const gfloat *samples, guint frames);
void     spectrum_reset(void);

/* Takes what came in since the last time, or lets what there was fall when
   nothing did; seconds: since then. lowered: the dB that the whole is. FALSE
   when all is as it was. */
gboolean spectrum_update(const EqSettings *s, gdouble lowered,
                         gdouble seconds);

/* From 0 to 1, SPECTRUM_COLUMNS of them */
const gdouble *spectrum_before(void);
const gdouble *spectrum_after(void);

/* The frequency at x, that counts in bands: 0.5 is the middle of the first
   one's column, where its frequency is */
gdouble  spectrum_hz(gdouble x);

#endif
