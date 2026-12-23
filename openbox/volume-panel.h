/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   volume-panel.h for the Openbox window manager

   The measures of the volume's panel and of its zoom on the shelf: what
   needs neither a window nor a sound server. The kinds are ObAudioKind's.
*/

#ifndef __volume_panel_h
#define __volume_panel_h

#include <glib.h>

#define VOLUME_PANEL_W    300
#define VOLUME_PANEL_PAD  10
#define VOLUME_SLIDER_X   (VOLUME_PANEL_PAD + 40)   /* where the track starts */
#define VOLUME_SLIDER_W   178
#define VOLUME_PRESET_W   70
#define VOLUME_EFFECT_W   93
#define VOLUME_EFFECT_ROW 3
#define VOLUME_ROWS_MAX   64
#define VOLUME_ZOOM_US    300000

typedef enum {
    VOLUME_ROW_TITLE,
    VOLUME_ROW_SLIDER,    /* the mute button, the slider and its number */
    VOLUME_ROW_DEVICE,    /* n is the device's place in its list */
    VOLUME_ROW_NONE,      /* there is no device */
    VOLUME_ROW_RULE,
    VOLUME_ROW_SETTINGS,
    VOLUME_ROW_EQ,        /* the equalizer's name and its switch, */
    VOLUME_ROW_GRAPH,     /* its graph, */
    VOLUME_ROW_PRESETS,   /* its presets side by side, */
    VOLUME_ROW_BANDS,     /* its bands, */
    VOLUME_ROW_EFFECTS    /* and its effects, in two rows: n */
} VolumeRowType;

typedef enum {
    VOLUME_EQ_NONE,       /* there can't be an equalizer */
    VOLUME_EQ_OFF,
    VOLUME_EQ_ON
} VolumeEq;

/* As they are in their rows, three in each */
typedef enum {
    VOLUME_EFFECT_HIGH,
    VOLUME_EFFECT_LOW,
    VOLUME_EFFECT_WIDE,
    VOLUME_EFFECT_MONO,
    VOLUME_EFFECT_PHONES,
    VOLUME_EFFECT_COMPARE,
    VOLUME_EFFECTS
} VolumeEffect;

typedef struct {
    VolumeRowType type;
    gint          kind, n;
    gint          y, h;
} VolumeRow;

/* The level by per cent away: never raised over 100 nor under 0. One that is
   over 100 already stays where it is when it should go up. */
gint volume_step(gint now, gint by);

/* How the copy that zooms looks elapsed microseconds after the volume went up
   (dir > 0) or down. FALSE when it is over. */
gboolean volume_zoom(gint64 elapsed, gint dir, gdouble *scale, gdouble *alpha);

/* The panel's rows, from the top, for the devices of each kind (chosen: the
   default one, or -1), no taller than max_h: then some devices are left out,
   never the chosen one, and of the equalizer its graph, then its effects and
   then its bands when not even those fit.
   rows has room for VOLUME_ROWS_MAX. */
gint volume_rows(VolumeRow *rows, const guint count[2], const gint chosen[2],
                 VolumeEq eq, gboolean settings, gint max_h, gint *height);

/* The row at y, or NULL */
const VolumeRow *volume_row_at(const VolumeRow *rows, gint n, gint y);

/* The level under x on the slider: 0 to 100 */
gint volume_slider_value(gint x);

/* The equalizer: the band whose column x is in, or -1, and its middle; the dB
   at y in the row of the bands, to -12 and 12, and where they are; the preset
   at x, or -1 */
gint volume_band_at(gint x);
gint volume_band_x(gint band);
gint volume_band_value(const VolumeRow *row, gint y);
gint volume_band_y(const VolumeRow *row, gint db);
gint volume_preset_at(gint x);
/* The effect at x in one of their rows, or -1; and where one is */
gint volume_effect_at(const VolumeRow *row, gint x);
gint volume_effect_x(VolumeEffect effect);

#endif
