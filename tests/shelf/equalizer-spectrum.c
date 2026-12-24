/* The equalizer's graph (openbox/equalizer-spectrum.c) */
#undef G_DISABLE_ASSERT
#include "openbox/equalizer-spectrum.h"

#include <math.h>
#include <string.h>

#define N 4800

static void tone(gdouble hz, gdouble left, gdouble right)
{
    static gfloat s[N][2];
    guint i;

    for (i = 0; i < N; ++i) {
        const gdouble v = sin(2 * G_PI * hz * i / SPECTRUM_RATE);
        s[i][0] = v * left;
        s[i][1] = v * right;
    }
    spectrum_feed(s[0], N);
}

static gint highest(const gdouble *v)
{
    gint i, top = 0;

    for (i = 1; i < SPECTRUM_COLUMNS; ++i) if (v[i] > v[top]) top = i;
    return top;
}

static void test_columns(void)
{
    guint i;

    for (i = 0; i < EQ_BANDS; ++i)
        g_assert_cmpfloat(fabs(spectrum_hz(i + 0.5) / eq_band_hz(i) - 1), <,
                          1e-9);
    for (i = 1; i <= SPECTRUM_COLUMNS; ++i)
        g_assert_cmpfloat(spectrum_hz((gdouble)i / SPECTRUM_PER_BAND), >=,
                          spectrum_hz((i - 1.0) / SPECTRUM_PER_BAND));
}

static void test_tones(void)
{
    EqSettings s;
    guint i;

    eq_defaults(&s);
    /* each in the column of its own slider */
    for (i = 0; i < EQ_BANDS; ++i) {
        spectrum_reset();
        tone(eq_band_hz(i), 0.1, 0.1);
        g_assert_true(spectrum_update(&s, 0, 0.03));
        g_assert_cmpint(highest(spectrum_before()) / SPECTRUM_PER_BAND, ==, i);
        /* flat: the same */
        g_assert_cmpfloat(fabs(spectrum_before()[i * SPECTRUM_PER_BAND + 3] -
                               spectrum_after()[i * SPECTRUM_PER_BAND + 3]), <,
                          1e-6);
    }
}

/* How much taller after than before, at a band's column, in dB */
static gdouble taller(guint band)
{
    const guint i = band * SPECTRUM_PER_BAND + 3;

    return (spectrum_after()[i] - spectrum_before()[i]) * 66;
}

static void test_after(void)
{
    EqSettings s;

    eq_defaults(&s);
    s.gains[3] = 12;
    spectrum_reset();
    tone(1000, 0.02, 0.02);
    spectrum_update(&s, 0, 0.03);
    g_assert_cmpfloat(fabs(taller(3) - 12), <, 0.2);
    spectrum_reset();
    tone(1000, 0.02, 0.02);
    spectrum_update(&s, 4, 0.03);
    g_assert_cmpfloat(fabs(taller(3) - 8), <, 0.2);
    spectrum_reset();
    tone(60, 0.05, 0.05);
    spectrum_update(&s, 0, 0.03);
    g_assert_cmpfloat(fabs(taller(0)), <, 0.3);

    /* what the sides have against each other is gone in mono */
    eq_defaults(&s);
    s.space = EQ_SPACE_MONO;
    spectrum_reset();
    tone(1000, 0.1, -0.1);
    spectrum_update(&s, 0, 0.03);
    g_assert_cmpfloat(spectrum_before()[3 * SPECTRUM_PER_BAND + 3], >, 0.5);
    g_assert_cmpfloat(spectrum_after()[3 * SPECTRUM_PER_BAND + 3], ==, 0);
    /* one side alone is half on each */
    spectrum_reset();
    tone(1000, 0.1, 0);
    spectrum_update(&s, 0, 0.03);
    g_assert_cmpfloat(fabs(taller(3) + 3), <, 0.1);
}

static void test_falls(void)
{
    static const gfloat bad[2][2] = { { NAN, INFINITY }, { 1e30f, -INFINITY } };
    EqSettings s;
    gdouble was;
    gint i;

    eq_defaults(&s);
    spectrum_reset();
    g_assert_false(spectrum_update(&s, 0, 0.03));
    tone(1000, 0.5, 0.5);
    spectrum_update(&s, 0, 0.03);
    was = spectrum_before()[24];
    g_assert_cmpfloat(was, >, 0.5);
    /* nothing comes: down slowly, and then nothing is left to draw */
    g_assert_true(spectrum_update(&s, 0, 0.03));
    g_assert_cmpfloat(spectrum_before()[24], <, was);
    g_assert_cmpfloat(spectrum_before()[24], >, was - 0.1);
    for (i = 0; i < 40; ++i) spectrum_update(&s, 0, 0.03);
    g_assert_false(spectrum_update(&s, 0, 0.03));
    for (i = 0; i < SPECTRUM_COLUMNS; ++i)
        g_assert_cmpfloat(spectrum_before()[i], ==, 0);

    spectrum_feed(bad[0], 2);
    spectrum_update(&s, 0, 0.03);
    for (i = 0; i < SPECTRUM_COLUMNS; ++i)
        g_assert_true(spectrum_after()[i] >= 0 && spectrum_after()[i] <= 1);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/spectrum/columns", test_columns);
    g_test_add_func("/spectrum/tones", test_tones);
    g_test_add_func("/spectrum/after", test_after);
    g_test_add_func("/spectrum/falls", test_falls);
    return g_test_run();
}
