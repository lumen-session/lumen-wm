/* The drawings of the title bar buttons, at any size. */

/* the flags of the build turn off the checks this is made of */
#undef G_DISABLE_ASSERT

#include "obrender/render.h"
#include "obrender/mask.h"

#include <glib.h>

static gboolean at(const RrPixmapMask *m, gint x, gint y)
{
    const gint stride = (m->width + 7) / 8;
    return !!(m->data[y * stride + x / 8] & (1 << (x % 8)));
}

static const gint sizes[] = { 6, 9, 12, 16, 32 };

static void test_size(void)
{
    guint i;
    gint g, x, y, set;

    for (g = 0; g < RR_NUM_GLYPHS; ++g)
        for (i = 0; i < G_N_ELEMENTS(sizes); ++i) {
            RrPixmapMask *m = RrGlyphNew(NULL, g, sizes[i]);

            g_assert_cmpint(m->width, ==, sizes[i]);
            g_assert_cmpint(m->height, ==, sizes[i]);
            for (set = y = 0; y < m->height; ++y)
                for (x = 0; x < m->width; ++x)
                    set += at(m, x, y);
            g_assert_cmpint(set, >, 0);
            g_assert_cmpint(set, <, sizes[i] * sizes[i]);
            RrPixmapMaskFree(m);
        }
}

/* what Openbox always drew */
static void test_as_before(void)
{
    static const guchar was[RR_NUM_GLYPHS][6] = {
        [RR_GLYPH_CLOSE]         = { 0x33, 0x3f, 0x1e, 0x1e, 0x3f, 0x33 },
        [RR_GLYPH_MAX]           = { 0x3f, 0x3f, 0x21, 0x21, 0x21, 0x3f },
        [RR_GLYPH_MAX_TOGGLED]   = { 0x3e, 0x22, 0x2f, 0x29, 0x39, 0x0f },
        [RR_GLYPH_ICONIFY]       = { 0x00, 0x00, 0x00, 0x00, 0x3f, 0x3f },
        [RR_GLYPH_SHADE]         = { 0x3f, 0x3f, 0x00, 0x00, 0x00, 0x00 },
        [RR_GLYPH_SHADE_TOGGLED] = { 0x3f, 0x3f, 0x00, 0x00, 0x00, 0x00 },
        [RR_GLYPH_DESK]          = { 0x33, 0x33, 0x00, 0x00, 0x33, 0x33 },
        [RR_GLYPH_DESK_TOGGLED]  = { 0x00, 0x1e, 0x1a, 0x16, 0x1e, 0x00 },
    };
    gint g;

    for (g = 0; g < RR_NUM_GLYPHS; ++g) {
        RrPixmapMask *m = RrGlyphNew(NULL, g, 6);
        g_assert_cmpmem(m->data, 6, was[g], 6);
        RrPixmapMaskFree(m);
    }
}

static void test_close(void)
{
    guint i;
    gint x, y;

    for (i = 0; i < G_N_ELEMENTS(sizes); ++i) {
        const gint n = sizes[i];
        RrPixmapMask *m = RrGlyphNew(NULL, RR_GLYPH_CLOSE, n);

        for (y = 0; y < n; ++y)
            for (x = 0; x < n; ++x) {
                g_assert_true(at(m, x, y) == at(m, n - 1 - x, y));
                g_assert_true(at(m, x, y) == at(m, x, n - 1 - y));
            }
        g_assert_true(at(m, 0, 0));
        g_assert_true(at(m, n / 2, n / 2));
        g_assert_false(at(m, n / 2, 0));
        RrPixmapMaskFree(m);
    }
}

static void test_max(void)
{
    guint i;
    gint k;

    for (i = 0; i < G_N_ELEMENTS(sizes); ++i) {
        const gint n = sizes[i];
        RrPixmapMask *m = RrGlyphNew(NULL, RR_GLYPH_MAX, n);

        for (k = 0; k < n; ++k) {
            g_assert_true(at(m, k, 0));
            g_assert_true(at(m, k, n - 1));
            g_assert_true(at(m, 0, k));
            g_assert_true(at(m, n - 1, k));
        }
        g_assert_false(at(m, n / 2, n / 2));
        RrPixmapMaskFree(m);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/glyph/size", test_size);
    g_test_add_func("/glyph/as-before", test_as_before);
    g_test_add_func("/glyph/close", test_close);
    g_test_add_func("/glyph/max", test_max);
    return g_test_run();
}
