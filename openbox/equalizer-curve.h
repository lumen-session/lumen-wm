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

typedef enum {
    EQ_SPACE_NONE,
    EQ_SPACE_WIDE,      /* what differs between the sides, louder */
    EQ_SPACE_MONO,
    EQ_SPACE_PHONES,    /* the low sounds of each side a little in the other */
    EQ_SPACES
} EqSpace;

/* What an output has. No holes in it: it is compared as memory. */
typedef struct {
    gint     gains[EQ_BANDS];   /* whole dB, from the lowest band */
    gboolean high, low;         /* the passes, and where each starts */
    gint     high_hz, low_hz;
    EqSpace  space;
} EqSettings;

void         eq_defaults(EqSettings *s);
/* The preset these are, or -1 */
gint         eq_preset_of(const gint *gains);
/* The next frequency a pass can have, up or down, or the same at the end */
gint         eq_pass_step(gboolean high, gint hz, gint dir);
/* The frequency, as short as it fits under its slider */
const gchar *eq_band_label(guint band);
gint         eq_band_hz(guint band);

/* What the bands and the passes do to a frequency, in dB */
gdouble      eq_response(const EqSettings *s, gdouble hz);
/* How much of its own side each side gets, and of the other one, that is a
   complex number */
void         eq_sides(const EqSettings *s, gdouble hz, gdouble *own,
                      gdouble other[2]);
/* In dB, before anything is lowered: how much louder it is heard, and the most
   that anything that comes in can grow */
gdouble      eq_loudness(const EqSettings *s);
gdouble      eq_headroom(const EqSettings *s);
/* The dB everything is lowered by. With a limiter it is what keeps the sound
   as loud as it was; without, what keeps the loudest from clipping. */
gdouble      eq_lowered(const EqSettings *s, gboolean limiter);

/* The configuration of a "pipewire -c" that is the filter of an output, by its
   name in the sound server, and what "pw-cli set-param" gives its node to
   change it. No output: the default one, but not for the programs that were
   given it by name. compare: the sound as it comes in, about as loud. */
gchar       *eq_config(const EqSettings *s, const gchar *output,
                       gboolean compare, gboolean limiter);
gchar       *eq_props(const EqSettings *s, gboolean compare, gboolean limiter);

#endif
