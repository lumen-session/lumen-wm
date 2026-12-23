/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   mask.c for the Openbox window manager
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

#include "render.h"
#include "color.h"
#include "mask.h"
#include "pixels.h"

RrPixmapMask *RrPixmapMaskNew(const RrInstance *inst,
                              gint w, gint h, const gchar *data)
{
    RrPixmapMask *m = g_slice_new(RrPixmapMask);
    m->inst = inst;
    m->width = w;
    m->height = h;
    /* round up to nearest byte */
    m->data = g_memdup(data, (w + 7) / 8 * h);
    m->glyph = -1;
    return m;
}

#define GLYPH_SMALL 6

/* as Openbox drew them, for buttons as small as its own */
static const guchar small_glyphs[RR_NUM_GLYPHS][GLYPH_SMALL] = {
    [RR_GLYPH_CLOSE]         = { 0x33, 0x3f, 0x1e, 0x1e, 0x3f, 0x33 },
    [RR_GLYPH_MAX]           = { 0x3f, 0x3f, 0x21, 0x21, 0x21, 0x3f },
    [RR_GLYPH_MAX_TOGGLED]   = { 0x3e, 0x22, 0x2f, 0x29, 0x39, 0x0f },
    [RR_GLYPH_ICONIFY]       = { 0x00, 0x00, 0x00, 0x00, 0x3f, 0x3f },
    [RR_GLYPH_SHADE]         = { 0x3f, 0x3f, 0x00, 0x00, 0x00, 0x00 },
    [RR_GLYPH_SHADE_TOGGLED] = { 0x3f, 0x3f, 0x00, 0x00, 0x00, 0x00 },
    [RR_GLYPH_DESK]          = { 0x33, 0x33, 0x00, 0x00, 0x33, 0x33 },
    [RR_GLYPH_DESK_TOGGLED]  = { 0x00, 0x1e, 0x1a, 0x16, 0x1e, 0x00 },
};

/* the outline of a square of side s at x, y, of lines t wide */
static gboolean on_square(gint px, gint py, gint x, gint y, gint s, gint t)
{
    px -= x;
    py -= y;
    return px >= 0 && py >= 0 && px < s && py < s &&
        (px < t || py < t || px >= s - t || py >= s - t);
}

/* whether a glyph of n pixels each way has the one at x, y */
static gboolean glyph_has(RrGlyph glyph, gint n, gint x, gint y)
{
    const gint t = MAX(1, (n + 3) / 6);     /* how wide its lines are */
    const gint third = n / 3, small = n - third;

    switch (glyph) {
    case RR_GLYPH_CLOSE:
        return ABS(x - y) < t || ABS(x + y - (n - 1)) < t;
    case RR_GLYPH_MAX:
        return on_square(x, y, 0, 0, n, t);
    case RR_GLYPH_MAX_TOGGLED:
        /* a window in front of another, which shows above and beside it */
        if (x < small && y >= third)
            return on_square(x, y, 0, third, small, t);
        return on_square(x, y, third, 0, small, t);
    case RR_GLYPH_ICONIFY:
        return y >= n - t;
    case RR_GLYPH_SHADE:
    case RR_GLYPH_SHADE_TOGGLED:
        return y < t;
    case RR_GLYPH_DESK:
        return (x < third || x >= small) && (y < third || y >= small);
    case RR_GLYPH_DESK_TOGGLED:
        return on_square(x, y, n / 6, n / 6, n - 2 * (n / 6), t);
    case RR_NUM_GLYPHS:
        break;
    }
    g_assert_not_reached();
    return FALSE;
}

RrPixmapMask *RrGlyphNew(const RrInstance *inst, RrGlyph glyph, gint size)
{
    RrPixmapMask *m;

    m = RrPixmapMaskNew(inst, GLYPH_SMALL, GLYPH_SMALL,
                        (const gchar*)small_glyphs[glyph]);
    m->glyph = glyph;
    if (size > GLYPH_SMALL)
        RrPixmapMaskGrow(m, size, 1);
    return m;
}

void RrPixmapMaskGrow(RrPixmapMask *m, gint size, gint times)
{
    const gint w = m->glyph < 0 ? m->width * times : size;
    const gint h = m->glyph < 0 ? m->height * times : size;
    const gint from = (m->width + 7) / 8, to = (w + 7) / 8;
    gchar *data = g_malloc0(to * h);
    gint x, y;

    for (y = 0; y < h; ++y)
        for (x = 0; x < w; ++x)
            if (m->glyph < 0 ?
                (m->data[y / times * from + x / times / 8] &
                 (1 << (x / times % 8))) :
                glyph_has(m->glyph, size, x, y))
                data[y * to + x / 8] |= 1 << (x % 8);
    g_free(m->data);
    m->data = data;
    m->width = w;
    m->height = h;
}

void RrPixmapMaskFree(RrPixmapMask *m)
{
    if (m) {
        g_free(m->data);
        g_slice_free(RrPixmapMask, m);
    }
}

void RrPixmapMaskDraw(RrPixel32 *out, gint w, gint h,
                      const RrTextureMask *m, const RrRect *area)
{
    RrPixels p = { out, w, h };
    RrPixel32 c;
    gint x, y, i, j, stride;

    if (m->mask == NULL) return; /* no mask given */

    x = area->x + (area->width - m->mask->width) / 2;
    y = area->y + (area->height - m->mask->height) / 2;

    if (x < 0) x = 0;
    if (y < 0) y = 0;

    /* the bitmap's rows are whole bytes, least significant bit first */
    c = RrPixelOf(m->color);
    stride = (m->mask->width + 7) / 8;
    for (j = 0; j < m->mask->height; ++j)
        for (i = 0; i < m->mask->width; ++i)
            if (m->mask->data[j * stride + i / 8] & (1 << (i % 8)))
                RrPixelPut(&p, x + i, y + j, c);
}

RrPixmapMask *RrPixmapMaskCopy(const RrPixmapMask *src)
{
    RrPixmapMask *m = g_slice_new(RrPixmapMask);
    m->inst = src->inst;
    m->width = src->width;
    m->height = src->height;
    /* round up to nearest byte */
    m->data = g_memdup(src->data, (src->width + 7) / 8 * src->height);
    m->glyph = src->glyph;
    return m;
}
