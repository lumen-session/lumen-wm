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
#define VOLUME_ROWS_MAX   64
#define VOLUME_ZOOM_US    300000

typedef enum {
    VOLUME_ROW_TITLE,
    VOLUME_ROW_SLIDER,    /* the mute button, the slider and its number */
    VOLUME_ROW_DEVICE,    /* n is the device's place in its list */
    VOLUME_ROW_NONE,      /* there is no device */
    VOLUME_ROW_RULE,
    VOLUME_ROW_SETTINGS
} VolumeRowType;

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
   never the chosen one. rows has room for VOLUME_ROWS_MAX. */
gint volume_rows(VolumeRow *rows, const guint count[2], const gint chosen[2],
                 gboolean settings, gint max_h, gint *height);

/* The row at y, or NULL */
const VolumeRow *volume_row_at(const VolumeRow *rows, gint n, gint y);

/* The level under x on the slider: 0 to 100 */
gint volume_slider_value(gint x);

#endif
