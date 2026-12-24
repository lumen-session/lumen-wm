/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   equalizer.h for the Openbox window manager

   The equalizer of the default output: a filter of PipeWire's, in a process
   of its own, that WirePlumber puts before that output. Each output has its
   own levels, kept in a file. Nothing here waits for the sound server.
*/

#ifndef __equalizer_h
#define __equalizer_h

#include "equalizer-curve.h"

/* failed is called when the filter does not start, and then it is off. watch
   is given each process that is started: equalizer_child_exited is to be
   called when it ends. */
void equalizer_startup(void (*failed)(void), void (*watch)(GPid pid));
void equalizer_child_exited(GPid pid);
/* Ends the filter too */
void equalizer_shutdown(void);

/* What audio.h tells is other than it was */
void equalizer_follow(void);

/* There can be one for the default output */
gboolean    equalizer_available(void);
gboolean    equalizer_on(void);
const gint *equalizer_gains(void);
const EqSettings *equalizer_settings(void);
/* How much everything is lowered now, in dB */
gdouble     equalizer_lowered(void);

/* Of the default output: heard at once, and saved */
void equalizer_set_on(gboolean on);
void equalizer_set_gain(guint band, gint db);
void equalizer_set_gains(const gint *gains);
void equalizer_set(const EqSettings *settings);
/* While it is TRUE what is heard is the sound without the equalizer, about as
   loud. It is of now, not of the output. */
void equalizer_compare(gboolean compare);
gboolean equalizer_comparing(void);

#endif
