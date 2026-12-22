/* The rows and the texts of the Bluetooth panel (openbox/bluetooth-panel.c) */

#undef G_DISABLE_ASSERT
#include "openbox/bluetooth-panel.h"
#include "openbox/panel-common.h"
#include <string.h>

static gint count(const BtRow *r, gint n, BtRowType t)
{
    gint i, c = 0;
    for (i = 0; i < n; ++i) c += r[i].type == t;
    return c;
}

static void check(const BtRow *r, gint n, gint h, gint max_h)
{
    gint i;
    g_assert_cmpint(n, >, 0);
    g_assert_cmpint(n, <=, BT_ROWS_MAX);
    for (i = 0; i < n; ++i) {
        g_assert_cmpint(r[i].h, >, 0);
        if (i) g_assert_cmpint(r[i].y, ==, r[i-1].y + r[i-1].h);
        g_assert_true(bt_row_at(r, n, r[i].y) == &r[i]);
        g_assert_true(bt_row_at(r, n, r[i].y + r[i].h - 1) == &r[i]);
    }
    g_assert_cmpint(r[n-1].y + r[n-1].h + BT_PANEL_PAD, ==, h);
    g_assert_cmpint(h, <=, max_h);
    g_assert_null(bt_row_at(r, n, r[0].y - 1));
    g_assert_null(bt_row_at(r, n, h - 1));
}

static void test_rows(void)
{
    BtRow r[BT_ROWS_MAX];
    BtView v = { TRUE, TRUE, FALSE, FALSE, FALSE, 3 };
    gint h, n = bt_rows(r, &v, 900, &h);

    check(r, n, h, 900);
    g_assert_cmpint(r[0].type, ==, BT_ROW_POWER);
    g_assert_cmpint(count(r, n, BT_ROW_DEVICE), ==, 3);
    g_assert_cmpint(r[1].n, ==, 0);
    g_assert_cmpint(r[3].n, ==, 2);
    g_assert_cmpint(count(r, n, BT_ROW_SEARCH), ==, 1);
    g_assert_cmpint(r[n-1].type, ==, BT_ROW_SETTINGS);

    v.settings = FALSE;
    n = bt_rows(r, &v, 900, &h);
    g_assert_cmpint(r[n-1].type, ==, BT_ROW_SEARCH);

    v.devices = 0;
    n = bt_rows(r, &v, 900, &h);
    check(r, n, h, 900);
    g_assert_cmpint(count(r, n, BT_ROW_NONE), ==, 1);

    /* off: only the switch, and the settings */
    v.powered = FALSE; v.devices = 3; v.settings = TRUE;
    n = bt_rows(r, &v, 900, &h);
    check(r, n, h, 900);
    g_assert_cmpint(count(r, n, BT_ROW_DEVICE), ==, 0);
    g_assert_cmpint(count(r, n, BT_ROW_NONE), ==, 0);
    g_assert_cmpint(count(r, n, BT_ROW_SEARCH), ==, 0);
    g_assert_cmpint(r[n-1].type, ==, BT_ROW_SETTINGS);
}

static void test_many(void)
{
    BtRow r[BT_ROWS_MAX];
    BtView v = { TRUE, TRUE, FALSE, FALSE, FALSE, 500 };
    gint h, n = bt_rows(r, &v, 400, &h);

    check(r, n, h, 400);
    g_assert_cmpint(count(r, n, BT_ROW_DEVICE), >, 3);
    g_assert_cmpint(r[1].n, ==, 0);
    g_assert_cmpint(r[n-1].type, ==, BT_ROW_SETTINGS);
    n = bt_rows(r, &v, 100000, &h);     /* no more than fit in rows */
    check(r, n, h, 100000);
    g_assert_cmpint(r[n-1].type, ==, BT_ROW_SETTINGS);
}

static void test_asking(void)
{
    BtRow r[BT_ROWS_MAX];
    BtView v = { TRUE, TRUE, TRUE, TRUE, TRUE, 3 };
    gint h, n = bt_rows(r, &v, 900, &h);

    check(r, n, h, 900);
    g_assert_cmpint(n, ==, 4);
    g_assert_cmpint(r[0].type, ==, BT_ROW_NAME);
    g_assert_cmpint(r[2].type, ==, BT_ROW_CODE);
    g_assert_cmpint(r[3].type, ==, BT_ROW_BUTTONS);
    v.code = FALSE;
    g_assert_cmpint(bt_rows(r, &v, 900, &h), ==, 3);
}

static void label(const gchar *name, const gchar *want)
{
    gchar *l = panel_label(name, "AA:BB");
    g_assert_cmpstr(l, ==, want);
    g_free(l);
}

