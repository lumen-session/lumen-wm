/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   mask.h for the Openbox window manager
   Copyright (c) 2003-2007   Dana Jansens
   Copyright (c) 2003        Derek Foreman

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

#ifndef __mask_h
#define __mask_h

#include "render.h"
#include "geom.h"

/*! What the buttons of a title bar show, unless the theme has bitmaps */
typedef enum {
    RR_GLYPH_CLOSE,
    RR_GLYPH_MAX,
    RR_GLYPH_MAX_TOGGLED,
    RR_GLYPH_ICONIFY,
    RR_GLYPH_SHADE,
    RR_GLYPH_SHADE_TOGGLED,
    RR_GLYPH_DESK,
    RR_GLYPH_DESK_TOGGLED,
    RR_NUM_GLYPHS
} RrGlyph;

/*! A button's drawing, size pixels each way. At 6, Openbox's own bitmaps */
RrPixmapMask *RrGlyphNew(const RrInstance *inst, RrGlyph glyph, gint size);
/*! Make it larger: a glyph is drawn again at size, a bitmap has each of its
  pixels repeated times times each way. */
void RrPixmapMaskGrow(RrPixmapMask *m, gint size, gint times);

RrPixmapMask *RrPixmapMaskNew(const RrInstance *inst,
                              gint w, gint h, const gchar *data);
void RrPixmapMaskFree(RrPixmapMask *m);
RrPixmapMask *RrPixmapMaskCopy(const RrPixmapMask *src);
/*! Fill the mask's bits with its color, centered in area, into out (an
  opaque ARGB image w by h). */
void RrPixmapMaskDraw(RrPixel32 *out, gint w, gint h,
                      const RrTextureMask *m, const RrRect *area);

#endif
