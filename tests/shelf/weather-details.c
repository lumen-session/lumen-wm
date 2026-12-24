/* Test what the weather's command prints for its card */
#undef G_DISABLE_ASSERT
#include "openbox/weather-details.h"

static void test_all(void)
{
    WeatherDetails *w = weather_details(
        "27°\nNublado\nJue|29°|sun\nVie|30°|sun\nSáb|28°|cloud\n\n"
        "fact|Humedad|81%\nfact| Viento | 19 km/h \n"
        "hour|21h|26°|cloud\nday|Jue|sun|14°|29°|0%\n"
        "foot|Sol 06:32 – 20:54\n");

    g_assert_nonnull(w);
    g_assert_cmpint(w->n_facts, ==, 2);
    g_assert_cmpstr(w->facts[1].name, ==, "Viento");
    g_assert_cmpstr(w->facts[1].value, ==, "19 km/h");
    g_assert_cmpint(w->n_hours, ==, 1);
    g_assert_cmpstr(w->hours[0].glyph, ==, "cloud");
    g_assert_cmpint(w->n_days, ==, 1);
    g_assert_cmpstr(w->days[0].low, ==, "14°");
    g_assert_cmpstr(w->days[0].rain, ==, "0%");
    g_assert_cmpstr(w->foot, ==, "Sol 06:32 – 20:54");
    weather_details_free(w);
}

/* the commands of before have no empty line, and no card */
static void test_none(void)
{
    g_assert_null(weather_details(NULL));
    g_assert_null(weather_details(""));
    g_assert_null(weather_details("27°\nNublado\nJue|29°|sun"));
    g_assert_null(weather_details("27°\nNublado\nfact|a|b"));
    g_assert_null(weather_details("27°\nNublado\n\nwhatever\nday|Jue\n|||\n"));
    weather_details_free(NULL);
}

static void test_too_many(void)
{
    GString *s = g_string_new("27°\nNublado\n\n");
    WeatherDetails *w;
    gint i;

    for (i = 0; i < 50; ++i)
        g_string_append(s, "fact|a|b\nhour|a|b|c\nday|a|b|c|d|e\nfoot|x\n");
    w = weather_details(s->str);
    g_assert_cmpint(w->n_facts, ==, WEATHER_FACTS);
    g_assert_cmpint(w->n_hours, ==, WEATHER_HOURS);
    g_assert_cmpint(w->n_days, ==, WEATHER_DAYS);
    weather_details_free(w);
    g_string_free(s, TRUE);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/weather/details", test_all);
    g_test_add_func("/weather/none", test_none);
    g_test_add_func("/weather/too-many", test_too_many);
    return g_test_run();
}