static void test_label(void)
{
    gchar *l, *big = g_strnfill(248, 'x');

    label("Auriculares de Ana", "Auriculares de Ana");
    label("a\nb\tc\r", "a b c");
    label("  two   words ", "two words");
    label("<b>x</b> & y", "<b>x</b> & y");      /* drawn as text */
    label("\xe2\x80\xaegnp.exe\xe2\x80\x8f", "gnp.exe");  /* no turning over */
    label(NULL, "AA:BB");
    label("", "AA:BB");
    label(" \n\xe2\x80\x8b", "AA:BB");
    l = panel_label("bad\xff\xfename", "AA:BB");
    g_assert_true(g_utf8_validate(l, -1, NULL));
    g_free(l);
    l = panel_label(big, "AA:BB");
    g_assert_cmpint(g_utf8_strlen(l, -1), ==, PANEL_NAME_MAX);
    g_assert_true(g_str_has_suffix(l, "\xe2\x80\xa6"));
    g_free(l); g_free(big);
}

static void test_order(void)
{
    g_assert_cmpint(bt_order(TRUE, "z", FALSE, "a"), <, 0);
    g_assert_cmpint(bt_order(FALSE, "a", TRUE, "z"), >, 0);
    g_assert_cmpint(bt_order(TRUE, "alpha", TRUE, "Beta"), <, 0);
    g_assert_cmpint(bt_order(TRUE, "a", TRUE, "a"), ==, 0);
}

#define E "org.bluez.Error."
static void test_errors(void)
{
    const gchar *any = bt_error_text(E "Failed", "whatever");

    g_assert_nonnull(any);
    g_assert_nonnull(bt_error_text(NULL, NULL));
    g_assert_null(bt_error_text(E "AlreadyConnected", ""));
    g_assert_null(bt_error_text(E "AlreadyExists", "Already Exists"));
    g_assert_null(bt_error_text(E "AuthenticationCanceled", ""));
    /* out of reach, by any of the ways BlueZ says it */
    g_assert_cmpstr(bt_error_text(E "Failed", "br-connection-page-timeout"),
                    ==, bt_error_text(E "Failed", "Host is down"));
    g_assert_cmpstr(bt_error_text(E "Failed", "br-connection-page-timeout"),
                    !=, any);
    /* the classic ones and the low energy ones do not say it alike */
    g_assert_cmpstr(bt_error_text(E "Failed", "br-connection-aborted-by-remote"),
                    ==, bt_error_text(E "Failed", "le-connection-abort-by-remote"));
    g_assert_cmpstr(bt_error_text(E "Failed", "br-connection-aborted-by-local"),
                    ==, bt_error_text(E "Failed", "le-connection-abort-by-local"));
    g_assert_cmpstr(bt_error_text(E "Failed", "br-connection-aborted-by-local"),
                    !=, any);
    g_assert_cmpstr(bt_error_text(E "AuthenticationFailed", ""), !=, any);
    g_assert_cmpstr(bt_error_text(E "Failed", "br-connection-key-missing"),
                    !=, any);
    g_assert_cmpstr(bt_error_text(E "Failed",
                                  "br-connection-profile-unavailable"),
                    !=, any);
}

static void test_code(void)
{
    GString *s = g_string_new(NULL);
    gint i;

    g_assert_false(bt_code_ready(s, TRUE));
    g_assert_false(bt_code_key(s, TRUE, 0, TRUE));      /* nothing to take */
    g_assert_false(bt_code_key(s, TRUE, 'a', FALSE));
    for (i = 0; i < 6; ++i) g_assert_true(bt_code_key(s, TRUE, '0' + i, FALSE));
    g_assert_false(bt_code_key(s, TRUE, '9', FALSE));
    g_assert_cmpstr(s->str, ==, "012345");
    g_assert_true(bt_code_ready(s, TRUE));
    g_assert_true(bt_code_key(s, TRUE, 0, TRUE));
    g_assert_cmpstr(s->str, ==, "01234");
    g_string_truncate(s, 0);
    g_assert_true(bt_code_key(s, FALSE, 'a', FALSE));
    g_assert_false(bt_code_key(s, FALSE, ' ', FALSE));
    g_assert_false(bt_code_key(s, FALSE, 0xf1, FALSE));
    for (i = 1; i < 16; ++i) g_assert_true(bt_code_key(s, FALSE, '1', FALSE));
    g_assert_false(bt_code_key(s, FALSE, '1', FALSE));
    g_assert_true(bt_code_ready(s, FALSE));
    g_string_free(s, TRUE);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/bluetooth/rows", test_rows);
    g_test_add_func("/bluetooth/many", test_many);
    g_test_add_func("/bluetooth/asking", test_asking);
    g_test_add_func("/bluetooth/label", test_label);
    g_test_add_func("/bluetooth/order", test_order);
    g_test_add_func("/bluetooth/errors", test_errors);
    g_test_add_func("/bluetooth/code", test_code);
    return g_test_run();
}
