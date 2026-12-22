/* The measures of the volume's panel (openbox/volume-panel.c) */
#undef G_DISABLE_ASSERT
#include "openbox/volume-panel.h"

static void test_step(void)
{
    g_assert_cmpint(volume_step(40, 5), ==, 45);
    g_assert_cmpint(volume_step(98, 5), ==, 100);
    g_assert_cmpint(volume_step(3, -5), ==, 0);
    /* over 100 because another program put it there */
    g_assert_cmpint(volume_step(120, 5), ==, 120);
    g_assert_cmpint(volume_step(120, -5), ==, 115);
}

static void test_zoom(void)
{
    gdouble s0, s1, a0, a1;

    g_assert_true(volume_zoom(0, 1, &s0, &a0));
    g_assert_true(volume_zoom(150000, 1, &s1, &a1));
    g_assert_cmpfloat(s0, ==, 1);
    g_assert_cmpfloat(s1, >, s0);
    g_assert_cmpfloat(a1, <, a0);
    g_assert_true(volume_zoom(0, -1, &s0, &a0));
    g_assert_true(volume_zoom(150000, -1, &s1, &a1));
    /* it falls from around its place, where it is seen */
    g_assert_cmpfloat(s0, >, 1.5);
    g_assert_cmpfloat(s1, <, s0);
    g_assert_cmpfloat(a1, <, a0);
    g_assert_true(volume_zoom(299999, -1, &s1, &a1));
    g_assert_cmpfloat(a1, <, 0.01);
    g_assert_cmpfloat(s1, >, 0);
    g_assert_cmpfloat(s1, <, 1);
    g_assert_false(volume_zoom(300000, 1, &s1, &a1));
}

static void test_rows(void)
{
    VolumeRow r[VOLUME_ROWS_MAX];
    const guint count[2] = { 3, 2 };
    const gint chosen[2] = { 1, 0 };
    const VolumeRowType want[] = {
        VOLUME_ROW_TITLE, VOLUME_ROW_SLIDER, VOLUME_ROW_DEVICE,
        VOLUME_ROW_DEVICE, VOLUME_ROW_DEVICE, VOLUME_ROW_RULE,
        VOLUME_ROW_TITLE, VOLUME_ROW_SLIDER, VOLUME_ROW_DEVICE,
        VOLUME_ROW_DEVICE, VOLUME_ROW_RULE, VOLUME_ROW_SETTINGS
    };
    gint i, h, n = volume_rows(r, count, chosen, TRUE, 1000, &h);

    g_assert_cmpint(n, ==, G_N_ELEMENTS(want));
    for (i = 0; i < n; ++i) {
        g_assert_cmpint(r[i].type, ==, want[i]);
        g_assert_cmpint(r[i].kind, ==, i > 5 ? 1 : 0);
        if (i) g_assert_cmpint(r[i].y, ==, r[i - 1].y + r[i - 1].h);
        g_assert_true(volume_row_at(r, n, r[i].y) == &r[i]);
    }
    g_assert_cmpint(h, ==, r[n - 1].y + r[n - 1].h + VOLUME_PANEL_PAD);
    g_assert_null(volume_row_at(r, n, h - 1));
    g_assert_null(volume_row_at(r, n, 0));
    /* without lumen-settings its row goes, and the rule before it */
    n = volume_rows(r, count, chosen, FALSE, 1000, &h);
    g_assert_cmpint(n, ==, G_N_ELEMENTS(want) - 2);
}

static void test_no_devices(void)
{
    VolumeRow r[VOLUME_ROWS_MAX];
    const guint count[2] = { 0, 0 };
    const gint chosen[2] = { -1, -1 };
    gint h, n = volume_rows(r, count, chosen, FALSE, 1000, &h);

    g_assert_cmpint(n, ==, 5);
    g_assert_cmpint(r[1].type, ==, VOLUME_ROW_NONE);
    g_assert_cmpint(r[4].type, ==, VOLUME_ROW_NONE);
}

static void test_too_many(void)
{
    VolumeRow r[VOLUME_ROWS_MAX];
    const guint count[2] = { 200, 200 };
    const gint chosen[2] = { 150, 3 };
    gint i, h, kind, max;

    for (max = 400; max < 5000; max += 150) {
        gint n = volume_rows(r, count, chosen, TRUE, max, &h);
        g_assert_cmpint(n, <=, VOLUME_ROWS_MAX);
        g_assert_cmpint(h, <=, max);
        for (kind = 0; kind < 2; ++kind) {
            gboolean found = FALSE;
            for (i = 0; i < n; ++i)
                if (r[i].type == VOLUME_ROW_DEVICE && r[i].kind == kind &&
                    r[i].n == chosen[kind]) found = TRUE;
            g_assert_true(found);
        }
    }
}

static void test_slider(void)
{
    g_assert_cmpint(volume_slider_value(VOLUME_SLIDER_X), ==, 0);
    g_assert_cmpint(volume_slider_value(-50), ==, 0);
    g_assert_cmpint(volume_slider_value(VOLUME_SLIDER_X + VOLUME_SLIDER_W / 2),
                    ==, 50);
    g_assert_cmpint(volume_slider_value(VOLUME_SLIDER_X + VOLUME_SLIDER_W),
                    ==, 100);
    g_assert_cmpint(volume_slider_value(5000), ==, 100);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/volume/step", test_step);
    g_test_add_func("/volume/zoom", test_zoom);
    g_test_add_func("/volume/rows", test_rows);
    g_test_add_func("/volume/no-devices", test_no_devices);
    g_test_add_func("/volume/too-many", test_too_many);
    g_test_add_func("/volume/slider", test_slider);
    return g_test_run();
}
