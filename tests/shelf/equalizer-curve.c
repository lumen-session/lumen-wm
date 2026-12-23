/* The numbers of the equalizer (openbox/equalizer-curve.c) */
#undef G_DISABLE_ASSERT
#include "openbox/equalizer-curve.h"

#include <locale.h>
#include <math.h>
#include <string.h>

static const gint flat[EQ_BANDS];
static const gint full[EQ_BANDS] = { 12, 12, 12, 12, 12, 12, 12, 12 };

#define near(a, b, by) g_assert_cmpfloat(fabs((a) - (b)), <=, by)

static void test_response(void)
{
    const gint mid[EQ_BANDS] = { 0, 0, 0, 12, 0, 0, 0, 0 };
    const gint cut[EQ_BANDS] = { 0, 0, -6, 0, 0, 0, 0, 6 };
    gdouble hz;

    for (hz = 20; hz < 20000; hz *= 1.3) near(eq_response(flat, hz), 0, 1e-9);
    near(eq_response(mid, 1000), 12, 0.001);
    near(eq_response(mid, 60), 0, 0.2);
    /* what PipeWire was measured to do */
    near(eq_response(full, 60), 15.0, 0.1);
    near(eq_response(full, 150), 17.2, 0.1);
    near(eq_response(full, 5000), 20.1, 0.1);
    near(eq_response(cut, 400), -5.98, 0.1);
    near(eq_response(cut, 15000), 6.02, 0.1);
}

static void check_headroom(const gint *gains)
{
    const gdouble down = eq_headroom(gains);
    gdouble hz;

    g_assert_cmpfloat(down, >=, 0);
    for (hz = 5; hz < 23900; hz *= 1.002)
        g_assert_cmpfloat(eq_response(gains, hz) - down, <=, 0.01);
}

static void test_headroom(void)
{
    const gint cuts[EQ_BANDS] = { -3, 0, -12, 0, 0, -1, 0, -6 };
    gint one[EQ_BANDS];
    guint i;

    near(eq_headroom(flat), 0, 1e-9);
    near(eq_headroom(cuts), 0, 0.01);
    check_headroom(full);
    for (i = 0; i < EQ_BANDS; ++i) {
        memset(one, 0, sizeof one);
        one[i] = 7;
        near(eq_headroom(one), 7, 0.02);
        check_headroom(one);
        if (i) { one[i - 1] = -12; check_headroom(one); }
    }
    for (i = 0; i < EQ_PRESETS; ++i) check_headroom(eq_presets[i].gains);
}

static void test_presets(void)
{
    gint g[EQ_BANDS];
    guint i;

    g_assert_cmpint(eq_preset_of(flat), ==, 0);
    for (i = 0; i < EQ_PRESETS; ++i) {
        g_assert_cmpint(eq_preset_of(eq_presets[i].gains), ==, i);
        memcpy(g, eq_presets[i].gains, sizeof g);
        g[3] += 1;
        g_assert_cmpint(eq_preset_of(g), ==, -1);
    }
}

static void test_texts(void)
{
    const gint g[EQ_BANDS] = { 1, -2, 0, 0, 0, 0, 0, 12 };
    gchar *p, *c;

    /* a comma would be another word to PipeWire. Where there is no such
       locale this checks the rest */
    if (!setlocale(LC_ALL, "es_ES.UTF-8")) setlocale(LC_ALL, "de_DE.UTF-8");
    p = eq_props(g);
    c = eq_config(g, "a \"b\\c");
    setlocale(LC_ALL, "C");
    g_assert_nonnull(strstr(p, "\"b1:Gain\" 1.0 "));
    g_assert_nonnull(strstr(p, "\"b2:Gain\" -2.0 "));
    g_assert_nonnull(strstr(p, "\"b8:Gain\" 12.0 "));
    g_assert_nonnull(strstr(p, "\"pre:Mult\" 0.2"));
    g_assert_null(strchr(p, ','));
    g_assert_nonnull(strstr(c, "node.name = " EQ_NODE "\n"));
    g_assert_nonnull(strstr(c, "filter.smart = true"));
    g_assert_nonnull(strstr(c, "filter.smart.target ="
                            " { node.name = \"a \\\"b\\\\c\" }\n"));
    g_assert_nonnull(strstr(c, "\"Freq\" = 2400.0"));
    g_assert_nonnull(strstr(c, "\"Gain\" = -2.0"));
    g_assert_null(strchr(c, ','));
    g_free(p);
    g_free(c);
    g_assert_cmpstr(eq_band_label(0), ==, "60");
    g_assert_cmpstr(eq_band_label(4), ==, "2.4k");
    g_assert_cmpstr(eq_band_label(7), ==, "15k");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/equalizer/response", test_response);
    g_test_add_func("/equalizer/headroom", test_headroom);
    g_test_add_func("/equalizer/presets", test_presets);
    g_test_add_func("/equalizer/texts", test_texts);
    return g_test_run();
}
