/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   equalizer-curve.h for the Openbox window manager

   The numbers of the equalizer and what PipeWire is told of them: what needs
   neither a window nor a sound server.
*/

#ifndef __equalizer_curve_h
#define __equalizer_curve_h

#include <glib.h>

#define EQ_BANDS   8
#define EQ_MAX     12           /* dB, up and down */
#define EQ_PRESETS 4
#define EQ_NODE    "lumen_eq"   /* the filter's name in the sound server */

typedef struct {
    const gchar *name;          /* not translated yet */
    gint         gains[EQ_BANDS];
} EqPreset;

extern const EqPreset eq_presets[EQ_PRESETS];

/* gains are EQ_BANDS whole dB, from the lowest band */

/* The preset these are, or -1 */
gint         eq_preset_of(const gint *gains);
/* What they do to a frequency, in dB */
gdouble      eq_response(const gint *gains, gdouble hz);
/* The dB to lower everything by, for the loudest that can come in not to clip */
gdouble      eq_headroom(const gint *gains);
/* The frequency, as short as it fits under its slider */
const gchar *eq_band_label(guint band);

/* The configuration of a "pipewire -c" that is the filter of an output, by its
   name in the sound server, and what "pw-cli set-param" gives its node to
   change it */
gchar       *eq_config(const gint *gains, const gchar *output);
gchar       *eq_props(const gint *gains);

#endif
