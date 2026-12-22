/* The rows and the texts of the network panel (openbox/network-panel.c), and
   what keeps a click from what just came up (openbox/panel-common.c) */

#undef G_DISABLE_ASSERT
#include "openbox/network-panel.h"
#include "openbox/panel-common.h"
#include <string.h>

static gint count(const NetRow *r, gint n, NetRowType t)
{
    gint i, c = 0;
    for (i = 0; i < n; ++i) c += r[i].type == t;
    return c;
}

static void check(const NetRow *r, gint n, gint h, gint max_h)
{
    gint i;
    g_assert_cmpint(n, >, 0);
    g_assert_cmpint(n, <=, NET_ROWS_MAX);
    for (i = 0; i < n; ++i) {
        g_assert_cmpint(r[i].h, >, 0);
        if (i) g_assert_cmpint(r[i].y, ==, r[i-1].y + r[i-1].h);
        g_assert_true(net_row_at(r, n, r[i].y) == &r[i]);
        g_assert_true(net_row_at(r, n, r[i].y + r[i].h - 1) == &r[i]);
    }
    g_assert_cmpint(r[n-1].y + r[n-1].h + NET_PANEL_PAD, ==, h);
    g_assert_cmpint(h, <=, max_h);
    g_assert_null(net_row_at(r, n, r[0].y - 1));
    g_assert_null(net_row_at(r, n, h - 1));
}

static void test_rows(void)
{
    NetRow r[NET_ROWS_MAX];
    NetView v = { TRUE, TRUE, TRUE, FALSE, 3, 0, 1 };
    gint h, n = net_rows(r, &v, 900, &h), i;

    check(r, n, h, 900);
    g_assert_cmpint(r[0].type, ==, NET_ROW_WIFI);
    g_assert_cmpint(count(r, n, NET_ROW_NETWORK), ==, 3);
    g_assert_cmpint(count(r, n, NET_ROW_LINK), ==, 1);
    g_assert_cmpint(count(r, n, NET_ROW_ADDRESS), ==, 1);
    g_assert_cmpint(count(r, n, NET_ROW_RULE), ==, 2);
    g_assert_cmpint(r[n-1].type, ==, NET_ROW_SETTINGS);

    /* more than fit: the wheel goes to the last one and no further */
    v.networks = 40;
    n = net_rows(r, &v, 900, &h);
    check(r, n, h, 900);
    g_assert_cmpint(count(r, n, NET_ROW_NETWORK), ==, NET_SHOWN);
    g_assert_cmpint(r[1].n, ==, 0);
    v.first = 7;
    n = net_rows(r, &v, 900, &h);
    g_assert_cmpint(r[1].n, ==, 7);
    v.first = G_MAXUINT;
    n = net_rows(r, &v, 900, &h);
    g_assert_cmpint(r[NET_SHOWN].n, ==, 39);
    n = net_rows(r, &v, 330, &h);
    check(r, n, h, 330);
    for (i = 0; r[i + 1].type == NET_ROW_NETWORK || !i; ++i);
    g_assert_cmpint(r[i].n, ==, 39);

    v.networks = 0;
    n = net_rows(r, &v, 900, &h);
    g_assert_cmpint(count(r, n, NET_ROW_NONE), ==, 1);
    v.powered = FALSE;
    v.networks = 5;
    n = net_rows(r, &v, 900, &h);
    check(r, n, h, 900);
    g_assert_cmpint(count(r, n, NET_ROW_NETWORK), ==, 0);
    g_assert_cmpint(count(r, n, NET_ROW_LINK), ==, 1);

    /* a computer whose network isn't handled from here */
    memset(&v, 0, sizeof v);
    v.links = 1;
    n = net_rows(r, &v, 900, &h);
    check(r, n, h, 900);
    g_assert_cmpint(n, ==, 2);
    g_assert_cmpint(r[0].type, ==, NET_ROW_LINK);
    v.links = 100;
    n = net_rows(r, &v, 900, &h);
    check(r, n, h, 900);
    v.links = 0;
    n = net_rows(r, &v, 900, &h);
    g_assert_cmpint(n, ==, 1);
    g_assert_cmpint(r[0].type, ==, NET_ROW_OFFLINE);

    v.asking = TRUE;
    v.networks = 9;
    n = net_rows(r, &v, 900, &h);
    check(r, n, h, 900);
    g_assert_cmpint(n, ==, 4);
    g_assert_cmpint(r[3].type, ==, NET_ROW_BUTTONS);
}

static void test_security(void)
{
    g_assert_cmpint(net_security(0, 0, 0), ==, NET_OPEN);
    g_assert_cmpint(net_security(1, 0, 0), ==, NET_WEP);
    g_assert_cmpint(net_security(1, 0, 0x188), ==, NET_PASSWORD);
    g_assert_cmpint(net_security(1, 0x144, 0), ==, NET_PASSWORD);
    g_assert_cmpint(net_security(1, 0, 0x588), ==, NET_PASSWORD);
    g_assert_cmpint(net_security(1, 0, 0x488), ==, NET_PASSWORD);
    g_assert_cmpint(net_security(1, 0, 0x288), ==, NET_SETUP);
    g_assert_cmpint(net_security(1, 0, 0x2000), ==, NET_SETUP);
    g_assert_cmpint(net_security(0, 0, 0x888), ==, NET_OPEN);
    g_assert_cmpint(net_security(0, 0, 0x1000), ==, NET_OPEN);
    g_assert_cmpint(net_saved_security(NULL), ==, NET_OPEN);
    g_assert_cmpint(net_saved_security("none"), ==, NET_WEP);
    g_assert_cmpint(net_saved_security("sae"), ==, NET_PASSWORD);
    g_assert_cmpint(net_saved_security("wpa-psk"), ==, NET_PASSWORD);
    g_assert_cmpint(net_saved_security("wpa-eap"), ==, NET_SETUP);
}

