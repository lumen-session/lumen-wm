/* The numbers of the equalizer (openbox/equalizer-curve.c) */
#undef G_DISABLE_ASSERT
#include "openbox/equalizer-curve.h"

#include <locale.h>
#include <math.h>
#include <string.h>

#define near(a, b, by) g_assert_cmpfloat(fabs((a) - (b)), <=, by)

/* The defaults with these bands */
static EqSettings with(gint a, gint b, gint c, gint d, gint e, gint f, gint g,
                       gint h)
{
    const gint gains[EQ_BANDS] = { a, b, c, d, e, f, g, h };
    EqSettings s;

    eq_defaults(&s);
    memcpy(s.gains, gains, sizeof gains);
    return s;
}

#define FLAT with(0, 0, 0, 0, 0, 0, 0, 0)
#define FULL with(12, 12, 12, 12, 12, 12, 12, 12)

static void test_response(void)
{
    const EqSettings flat = FLAT, full = FULL;
    const EqSettings mid = with(0, 0, 0, 12, 0, 0, 0, 0);
    const EqSettings cut = with(0, 0, -6, 0, 0, 0, 0, 6);
    gdouble hz;

    for (hz = 20; hz < 20000; hz *= 1.3) near(eq_response(&flat, hz), 0, 1e-9);
    near(eq_response(&mid, 1000), 12, 0.001);
    near(eq_response(&mid, 60), 0, 0.2);
    /* what PipeWire was measured to do */
    near(eq_response(&full, 60), 15.0, 0.1);
    near(eq_response(&full, 150), 17.2, 0.1);
    near(eq_response(&full, 5000), 20.1, 0.1);
    near(eq_response(&cut, 400), -5.98, 0.1);
    near(eq_response(&cut, 15000), 6.02, 0.1);
}

static void test_passes(void)
{
    EqSettings s = FLAT;

    g_assert_cmpint(s.high_hz, ==, 80);
    g_assert_cmpint(s.low_hz, ==, 8000);
    s.high = TRUE;
    near(eq_response(&s, 80), -3.01, 0.05);
    near(eq_response(&s, 40), -12.3, 0.2);
    near(eq_response(&s, 1000), 0, 0.01);
    s.high = FALSE;
    s.low = TRUE;
    near(eq_response(&s, 8000), -3.01, 0.05);
    g_assert_cmpfloat(eq_response(&s, 16000), <, -12);
    near(eq_response(&s, 500), 0, 0.01);

    g_assert_cmpint(eq_pass_step(TRUE, 80, 1), ==, 100);
    g_assert_cmpint(eq_pass_step(TRUE, 80, -1), ==, 60);
    g_assert_cmpint(eq_pass_step(TRUE, 300, 1), ==, 300);
    g_assert_cmpint(eq_pass_step(TRUE, 30, -1), ==, 30);
    g_assert_cmpint(eq_pass_step(FALSE, 8000, 1), ==, 10000);
    g_assert_cmpint(eq_pass_step(FALSE, 2000, -1), ==, 2000);
    /* one that is on no step */
    g_assert_cmpint(eq_pass_step(FALSE, 7000, -1), ==, 6000);
}

static void test_sides(void)
{
    EqSettings s = FLAT;
    gdouble own, other[2];

    eq_sides(&s, 1000, &own, other);
    near(own, 1, 0); near(other[0], 0, 0); near(other[1], 0, 0);
    s.space = EQ_SPACE_MONO;
    eq_sides(&s, 1000, &own, other);
    near(own - other[0], 0, 1e-9);
    near(own + other[0], 1, 1e-9);
    /* what both sides have stays as it was */
    s.space = EQ_SPACE_WIDE;
    eq_sides(&s, 1000, &own, other);
    near(own + other[0], 1, 1e-9);
    g_assert_cmpfloat(own - other[0], >, 1.3);
    /* the low ones cross, the high ones don't */
    s.space = EQ_SPACE_PHONES;
    eq_sides(&s, 60, &own, other);
    g_assert_cmpfloat(hypot(other[0], other[1]), >, 0.2);
    eq_sides(&s, 10000, &own, other);
    g_assert_cmpfloat(hypot(other[0], other[1]), <, 0.01);
}

static void check_headroom(const EqSettings *s)
{
    const gdouble down = eq_headroom(s);
    gdouble hz;

    g_assert_cmpfloat(down, >=, 0);
    for (hz = 5; hz < 23900; hz *= 1.002)
        g_assert_cmpfloat(eq_response(s, hz) - down, <=, 0.01);
}

static void test_headroom(void)
{
    const EqSettings flat = FLAT, full = FULL;
    const EqSettings cuts = with(-3, 0, -12, 0, 0, -1, 0, -6);
    EqSettings one, wide = FLAT;
    guint i;

    near(eq_headroom(&flat), 0, 1e-9);
    near(eq_headroom(&cuts), 0, 0.01);
    check_headroom(&full);
    for (i = 0; i < EQ_BANDS; ++i) {
        one = FLAT;
        one.gains[i] = 7;
        near(eq_headroom(&one), 7, 0.02);
        check_headroom(&one);
        if (i) { one.gains[i - 1] = -12; check_headroom(&one); }
    }
    for (i = 0; i < EQ_PRESETS; ++i) {
        one = FLAT;
        memcpy(one.gains, eq_presets[i].gains, sizeof one.gains);
        check_headroom(&one);
    }
    /* a side can get all of what the other has, turned over */
    wide.space = EQ_SPACE_WIDE;
    near(eq_headroom(&wide), 20 * log10(1.6), 0.01);
}

