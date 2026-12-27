/* The silk and the dust (openbox/backend-wlr-cloth.c): what is drawn has to
   end flat, stay inside what is damaged, and go away. */

#include "backend-wlr-cloth.h"

#include <glib.h>
#include <math.h>

static void flat_after_drag(void)
{
    struct lw_cloth c = { .strength = 0.75, .last_pos = { { 100, 100 } } };
    const ivec2 size = { { 800, 500 } };
    ivec2 pos = { { 100, 100 } };
    double most = 0, x, y, light;
    int i;

    for (i = 0; i < 60; ++i) {
        pos.x += 15;
        g_assert_false(lw_cloth_update(&c, pos, size, 1 / 60.0));
        c.active = true;
        c.last_pos = pos;
        most = MAX(most, lw_cloth_reach(&c));
        /* the top edge goes with the window */
        lw_cloth_at(&c, 0.5, 0, &x, &y, &light);
        g_assert_cmpfloat(hypot(x, y), <, 0.5);
        lw_cloth_at(&c, 0.3, 0.9, &x, &y, &light);
        g_assert_cmpfloat(MAX(fabs(x), fabs(y)), <=, lw_cloth_reach(&c));
        g_assert_true(isfinite(x) && isfinite(y) && isfinite(light));
    }
    g_assert_cmpfloat(most, >, 10);
    for (i = 0; !lw_cloth_update(&c, pos, size, 1 / 60.0); ++i)
        g_assert_cmpint(i, <, 120);
    g_assert_cmpfloat(lw_cloth_reach(&c), <, 1);
}

static void dust_goes(void)
{
    struct lw_dust d = { .size = { { 640, 400 } }, .seed = 7 };
    const int cell = lw_dust_cell(&d);
    double dx, dy, s, a, left, right, up, down;
    int i, x, y, there = 0;

    for (i = 0; i <= 20; ++i) {
        d.progress = i / 20.0;
        lw_dust_reach(d.progress, &left, &right, &up, &down);
        there = 0;
        for (y = 0; y * cell < 400; ++y)
            for (x = 0; x * cell < 640; ++x) {
                if (!lw_dust_speck(&d, x, y, &dx, &dy, &s, &a)) continue;
                ++there;
                g_assert_true(dx >= -left - 1 && dx <= right + 1);
                g_assert_true(dy >= -up - 1 && dy <= down + 1);
                if (!i) g_assert_true(a == 1 && dx == 0 && dy == 0);
            }
        if (!i) g_assert_cmpint(there, >, 5000);
    }
    g_assert_cmpint(there, <, 100);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/cloth/flat-after-drag", flat_after_drag);
    g_test_add_func("/dust/goes", dust_goes);
    return g_test_run();
}