static void test_order(void)
{
    g_assert_cmpint(net_order(1, 0, 1, "b", 0, 1, 99, "a"), <, 0);
    g_assert_cmpint(net_order(0, 1, 1, "b", 0, 0, 99, "a"), <, 0);
    g_assert_cmpint(net_order(0, 0, 1, "a", 0, 0, 99, "b"), >, 0);
    g_assert_cmpint(net_order(0, 0, 9, "a", 0, 0, 9, "b"), <, 0);
    g_assert_cmpint(net_waves(0), ==, 1);
    g_assert_cmpint(net_waves(50), ==, 2);
    g_assert_cmpint(net_waves(100), ==, 3);
}

static void test_errors(void)
{
    guint i;

    g_assert_null(net_reason_text(39));
    g_assert_cmpstr(net_reason_text(7), ==, "Wrong password, or a weak signal");
    g_assert_cmpstr(net_reason_text(17), ==, "It gave no address");
    g_assert_cmpstr(net_reason_text(53), ==, "It is out of reach");
    for (i = 0; i < 90; ++i)
        if (net_reason_text(i))
            g_assert_cmpint(g_utf8_strlen(net_reason_text(i), -1), <, 40);
    g_assert_true(net_reason_password(7, NET_PASSWORD));
    g_assert_false(net_reason_password(17, NET_PASSWORD));
    g_assert_true(net_reason_password(17, NET_WEP));
    g_assert_false(net_reason_password(7, NET_OPEN));
    g_assert_cmpstr(net_error_text(
        "org.freedesktop.NetworkManager.PermissionDenied", "no"), ==,
        "Not allowed to change the network");
    g_assert_cmpstr(net_error_text(
        "org.freedesktop.NetworkManager.Settings.Connection.InvalidProperty",
        "802-11-wireless-security.psk: property is invalid"), ==,
        "That can't be its password");
    g_assert_true(net_error_password("a.b.InvalidProperty", "x.psk: no"));
    g_assert_false(net_error_password("a.b.InvalidProperty", "x.ssid: no"));
    g_assert_false(net_error_password("a.b.PermissionDenied", "x.psk: no"));
    g_assert_cmpstr(net_error_text(
        "org.freedesktop.NetworkManager.Device.SpecificObjectNotFound", ""),
        ==, "It is out of reach");
    g_assert_cmpstr(net_error_text("", NULL), ==, "It did not work");
    g_assert_cmpstr(net_error_text(NULL, NULL), ==, "It did not work");
}

static void type(GString *s, const gchar *t)
{
    g_string_truncate(s, 0);
    for (; *t; t = g_utf8_next_char(t)) net_key(s, g_utf8_get_char(t), FALSE);
}

static void test_password(void)
{
    GString *s = g_string_new(NULL);

    g_assert_false(net_key(s, 0, TRUE));
    g_assert_false(net_key(s, 0, FALSE));
    g_assert_false(net_key(s, '\t', FALSE));
    type(s, "a b\xc3\xb1");
    g_assert_cmpstr(s->str, ==, "a b\xc3\xb1");
    g_assert_true(net_key(s, 0, TRUE));
    g_assert_cmpstr(s->str, ==, "a b");         /* a whole character */
    type(s, "1234567");
    g_assert_false(net_password_ready(s, NET_PASSWORD));
    type(s, "12345678");
    g_assert_true(net_password_ready(s, NET_PASSWORD));
    g_assert_false(net_password_ready(s, NET_WEP));
    type(s, "12345");
    g_assert_true(net_password_ready(s, NET_WEP));
    type(s, "123456789g");
    g_assert_false(net_password_ready(s, NET_WEP));
    type(s, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdefX");
    g_assert_cmpuint(s->len, ==, 64);           /* no more than it can have */
    g_assert_true(net_password_ready(s, NET_PASSWORD));
    s->str[3] = 'z';
    g_assert_false(net_password_ready(s, NET_PASSWORD));
    net_password_wipe(s->str, s->len);
    g_assert_cmpint(s->str[0], ==, 0);
    g_assert_cmpint(s->str[63], ==, 0);
    g_string_free(s, TRUE);
}

static void test_spots(void)
{
    PanelSpot at[4], a[2] = { { 1, -50, g_strdup("one"), 0 },
                              { 2, -20, NULL, 0 } };
    PanelSpot b[3] = { { 1, -84, g_strdup("one"), 0 },
                       { 1, -50, g_strdup("two"), 0 }, { 2, -20, NULL, 0 } };
    gint n = panel_spots(at, 0, a, 2);

    g_assert_cmpint(n, ==, 2);
    g_assert_true(panel_settled(&at[0]));       /* the panel just opened */
    n = panel_spots(at, n, b, 3);
    g_assert_cmpint(n, ==, 3);
    g_assert_false(panel_settled(&at[0]));      /* it moved */
    g_assert_false(panel_settled(&at[1]));      /* and this took its place */
    g_assert_true(panel_settled(&at[2]));
    panel_spots_clear(at, n);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/network-panel/rows", test_rows);
    g_test_add_func("/network-panel/security", test_security);
    g_test_add_func("/network-panel/order", test_order);
    g_test_add_func("/network-panel/errors", test_errors);
    g_test_add_func("/network-panel/password", test_password);
    g_test_add_func("/panel-common/spots", test_spots);
    return g_test_run();
}