static void test_loudness(void)
{
    const EqSettings flat = FLAT, full = FULL;
    const EqSettings cuts = with(-6, 0, -12, 0, 0, -3, 0, 0);
    EqSettings one, s = FLAT;
    guint i;

    near(eq_loudness(&flat), 0, 1e-9);
    near(eq_lowered(&flat, TRUE), 0, 1e-9);
    g_assert_cmpfloat(eq_loudness(&cuts), <, 0);
    /* lowering some does not raise the others */
    near(eq_lowered(&cuts, TRUE), 0, 0.01);
    for (i = 0; i < EQ_BANDS; ++i) {
        one = FLAT;
        one.gains[i] = 12;
        g_assert_cmpfloat(eq_loudness(&one), >, 0);
        /* the others keep more than half of what they lost */
        g_assert_cmpfloat(eq_lowered(&one, TRUE), <, 6);
        /* what is left to the limiter */
        g_assert_cmpfloat(eq_lowered(&one, TRUE), >=, eq_headroom(&one) - 9.01);
        near(eq_lowered(&one, FALSE), eq_headroom(&one), 1e-9);
    }
    g_assert_cmpfloat(eq_lowered(&full, TRUE), >=, eq_loudness(&full) - 0.01);
    g_assert_cmpfloat(eq_lowered(&full, TRUE), <, eq_headroom(&full));
    s.high = s.low = TRUE;
    s.space = EQ_SPACE_MONO;
    near(eq_lowered(&s, TRUE), 0, 0.01);
    if (g_test_verbose())
        for (i = 0; i < EQ_BANDS; ++i) {
            one = FLAT; one.gains[i] = 12;
            g_test_message("%s: %.1f", eq_band_label(i), eq_lowered(&one, TRUE));
        }
}

static void test_presets(void)
{
    const EqSettings flat = FLAT;
    gint g[EQ_BANDS];
    guint i;

    g_assert_cmpint(eq_preset_of(flat.gains), ==, 0);
    for (i = 0; i < EQ_PRESETS; ++i) {
        g_assert_cmpint(eq_preset_of(eq_presets[i].gains), ==, i);
        memcpy(g, eq_presets[i].gains, sizeof g);
        g[3] += 1;
        g_assert_cmpint(eq_preset_of(g), ==, -1);
    }
}

#define has(text, what) g_assert_nonnull(strstr(text, what))
#define hasnt(text, what) g_assert_null(strstr(text, what))

static void test_texts(void)
{
    EqSettings s = with(1, -2, 0, 0, 0, 0, 0, 12);
    gchar *p, *c, *plain, *dry;

    s.high = TRUE;
    s.space = EQ_SPACE_MONO;
    /* a comma would be another word to PipeWire. Where there is no such
       locale this checks the rest */
    if (!setlocale(LC_ALL, "es_ES.UTF-8")) setlocale(LC_ALL, "de_DE.UTF-8");
    p = eq_props(&s, FALSE, TRUE);
    dry = eq_props(&s, TRUE, TRUE);
    c = eq_config(&s, "a \"b\\c", FALSE, TRUE);
    g_assert_nonnull(strstr(c, "rtportal.enabled = false"));
    plain = eq_config(&s, NULL, FALSE, FALSE);
    setlocale(LC_ALL, "C");
    has(p, "\"b1L:Gain\" 1.0");
    has(p, "\"b1R:Gain\" 1.0");
    has(p, "\"b2L:Gain\" -2.0");
    has(p, "\"b8R:Gain\" 12.0");
    has(p, "\"preL:Mult\" 0.");
    has(p, "\"hpL:Freq\" 80.0");
    has(p, "\"wayL:Gain 1\" 0.0");
    has(p, "\"wayL:Gain 2\" 1.0");
    has(p, "\"mixR:Gain 2\" 0.5");
    has(p, "\"mixR:Gain 4\" 0.0");
    has(dry, "\"mixR:Gain 1\" 0.0");
    has(dry, "\"mixR:Gain 2\" 0.0");
    hasnt(dry, "\"mixR:Gain 4\" 0.0");
    g_assert_null(strchr(p, ','));
    has(c, "node.name = " EQ_NODE "\n");
    has(c, "filter.smart = true");
    has(c, "filter.smart.target = { node.name = \"a \\\"b\\\\c\" }\n");
    has(c, "\"Freq\" = 2400.0");
    has(c, "\"Gain\" = -2.0");
    has(c, "label = sqrt");
    /* what an older PipeWire does not have */
    hasnt(plain, "sqrt");
    hasnt(plain, "smart.target");
    hasnt(plain, "label = max");
    has(plain, "\"mixL:Out\" \"mixR:Out\"");
    g_assert_null(strchr(c, ','));
    g_free(p);
    g_free(dry);
    g_free(c);
    g_free(plain);
    g_assert_cmpstr(eq_band_label(0), ==, "60");
    g_assert_cmpstr(eq_band_label(4), ==, "2.4k");
    g_assert_cmpstr(eq_band_label(7), ==, "15k");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/equalizer/response", test_response);
    g_test_add_func("/equalizer/passes", test_passes);
    g_test_add_func("/equalizer/sides", test_sides);
    g_test_add_func("/equalizer/loudness", test_loudness);
    g_test_add_func("/equalizer/headroom", test_headroom);
    g_test_add_func("/equalizer/presets", test_presets);
    g_test_add_func("/equalizer/texts", test_texts);
    return g_test_run();
}
