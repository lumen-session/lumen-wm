/* Lumen contract tests: what the window manager must do.

   Each case starts from a screen with no windows of its own and destroys what
   it made. The cases rely on the default configuration (data/rc.xml): new
   windows take the focus and there are four desktops. */

#include "contract.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

static const ct_rect SMALL = { 100, 100, 300, 200 };

static ct_win *mapped(ct_win_type type, const char *title, ct_rect want)
{
    ct_win *w = ct_window_new(type, title, want);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w) && ct_window_viewable(w));
    return w;
}

/* The window manager tells pagers and panels it runs. */
static void wm_announced(void)
{
    CT_CHECK(ct_wm_announced());
}

/* A mapped window is managed and shown, and given its size. */
static void map_manages(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "map", SMALL);
    ct_rect c = ct_window_client(w);
    CT_CHECK(c.w == SMALL.w && c.h == SMALL.h);
    CT_CHECK(ct_rect_contains(ct_window_frame(w), c));
    CT_CHECK(ct_rect_contains(ct_screen(), ct_window_frame(w)));
    ct_window_destroy(w);
}

/* Taskbars see the title a window gives itself, and see it change. */
static void title_shown(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "contract title", SMALL);
    CT_EVENTUALLY(ct_window_title_is(w, "contract title"));
    ct_window_set_title(w, "renamed");
    CT_EVENTUALLY(ct_window_title_is(w, "renamed"));
    ct_window_destroy(w);
}

/* A window without a title is shown with its application's name. */
static void untitled_shows_app_id(void)
{
    ct_win *w = ct_window_new(CT_WIN_NORMAL, NULL, SMALL);
    ct_window_set_app_id(w, "ContractApp");
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w) && ct_window_viewable(w));
    CT_EVENTUALLY(ct_window_title_is(w, "ContractApp"));
    ct_window_destroy(w);
}

/* A window that draws its own decorations gets none from the window
   manager. */
static void undecorated_request_honoured(void)
{
    ct_win *w = ct_window_new(CT_WIN_NORMAL, "undecorated", SMALL);
    ct_window_set_undecorated(w);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w) && ct_window_viewable(w));
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), ct_window_client(w)));
    ct_window_destroy(w);
}

/* One that asks to draw its own gets no second title bar. */
static void own_frame_honoured(void)
{
    ct_win *w = ct_window_new(CT_WIN_NORMAL, "own frame", SMALL);
    ct_window_set_own_frame(w);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w) && ct_window_viewable(w));
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), ct_window_client(w)));
    ct_window_destroy(w);
}

/* A destroyed window stops being managed. */
static void destroy_unmanages(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "destroy", SMALL);
    ct_window_destroy(w);
    CT_EVENTUALLY(!ct_window_managed(w));
    CT_CHECK(ct_window_stack_index(w) == -1);
}

/* A window the client withdraws is let go, and managed again when the
   client maps it again. */
static void withdraw_unmanages(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "withdraw", SMALL);
    ct_window_withdraw(w);
    CT_EVENTUALLY(!ct_window_managed(w));
    CT_CHECK(!ct_window_viewable(w));

    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w));
    CT_EVENTUALLY(ct_window_viewable(w));
    ct_window_destroy(w);
}

/* A new window takes the focus. */
static void new_window_focused(void)
{
    ct_win *a = mapped(CT_WIN_NORMAL, "first", SMALL);
    CT_EVENTUALLY(ct_window_focused(a));
    ct_win *b = mapped(CT_WIN_NORMAL, "second", SMALL);
    CT_EVENTUALLY(ct_window_focused(b));
    CT_CHECK(!ct_window_focused(a));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* A client that gives itself the focus becomes the active window. */
static void client_focus_followed(void)
{
    CT_REQUIRE(CT_CAP_CLIENT_FOCUS);
    ct_win *a = mapped(CT_WIN_NORMAL, "first", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "second", SMALL);
    CT_EVENTUALLY(ct_window_focused(b));

    ct_window_take_focus(a);
    CT_EVENTUALLY(ct_window_focused(a));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* When a popup that took the focus goes away, the focus comes back to a
   window. */
static void focus_returns_after_popup(void)
{
    CT_REQUIRE(CT_CAP_CLIENT_FOCUS);
    ct_win *a = mapped(CT_WIN_NORMAL, "witness", SMALL);
    CT_EVENTUALLY(ct_window_focused(a));

    ct_win *p = ct_window_new(CT_WIN_POPUP, "popup", SMALL);
    ct_window_map(p);
    CT_EVENTUALLY(ct_window_viewable(p));
    CT_CHECK(!ct_window_managed(p));
    ct_window_take_focus(p);
    CT_EVENTUALLY(!ct_window_focused(a));

    ct_window_destroy(p);
    CT_EVENTUALLY(ct_window_focused(a));
    ct_window_destroy(a);
}

/* Activating a window focuses it and raises it above the others. */
static void activate_focuses_and_raises(void)
{
    CT_REQUIRE(CT_CAP_STACKING);
    ct_win *a = mapped(CT_WIN_NORMAL, "below", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "above", SMALL);
    CT_EVENTUALLY(ct_window_focused(b));
    CT_CHECK(ct_window_stack_index(b) > ct_window_stack_index(a));

    ct_request_activate(a);
    CT_EVENTUALLY(ct_window_focused(a));
    CT_EVENTUALLY(ct_window_stack_index(a) > ct_window_stack_index(b));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* Closing asks the window to close; the focus falls back to another one. */
static void close_falls_back(void)
{
    ct_win *a = mapped(CT_WIN_NORMAL, "stays", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "closes", SMALL);
    CT_EVENTUALLY(ct_window_focused(b));

    ct_request_close(b);
    CT_EVENTUALLY(ct_window_closed(b));
    CT_EVENTUALLY(ct_window_focused(a));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* Before a window hears it is asked to close, its frame says so
   (_LUMEN_CLOSING), so the compositor keeps what it shows: a client empties
   its window as it goes, which would blink just before the closing animation. */
static void close_is_announced_first(void)
{
    CT_REQUIRE(CT_CAP_CLOSE_MARK);
    ct_win *w = mapped(CT_WIN_NORMAL, "announced", SMALL);

    ct_request_close(w);
    CT_EVENTUALLY(ct_window_closed(w));
    CT_CHECK(ct_window_close_announced(w));
    ct_window_destroy(w);
}

/* Closing the last window leaves the focus on nothing, not on whatever
   is under the pointer. */
static void last_close_focuses_nothing(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "last", SMALL);
    CT_EVENTUALLY(ct_window_focused(w));

    ct_request_close(w);
    CT_EVENTUALLY(ct_window_closed(w));
    ct_window_destroy(w);
    CT_EVENTUALLY(ct_nothing_focused());
}

/* What a maximized window takes: the work area less the gap Lumen keeps
   around it (data/rc.xml's <snap><gap>). */
static ct_rect maximized_area(void)
{
    const ct_rect a = ct_workarea();
    return (ct_rect){ a.x + 8, a.y + 8, a.w - 16, a.h - 16 };
}

/* A maximized window fills the work area; restoring gives its size back. */
static void maximize_fills_workarea(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "maximize", SMALL);
    ct_rect before = ct_window_frame(w);

    ct_request_state(w, CT_STATE_MAXIMIZED, true);
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_MAXIMIZED));
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), maximized_area()));

    ct_request_state(w, CT_STATE_MAXIMIZED, false);
    CT_EVENTUALLY(!ct_window_has_state(w, CT_STATE_MAXIMIZED));
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), before));
    ct_window_destroy(w);
}

/* Toggling a state flips it, both ways. */
static void maximize_toggles(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "toggle", SMALL);
    ct_rect before = ct_window_frame(w);

    ct_request_toggle_state(w, CT_STATE_MAXIMIZED);
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_MAXIMIZED));
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), maximized_area()));

    ct_request_toggle_state(w, CT_STATE_MAXIMIZED);
    CT_EVENTUALLY(!ct_window_has_state(w, CT_STATE_MAXIMIZED));
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), before));
    ct_window_destroy(w);
}

/* A fullscreen window covers the screen with no decorations. */
static void fullscreen_covers_screen(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "fullscreen", SMALL);
    ct_rect before = ct_window_client(w);

    ct_request_state(w, CT_STATE_FULLSCREEN, true);
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_FULLSCREEN));
    CT_EVENTUALLY(ct_rect_eq(ct_window_client(w), ct_screen()));
    CT_CHECK(ct_rect_eq(ct_window_frame(w), ct_screen()));

    ct_request_state(w, CT_STATE_FULLSCREEN, false);
    CT_EVENTUALLY(!ct_window_has_state(w, CT_STATE_FULLSCREEN));
    CT_EVENTUALLY(ct_window_client(w).w == before.w &&
                  ct_window_client(w).h == before.h);
    ct_window_destroy(w);
}

/* A window can ask to show up fullscreen. */
static void starts_fullscreen(void)
{
    ct_win *w = ct_window_new(CT_WIN_NORMAL, "starts fullscreen", SMALL);
    ct_window_set_initial_state(w, CT_STATE_FULLSCREEN);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w) && ct_window_viewable(w));
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_FULLSCREEN));
    CT_EVENTUALLY(ct_rect_eq(ct_window_client(w), ct_screen()));
    ct_window_destroy(w);
}

/* An iconified window is hidden and gives up the focus; activating it
   shows it again. */
static void iconify_hides(void)
{
    ct_win *a = mapped(CT_WIN_NORMAL, "witness", SMALL);
    ct_win *w = mapped(CT_WIN_NORMAL, "iconify", SMALL);
    CT_EVENTUALLY(ct_window_focused(w));

    ct_request_state(w, CT_STATE_ICONIC, true);
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_ICONIC));
    CT_EVENTUALLY(!ct_window_viewable(w));
    CT_CHECK(ct_window_managed(w));
    CT_EVENTUALLY(ct_window_focused(a));

    ct_request_activate(w);
    CT_EVENTUALLY(ct_window_viewable(w));
    CT_CHECK(!ct_window_has_state(w, CT_STATE_ICONIC));
    CT_EVENTUALLY(ct_window_focused(w));
    ct_window_destroy(w);
    ct_window_destroy(a);
}

/* Mapping an iconified window again shows it. */
static void map_restores_iconic(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "remap", SMALL);
    ct_request_state(w, CT_STATE_ICONIC, true);
    CT_EVENTUALLY(!ct_window_viewable(w));

    ct_window_map(w);
    CT_EVENTUALLY(ct_window_viewable(w));
    CT_CHECK(!ct_window_has_state(w, CT_STATE_ICONIC));
    CT_CHECK(ct_window_managed(w));
    ct_window_destroy(w);
}

/* A window that is kept above stays above the windows that get raised. */
static void above_stays_above(void)
{
    CT_REQUIRE(CT_CAP_STACKING);
    ct_win *top = mapped(CT_WIN_NORMAL, "kept above", SMALL);
    ct_request_state(top, CT_STATE_ABOVE, true);
    CT_EVENTUALLY(ct_window_has_state(top, CT_STATE_ABOVE));

    ct_win *w = mapped(CT_WIN_NORMAL, "raised", SMALL);
    ct_request_activate(w);
    CT_EVENTUALLY(ct_window_focused(w));
    CT_CHECK(ct_window_stack_index(top) > ct_window_stack_index(w));
    ct_window_destroy(w);
    ct_window_destroy(top);
}

/* A window can lower itself, and a pager can raise it again. */
static void restack_requests_honoured(void)
{
    CT_REQUIRE(CT_CAP_STACKING);
    ct_win *a = mapped(CT_WIN_NORMAL, "stays", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "lowers itself", SMALL);
    CT_EVENTUALLY(ct_window_stack_index(b) > ct_window_stack_index(a));

    ct_request_lower(b);
    CT_EVENTUALLY(ct_window_stack_index(b) < ct_window_stack_index(a));

    ct_pager_raise(b);
    CT_EVENTUALLY(ct_window_stack_index(b) > ct_window_stack_index(a));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* A dialog stays above the window it belongs to. */
static void dialog_above_parent(void)
{
    CT_REQUIRE(CT_CAP_STACKING);
    ct_win *parent = mapped(CT_WIN_NORMAL, "parent", SMALL);
    ct_win *d = ct_window_new(CT_WIN_DIALOG, "dialog", SMALL);
    ct_window_set_parent(d, parent);
    ct_window_map(d);
    CT_EVENTUALLY(ct_window_viewable(d) && ct_window_focused(d));

    ct_request_activate(parent);
    ct_settle();
    CT_CHECK(ct_window_stack_index(d) > ct_window_stack_index(parent));
    ct_window_destroy(d);
    ct_window_destroy(parent);
}

/* A dock's strut takes its edge out of the work area, and maximized windows
   keep out of it. */
static void strut_shrinks_workarea(void)
{
    CT_REQUIRE(CT_CAP_STRUTS);
    ct_rect screen = ct_screen();
    ct_rect before = ct_workarea();

    ct_win *dock = ct_window_new(CT_WIN_DOCK, "dock",
                                 (ct_rect){ 0, 0, screen.w, 40 });
    ct_window_set_strut(dock, 40);
    ct_window_map(dock);
    CT_EVENTUALLY(ct_workarea().y >= before.y + 40);
    CT_CHECK(!ct_window_focused(dock));

    ct_win *w = mapped(CT_WIN_NORMAL, "maximized", SMALL);
    ct_request_state(w, CT_STATE_MAXIMIZED, true);
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), maximized_area()));
    CT_CHECK(ct_window_frame(w).y >= 40);

    ct_window_destroy(dock);
    CT_EVENTUALLY(ct_rect_eq(ct_workarea(), before));
    ct_window_destroy(w);
}

/* A client can resize itself; its minimum size is kept. */
static void resize_request_honoured(void)
{
    ct_win *w = ct_window_new(CT_WIN_NORMAL, "resize", SMALL);
    ct_window_set_min_size(w, 200, 150);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_viewable(w));
    ct_rect c = ct_window_client(w);

    ct_request_move_resize(w, (ct_rect){ c.x, c.y, 420, 260 });
    CT_EVENTUALLY(ct_window_client(w).w == 420 &&
                  ct_window_client(w).h == 260);

    ct_request_move_resize(w, (ct_rect){ c.x, c.y, 50, 50 });
    ct_settle();
    CT_CHECK(ct_window_client(w).w >= 200 && ct_window_client(w).h >= 150);
    ct_window_destroy(w);
}

/* A larger minimum size set while mapped makes the window grow to it. */
static void min_size_change_applies(void)
{
    ct_win *w = mapped(CT_WIN_NORMAL, "grow", SMALL);
    CT_CHECK(ct_window_client(w).w == SMALL.w);

    ct_window_set_min_size(w, SMALL.w + 100, SMALL.h + 50);
    CT_EVENTUALLY(ct_window_client(w).w >= SMALL.w + 100 &&
                  ct_window_client(w).h >= SMALL.h + 50);
    ct_window_destroy(w);
}

/* A client can place itself. */
static void move_request_honoured(void)
{
    CT_REQUIRE(CT_CAP_CLIENT_POSITION);
    ct_win *w = mapped(CT_WIN_NORMAL, "move", SMALL);
    ct_rect f = ct_window_frame(w);

    ct_request_move_resize(w, (ct_rect){ 250, 150, SMALL.w, SMALL.h });
    CT_EVENTUALLY(ct_window_frame(w).x != f.x ||
                  ct_window_frame(w).y != f.y);
    CT_CHECK(ct_rect_contains(ct_screen(), ct_window_frame(w)));
    ct_window_destroy(w);
}

/* A pager can move and resize a window. */
static void pager_move_resize_honoured(void)
{
    CT_REQUIRE(CT_CAP_CLIENT_POSITION);
    ct_win *w = mapped(CT_WIN_NORMAL, "pager moved", SMALL);

    ct_pager_move_resize(w, (ct_rect){ 300, 200, 350, 250 });
    CT_EVENTUALLY(ct_window_client(w).w == 350 &&
                  ct_window_client(w).h == 250);
    CT_EVENTUALLY(ct_window_frame(w).x == 300 && ct_window_frame(w).y == 200);
    ct_window_destroy(w);
}

/* Switching desktops hides the windows of the old one; a window sent to
   another desktop goes there. */
static void desktops_switch(void)
{
    CT_REQUIRE(CT_CAP_DESKTOPS);
    CT_CHECK(ct_desktop_count() >= 2);
    int home = ct_current_desktop();
    int away = (home + 1) % ct_desktop_count();

    ct_win *w = mapped(CT_WIN_NORMAL, "desktop", SMALL);
    CT_CHECK(ct_window_desktop(w) == home);

    ct_request_desktop(away);
    CT_EVENTUALLY(ct_current_desktop() == away);
    CT_EVENTUALLY(!ct_window_viewable(w));

    ct_request_desktop(home);
    CT_EVENTUALLY(ct_window_viewable(w));

    ct_request_window_desktop(w, away);
    CT_EVENTUALLY(ct_window_desktop(w) == away);
    CT_EVENTUALLY(!ct_window_viewable(w));
    CT_CHECK(ct_current_desktop() == home);
    ct_window_destroy(w);
}

/* A window can ask to show up on another desktop; it stays there, hidden,
   and the current desktop doesn't change. */
static void starts_on_desktop(void)
{
    CT_REQUIRE(CT_CAP_DESKTOPS | CT_CAP_CLIENT_DESKTOP);
    int home = ct_current_desktop();
    int away = (home + 1) % ct_desktop_count();

    ct_win *w = ct_window_new(CT_WIN_NORMAL, "starts away", SMALL);
    ct_window_set_initial_desktop(w, away);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w));
    CT_EVENTUALLY(ct_window_desktop(w) == away);
    CT_CHECK(!ct_window_viewable(w));
    CT_CHECK(ct_current_desktop() == home);
    ct_window_destroy(w);
}

/* A key binding runs its action (GoToDesktop on C-A-Right in rc.xml). */
static void key_binding_runs(void)
{
    CT_REQUIRE(CT_CAP_INPUT | CT_CAP_DESKTOPS);
    CT_EVENTUALLY(ct_current_desktop() == 0);
    ct_input_keys("C-A-Right");
    CT_EVENTUALLY(ct_current_desktop() == 1);
    ct_input_keys("C-A-Left");
    CT_EVENTUALLY(ct_current_desktop() == 0);
}

/* Key bindings work with Num Lock on too. */
static void key_binding_ignores_num_lock(void)
{
    CT_REQUIRE(CT_CAP_INPUT | CT_CAP_DESKTOPS);
    CT_EVENTUALLY(ct_current_desktop() == 0);
    ct_input_keys("Num_Lock");
    ct_input_keys("C-A-Right");
    CT_EVENTUALLY(ct_current_desktop() == 1);
    ct_input_keys("C-A-Left");
    CT_EVENTUALLY(ct_current_desktop() == 0);
    ct_input_keys("Num_Lock");
}

/* Alt-Tab goes to the window used before, and holds the keyboard until Alt
   is let go. */
static void alt_tab_switches(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *a = mapped(CT_WIN_NORMAL, "first", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "second", SMALL);
    CT_EVENTUALLY(ct_window_focused(b));

    ct_input_keys("A-Tab");
    CT_EVENTUALLY(ct_window_focused(a));
    ct_settle();
    ct_input_keys("A-Tab");
    CT_EVENTUALLY(ct_window_focused(b));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* While Alt-Tab cycles, the indicator around the window it would focus
   is drawn in the theme's focus.cycle.border.color (its outer line) and
   focus.cycle.bg.color (inside); configs/cycle-colors.sed picks
   themes/ContractCycle, which sets them to red and green. */
static void focus_cycle_colors(void)
{
    CT_REQUIRE(CT_CAP_INPUT | CT_CAP_PIXELS);
    ct_win *a = mapped(CT_WIN_NORMAL, "cycle a", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "cycle b", SMALL);
    CT_EVENTUALLY(ct_window_focused(b));

    ct_input_mods("A", true);
    ct_input_keys("Tab");
    ct_rect f = ct_window_frame(a);
    CT_EVENTUALLY(ct_screen_pixel(f.x, f.y) == 0xff0000);
    CT_EVENTUALLY(ct_screen_pixel(f.x + 3, f.y + 3) == 0x00ff00);
    ct_input_mods("A", false);
    CT_EVENTUALLY(ct_window_focused(a));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* Clicking a window behind another focuses and raises it, and the client
   still gets the click. */
static void click_focuses_and_passes(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    const ct_rect lower = { 100, 100, 300, 200 }, upper = { 250, 150, 300, 200 };
    ct_win *a = mapped(CT_WIN_NORMAL, "behind", lower);
    ct_win *b = mapped(CT_WIN_NORMAL, "front", upper);
    CT_EVENTUALLY(ct_window_focused(b));
    ct_settle();

    ct_input_click(a, 20, 20);
    CT_EVENTUALLY(ct_window_focused(a));
    CT_EVENTUALLY(ct_window_stack_index(a) > ct_window_stack_index(b));
    CT_EVENTUALLY(ct_window_clicked(a));
    CT_CHECK(!ct_window_clicked(b));
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* A client with its own title bar starts a move, and the drag moves the
   window. */
static void client_move_follows_pointer(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "csd move", SMALL);
    ct_settle();
    ct_rect before = ct_window_frame(w);

    ct_input_client_drag(w, CT_EDGE_MOVE, 90, 60);
    CT_EVENTUALLY(ct_window_frame(w).x == before.x + 90 &&
                  ct_window_frame(w).y == before.y + 60);
    CT_CHECK(ct_window_client(w).w == SMALL.w);
    ct_window_destroy(w);
}

/* A quick click on a client-side title bar whose move request arrives after
   the button is already up: nothing is being dragged, so the window does not
   follow the pointer and the next click reaches the window it is on. */
static void late_client_move_leaves_the_next_click(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    const ct_rect left = { 100, 100, 300, 200 }, right = { 500, 100, 300, 200 };
    ct_win *a = mapped(CT_WIN_NORMAL, "late move", left);
    ct_win *b = mapped(CT_WIN_NORMAL, "next click", right);
    ct_settle();

    ct_input_client_late_move(a);
    ct_settle();
    ct_rect before = ct_window_frame(a);
    ct_input_click(b, 20, 20);
    CT_EVENTUALLY(ct_window_clicked(b));
    CT_EVENTUALLY(ct_window_focused(b));
    CT_CHECK(ct_window_frame(a).x == before.x && ct_window_frame(a).y == before.y);
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* A second pointer (a program driving the desktop on its own) clicks a window
   behind the user's: its own keyboard gets that window, the user's keyboard
   and the active window stay where they were, and the client still gets the
   click. */
static void second_click_keeps_user_focus(void)
{
    CT_REQUIRE(CT_CAP_SECOND_POINTER);
    const ct_rect left = { 100, 100, 300, 200 }, right = { 500, 100, 300, 200 };
    ct_win *a = mapped(CT_WIN_NORMAL, "second's", left);
    ct_win *b = mapped(CT_WIN_NORMAL, "user's", right);
    CT_EVENTUALLY(ct_window_focused(b) && ct_window_typed_into(b));
    ct_settle();

    ct_second_pointer_add();
    ct_second_click(a, 20, 20);
    CT_EVENTUALLY(ct_window_clicked(a));
    CT_EVENTUALLY(ct_second_focused(a));
    ct_settle();
    CT_CHECK(ct_window_focused(b));
    CT_CHECK(ct_window_typed_into(b));
    ct_second_pointer_remove();
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* A window that opens after the second pointer's input goes to the second
   keyboard, not the user's; after the user's own input, to the user's. */
static void second_input_opens_for_second(void)
{
    CT_REQUIRE(CT_CAP_SECOND_POINTER);
    const ct_rect r = { 100, 100, 300, 200 }, r2 = { 500, 100, 300, 200 };
    ct_win *a = mapped(CT_WIN_NORMAL, "user's", r);
    CT_EVENTUALLY(ct_window_focused(a) && ct_window_typed_into(a));
    ct_settle();

    ct_second_pointer_add();
    ct_second_click(a, 20, 20);
    ct_settle();
    ct_win *b = mapped(CT_WIN_NORMAL, "opened by second", r2);
    CT_EVENTUALLY(ct_second_focused(b));
    ct_settle();
    CT_CHECK(ct_window_focused(a));
    CT_CHECK(ct_window_typed_into(a));

    ct_input_click(a, 20, 20);
    ct_settle();
    ct_win *c = mapped(CT_WIN_NORMAL, "opened by user", r2);
    CT_EVENTUALLY(ct_window_focused(c) && ct_window_typed_into(c));
    ct_second_pointer_remove();
    ct_window_destroy(c);
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* The second pointer drags a title bar: the window manager does not take
   the user's pointer for it, so the user's next click reaches its window. */
static void second_title_drag_leaves_user_pointer(void)
{
    CT_REQUIRE(CT_CAP_SECOND_POINTER);
    const ct_rect left = { 100, 100, 300, 200 }, right = { 500, 100, 300, 200 };
    ct_win *a = mapped(CT_WIN_NORMAL, "dragged by second", left);
    ct_win *b = mapped(CT_WIN_NORMAL, "user's", right);
    ct_settle();

    ct_second_pointer_add();
    ct_second_title_drag(a, 60, 0);
    ct_settle();
    ct_input_click(b, 20, 20);
    CT_EVENTUALLY(ct_window_clicked(b));
    CT_EVENTUALLY(ct_window_focused(b) && ct_window_typed_into(b));
    ct_second_pointer_remove();
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* A client with its own borders starts a resize from a corner, and the drag
   resizes the window. */
static void client_resize_follows_pointer(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "csd resize", SMALL);
    ct_settle();
    ct_rect before = ct_window_frame(w);

    ct_input_client_drag(w, CT_EDGE_BOTTOM_RIGHT, 70, 40);
    CT_EVENTUALLY(ct_window_client(w).w == SMALL.w + 70 &&
                  ct_window_client(w).h == SMALL.h + 40);
    CT_CHECK(ct_window_frame(w).x == before.x);
    CT_CHECK(ct_window_frame(w).y == before.y);
    ct_window_destroy(w);
}

/* A window can be resized from a little outside its frame, unless another
   one covers that. */
static void margin_resizes(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "margin", SMALL);
    ct_settle();
    ct_rect f = ct_window_frame(w);

    ct_input_drag_at(f.x + f.w + 4, f.y + f.h / 2, 50, 0);
    CT_EVENTUALLY(ct_window_client(w).w == SMALL.w + 50);
    CT_CHECK(ct_window_client(w).h == SMALL.h);
    CT_CHECK(ct_window_frame(w).x == f.x);

    ct_input_drag_at(f.x + f.w + 50 + 4, f.y + f.h + 4, 30, 20);
    CT_EVENTUALLY(ct_window_client(w).w == SMALL.w + 80 &&
                  ct_window_client(w).h == SMALL.h + 20);
    ct_window_destroy(w);
}

/* A client that syncs its resizes is asked to, and still ends up at the
   size it was dragged to. */
static void synced_resize_follows_pointer(void)
{
    CT_REQUIRE(CT_CAP_INPUT | CT_CAP_SYNC_RESIZE);
    ct_win *w = ct_window_new(CT_WIN_NORMAL, "synced resize", SMALL);
    ct_window_set_sync(w);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w) && ct_window_viewable(w));
    ct_settle();

    ct_input_client_drag(w, CT_EDGE_BOTTOM_RIGHT, 70, 40);
    CT_EVENTUALLY(ct_window_client(w).w == SMALL.w + 70 &&
                  ct_window_client(w).h == SMALL.h + 40);
    CT_CHECK(ct_window_sync_requests(w) > 0);
    ct_window_destroy(w);
}

/* How opaque a client asks to be reaches its frame, while it is mapped. */
static void opacity_follows_client(void)
{
    CT_REQUIRE(CT_CAP_OPACITY);
    ct_win *w = ct_window_new(CT_WIN_NORMAL, "opacity", SMALL);
    ct_window_set_opacity(w, 0.5);
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w) && ct_window_viewable(w));
    CT_EVENTUALLY(ct_window_shown_opacity(w) > 0.49 &&
                  ct_window_shown_opacity(w) < 0.51);

    ct_window_set_opacity(w, 0.8);
    CT_EVENTUALLY(ct_window_shown_opacity(w) > 0.79 &&
                  ct_window_shown_opacity(w) < 0.81);

    ct_window_set_opacity(w, -1);
    CT_EVENTUALLY(ct_window_shown_opacity(w) < 0);
    ct_window_destroy(w);
}

#define NEAR(w, v) (ct_window_shown_opacity(w) > (v) - .01 && \
                    ct_window_shown_opacity(w) < (v) + .01)

/* A glass theme makes windows see-through, but for one that asks for its own
   and one that is fullscreen. */
static void glass_theme_windows(void)
{
    CT_REQUIRE(CT_CAP_OPACITY);
    ct_win *w = mapped(CT_WIN_NORMAL, "glass", SMALL);
    ct_win *d = mapped(CT_WIN_DIALOG, "glass dialog", SMALL);
    ct_win *dock = mapped(CT_WIN_DOCK, "glass dock", SMALL);

    CT_EVENTUALLY(NEAR(w, .70) && ct_window_marked_glass(w) == 1);
    CT_EVENTUALLY(NEAR(d, .70));
    ct_settle();
    CT_CHECK(ct_window_shown_opacity(dock) < 0);

    ct_window_set_opacity(w, 0.5);
    CT_EVENTUALLY(NEAR(w, .50) && ct_window_marked_glass(w) == 0);
    ct_window_set_opacity(w, -1);
    CT_EVENTUALLY(NEAR(w, .70));

    ct_request_state(w, CT_STATE_FULLSCREEN, true);
    CT_EVENTUALLY(ct_window_shown_opacity(w) < 0 &&
                  ct_window_marked_glass(w) == 0);
    ct_request_state(w, CT_STATE_FULLSCREEN, false);
    CT_EVENTUALLY(NEAR(w, .70) && ct_window_marked_glass(w) == 1);
    ct_window_destroy(dock);
    ct_window_destroy(d);
    ct_window_destroy(w);
}

static bool write_file(const char *path, const char *text, size_t len)
{
    FILE *f = fopen(path, "w");
    if (!f) return false;
    bool ok = fwrite(text, 1, len, f) == len;
    return !fclose(f) && ok;
}

/* Windows already open follow the theme when it is read again. */
static void glass_theme_reload(void)
{
    static const char more[] = "window.opacity: 60\n";
    const char *themes = getenv("CT_THEMES");
    char path[4096], old[4096];
    size_t len;
    FILE *f;

    CT_REQUIRE(CT_CAP_OPACITY);
    /* the runner's copy of the themes, never the user's own */
    if (!themes) {
        ct__skip("CT_THEMES");
        return;
    }
    snprintf(path, sizeof(path), "%s/ContractGlass/openbox-3/themerc",
             themes);
    f = fopen(path, "r");
    CT_CHECK(f != NULL);
    if (!f) return;
    len = fread(old, 1, sizeof(old), f);
    fclose(f);

    ct_win *w = mapped(CT_WIN_NORMAL, "glass reload", SMALL);
    CT_EVENTUALLY(NEAR(w, .70));
    CT_CHECK(write_file(path, more, sizeof(more) - 1));
    ct_reconfigure();
    CT_EVENTUALLY(NEAR(w, .60) && ct_window_marked_glass(w) == 1);

    CT_CHECK(write_file(path, old, len));
    ct_reconfigure();
    CT_EVENTUALLY(NEAR(w, .70));
    ct_window_destroy(w);
}

/* What a glass theme writes for GTK programs, imported by the user's gtk.css. */
static void glass_gtk_style(void)
{
    const char *themes = getenv("CT_THEMES");
    const char *const gtk[] = { "gtk-3.0", "gtk-4.0" };
    int i;

    if (!themes) return;
    for (i = 0; i < 2; ++i) {
        char path[1024], text[8192] = "";
        FILE *f;

        snprintf(path, sizeof(path), "%s/../.config/%s/lumen-glass.css",
                 themes, gtk[i]);
        if ((f = fopen(path, "r"))) {
            text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
            fclose(f);
        }
        CT_CHECK(strstr(text, "text-shadow: -1px -1px 0px") != NULL);
        CT_CHECK(strstr(text, "-gtk-icon-shadow:") != NULL);

        snprintf(path, sizeof(path), "%s/../.config/%s/gtk.css",
                 themes, gtk[i]);
        text[0] = '\0';
        if ((f = fopen(path, "r"))) {
            text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
            fclose(f);
        }
        CT_CHECK(strstr(text, "@import url(\"lumen-glass.css\");") == text);
    }
}

/* A keyboard move goes a step for each arrow key, and Return ends it. */
static void keyboard_move_steps(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "keyboard move", SMALL);
    ct_settle();
    ct_rect before = ct_window_frame(w);

    ct_request_keyboard_move(w);
    ct_settle();
    ct_input_keys("Right");
    ct_input_keys("Right");
    ct_input_keys("Down");
    ct_input_keys("Return");
    CT_EVENTUALLY(ct_window_frame(w).x > before.x &&
                  ct_window_frame(w).y > before.y);
    ct_settle();
    ct_rect after = ct_window_frame(w);
    /* two steps right, one down */
    CT_CHECK(after.x - before.x == 2 * (after.y - before.y));

    /* it ended: more arrows do nothing */
    ct_input_keys("Right");
    ct_settle();
    CT_CHECK(ct_rect_eq(ct_window_frame(w), after));
    ct_window_destroy(w);
}

/* A move with the keyboard ends with the pointer over the window's title
   bar, where it finds the window anew. */
static void keyboard_move_ends_over_title(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "title move", SMALL);
    ct_settle();
    ct_input_title_click(w, 1);
    ct_settle();
    ct_rect before = ct_window_frame(w);

    ct_request_keyboard_move(w);
    ct_settle();
    ct_input_keys("Right");
    ct_input_keys("Return");
    CT_EVENTUALLY(ct_window_frame(w).x > before.x);
    ct_settle();
    ct_rect after = ct_window_frame(w);
    CT_CHECK(after.y == before.y);

    /* cancelled, it goes back */
    ct_request_keyboard_move(w);
    ct_settle();
    ct_input_keys("Right");
    ct_input_keys("Escape");
    ct_settle();
    CT_CHECK(ct_rect_eq(ct_window_frame(w), after));
    ct_window_destroy(w);
}

/* A window that is still coming back from being iconified is moved, and goes
   away before it is all there. */
static void restore_move_destroy(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "restored", SMALL);
    ct_request_state(w, CT_STATE_ICONIC, true);
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_ICONIC));
    ct_settle();
    ct_settle();

    ct_request_state(w, CT_STATE_ICONIC, false);
    ct_request_keyboard_move(w);
    ct_pump();
    ct_window_destroy(w);
    CT_EVENTUALLY(!ct_window_managed(w));
    ct_settle();
    ct_window_destroy(mapped(CT_WIN_NORMAL, "after it", SMALL));
}

/* Bars that leave no room: a maximized window still has a size. */
static void maximize_without_room(void)
{
    CT_REQUIRE(CT_CAP_STRUTS);
    ct_rect s = ct_screen();
    ct_win *w = mapped(CT_WIN_NORMAL, "no room", SMALL);
    ct_request_state(w, CT_STATE_MAXIMIZED, true);
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_MAXIMIZED));

    ct_win *top = ct_window_new(CT_WIN_DOCK, "top bar",
                                (ct_rect){ 0, 0, s.w, 24 });
    ct_win *bottom = ct_window_new(CT_WIN_DOCK, "bottom bar",
                                   (ct_rect){ 0, s.h - 24, s.w, 24 });
    ct_window_set_strut(top, s.h / 2);
    ct_window_set_bottom_strut(bottom, s.h / 2);
    ct_window_map(top);
    ct_window_map(bottom);
    CT_EVENTUALLY(ct_window_client(w).h < SMALL.h);
    CT_CHECK(ct_window_client(w).h > 0 && ct_window_client(w).w > 0);
    ct_window_destroy(top);
    ct_window_destroy(bottom);
    CT_EVENTUALLY(ct_window_client(w).h > SMALL.h);
    ct_window_destroy(w);
}

/* A window goes away with its menu open, which goes on without it: neither
   opening its submenus nor choosing from one does anything. */
static void menu_outlives_window(void)
{
    /* before the window goes, and after */
    static const char *const keys[][2][5] = {
        { { NULL }, { "Down", "Right", "Down", "Right", "Escape" } },
        /* send to desktop 2 */
        { { "Down", "Right", "Down" }, { "Return" } },
        /* the first layer */
        { { "Down", "Down", "Right" }, { "Return" } },
    };

    CT_REQUIRE(CT_CAP_INPUT);
    ct_settle();
    int before = ct_popup_count();
    for (int i = 0; i < 3; ++i) {
        ct_win *w = mapped(CT_WIN_NORMAL, "menu", SMALL);
        CT_EVENTUALLY(ct_window_focused(w));
        ct_input_keys("A-space");
        CT_EVENTUALLY(ct_popup_count() > before);
        ct_settle();
        int menus = ct_popup_count();
        for (int j = 0; j < 5 && keys[i][0][j]; ++j) {
            ct_input_keys(keys[i][0][j]);
            ct_settle();
        }
        if (i > 0) CT_CHECK(ct_popup_count() == menus + 1);
        ct_window_destroy(w);
        CT_EVENTUALLY(!ct_window_managed(w));
        for (int j = 0; j < 5 && keys[i][1][j]; ++j) {
            ct_input_keys(keys[i][1][j]);
            ct_settle();
        }
        CT_EVENTUALLY(ct_popup_count() == before);
    }
    ct_window_destroy(mapped(CT_WIN_NORMAL, "after it", SMALL));
}

/* Double-clicking the title bar maximizes (the default binding); a single
   click doesn't. */
static void title_double_click_maximizes(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "double click", SMALL);
    ct_settle();

    ct_input_title_click(w, 1);
    ct_settle();
    CT_CHECK(!ct_window_has_state(w, CT_STATE_MAXIMIZED));

    /* wait out the double-click time (500 ms), so this is a new pair */
    for (int i = 0; i < 4; ++i) ct_settle();
    ct_input_title_click(w, 2);
    CT_EVENTUALLY(ct_window_has_state(w, CT_STATE_MAXIMIZED));
    ct_window_destroy(w);
}

/* A middle click on the desktop opens the window list menu; Escape closes
   it, and so does a click outside it. */
static void root_menu_opens_and_closes(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_settle();
    int before = ct_popup_count();

    ct_input_root_click(2);
    CT_EVENTUALLY(ct_popup_count() > before);
    ct_input_keys("Escape");
    CT_EVENTUALLY(ct_popup_count() == before);

    ct_input_root_click(2);
    CT_EVENTUALLY(ct_popup_count() > before);
    ct_input_keys("Down");
    ct_settle();
    CT_CHECK(ct_popup_count() > before);
    ct_input_root_click(1);
    CT_EVENTUALLY(ct_popup_count() == before);
}

/* The window list goes to the window chosen from it. */
static void root_menu_chooses_window(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *a = mapped(CT_WIN_NORMAL, "chosen", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "focused", SMALL);
    CT_EVENTUALLY(ct_window_focused(b));
    /* out of the middle, where the click goes */
    ct_pager_move_resize(a, (ct_rect){ 0, 0, 200, 100 });
    ct_pager_move_resize(b, (ct_rect){ 0, 200, 200, 100 });
    CT_EVENTUALLY(ct_window_client(a).w == 200 &&
                  ct_window_client(b).w == 200);
    ct_settle();
    int before = ct_popup_count();

    ct_input_root_click(2);
    CT_EVENTUALLY(ct_popup_count() > before);
    /* the one that had the focus last comes first */
    ct_input_keys("Home");
    ct_input_keys("Down");
    ct_input_keys("Return");
    CT_EVENTUALLY(ct_window_focused(a));
    CT_CHECK(ct_popup_count() == before);
    ct_window_destroy(b);
    ct_window_destroy(a);
}

/* Turning the wheel sideways beside a menu's entries closes it. */
static void sideways_wheel_closes_menu(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_settle();
    int before = ct_popup_count();

    for (int i = 0; i < 3; ++i) {
        ct_input_root_click(2);
        CT_EVENTUALLY(ct_popup_count() > before);
        ct_settle();
        /* the menu's corner is right there */
        ct_input_root_click(6 + i % 2);
        CT_EVENTUALLY(ct_popup_count() == before);
    }
}

/* A spin of the wheel over the desktop switches one desktop, not one for
   every notch: until wheelDesktopTime (300 ms by default) has passed, more
   turns of the wheel do nothing. Then the wheel switches again. */
static void wheel_switch_waits(void)
{
    CT_REQUIRE(CT_CAP_DESKTOPS | CT_CAP_INPUT | CT_CAP_WHEEL_DESKTOP);
    CT_CHECK(ct_desktop_count() >= 4);
    ct_request_desktop(0);
    CT_EVENTUALLY(ct_current_desktop() == 0);
    ct_settle();

    ct_input_root_click(5);
    ct_input_root_click(5);
    ct_input_root_click(5);
    CT_EVENTUALLY(ct_current_desktop() == 1);
    ct_settle();
    CT_CHECK(ct_current_desktop() == 1);

    usleep(400 * 1000);
    ct_input_root_click(5);
    CT_EVENTUALLY(ct_current_desktop() == 2);

    ct_request_desktop(0);
    CT_EVENTUALLY(ct_current_desktop() == 0);
}

/* Dragging a window with Alt held moves it by as much. */
static void alt_drag_moves(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "drag", SMALL);
    ct_settle();
    ct_rect before = ct_window_frame(w);

    ct_input_drag(w, "A", 120, 80);
    CT_EVENTUALLY(ct_window_frame(w).x == before.x + 120 &&
                  ct_window_frame(w).y == before.y + 80);
    CT_CHECK(ct_window_frame(w).w == before.w);
    ct_window_destroy(w);
}

/* Dragged, a maximized window is not maximized any more: it is its own size
   again, and under the pointer. */
static void drag_unmaximizes(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *w = mapped(CT_WIN_NORMAL, "drag maximized", SMALL);
    ct_rect before = ct_window_frame(w), max, f;

    ct_request_state(w, CT_STATE_MAXIMIZED, true);
    CT_EVENTUALLY(ct_rect_eq(ct_window_frame(w), maximized_area()));
    ct_settle();
    max = ct_window_frame(w);

    ct_input_drag_at(max.x + max.w / 2, max.y + 10, 40, 120);
    CT_EVENTUALLY(!ct_window_has_state(w, CT_STATE_MAXIMIZED));
    CT_EVENTUALLY(ct_window_frame(w).w == before.w &&
                  ct_window_frame(w).h == before.h);
    f = ct_window_frame(w);
    CT_CHECK(f.x < max.x + max.w / 2 + 40 &&
             f.x + f.w > max.x + max.w / 2 + 40);
    CT_CHECK(f.y < max.y + 130 && f.y + f.h > max.y + 130);
    ct_window_destroy(w);
}

/* With focus following the mouse (configs/follow-mouse.sed), pointing at a
   window focuses it, and pointing at the desktop leaves the focus where it
   is. The pointer coming back from a grab (here the window menu, A-space in
   rc.xml) does not move the focus. */
static void follow_mouse_focuses(void)
{
    CT_REQUIRE(CT_CAP_INPUT);
    ct_win *a = mapped(CT_WIN_NORMAL, "follow a", SMALL);
    ct_win *b = mapped(CT_WIN_NORMAL, "follow b",
                       (ct_rect){ SMALL.x + SMALL.w + 100, SMALL.y,
                                  SMALL.w, SMALL.h });
    CT_EVENTUALLY(ct_window_focused(b));
    /* the middle of each is not under the other */
    ct_rect ca = ct_window_client(a), cb = ct_window_client(b);
    CT_CHECK(!ct_rect_contains(ct_window_frame(b),
                               (ct_rect){ ca.x + ca.w / 2, ca.y + ca.h / 2,
                                          1, 1 }));
    CT_CHECK(!ct_rect_contains(ct_window_frame(a),
                               (ct_rect){ cb.x + cb.w / 2, cb.y + cb.h / 2,
                                          1, 1 }));

    ct_input_point(a);
    CT_EVENTUALLY(ct_window_focused(a));
    ct_input_point(b);
    CT_EVENTUALLY(ct_window_focused(b));
    ct_input_point(NULL);
    ct_settle();
    CT_CHECK(ct_window_focused(b));

    ct_input_point(a);
    CT_EVENTUALLY(ct_window_focused(a));
    ct_request_activate(b);
    CT_EVENTUALLY(ct_window_focused(b));
    int popups = ct_popup_count();
    ct_input_keys("A-space");
    CT_EVENTUALLY(ct_popup_count() > popups);
    ct_input_keys("Escape");
    ct_settle();
    CT_CHECK(ct_window_focused(b));
    ct_window_destroy(a);
    ct_window_destroy(b);
}

/* Where the shelf begins, from the left, or -1 without one */
static int shelf_left(void)
{
    const ct_rect s = ct_screen();
    const uint32_t desk = ct_screen_pixel(2, s.h - 44);
    int x;

    for (x = 2; x < s.w; x += 4)
        if (ct_screen_pixel(x, s.h - 44) != desk) return x;
    return -1;
}

/* An application that a key starts shows on the shelf before it has a window,
   until it has one; a command that is no application's doesn't. */
static void starting_application_shows(void)
{
    ct_win *w;
    int rest;

    CT_REQUIRE(CT_CAP_INPUT | CT_CAP_PIXELS);
    CT_EVENTUALLY(shelf_left() > 0);
    ct_settle();
    rest = shelf_left();
    ct_input_keys("W-F8");
    ct_settle();
    ct_settle();
    CT_CHECK(shelf_left() == rest);
    ct_input_keys("W-F9");
    CT_EVENTUALLY(shelf_left() > 0 && shelf_left() < rest);
    /* it is started already */
    ct_input_keys("W-F9");

    w = ct_window_new(CT_WIN_NORMAL, "starting", SMALL);
    ct_window_set_app_id(w, "lumen-contract-app");
    ct_window_map(w);
    CT_EVENTUALLY(ct_window_managed(w));
    ct_settle();
    CT_EVENTUALLY(shelf_left() > 0 && shelf_left() < rest);
    ct_window_destroy(w);
    CT_EVENTUALLY(shelf_left() == rest);
}

const ct_case ct_cases[] = {
    { "wm_announced", wm_announced },
    { "map_manages", map_manages },
    { "title_shown", title_shown },
    { "untitled_shows_app_id", untitled_shows_app_id },
    { "undecorated_request_honoured", undecorated_request_honoured },
    { "own_frame_honoured", own_frame_honoured },
    { "destroy_unmanages", destroy_unmanages },
    { "withdraw_unmanages", withdraw_unmanages },
    { "new_window_focused", new_window_focused },
    { "client_focus_followed", client_focus_followed },
    { "focus_returns_after_popup", focus_returns_after_popup },
    { "activate_focuses_and_raises", activate_focuses_and_raises },
    { "close_falls_back", close_falls_back },
    { "last_close_focuses_nothing", last_close_focuses_nothing },
    { "close_is_announced_first", close_is_announced_first },
    { "maximize_fills_workarea", maximize_fills_workarea },
    { "maximize_toggles", maximize_toggles },
    { "maximize_without_room", maximize_without_room },
    { "fullscreen_covers_screen", fullscreen_covers_screen },
    { "starts_fullscreen", starts_fullscreen },
    { "iconify_hides", iconify_hides },
    { "map_restores_iconic", map_restores_iconic },
    { "above_stays_above", above_stays_above },
    { "restack_requests_honoured", restack_requests_honoured },
    { "dialog_above_parent", dialog_above_parent },
    { "strut_shrinks_workarea", strut_shrinks_workarea },
    { "resize_request_honoured", resize_request_honoured },
    { "min_size_change_applies", min_size_change_applies },
    { "move_request_honoured", move_request_honoured },
    { "pager_move_resize_honoured", pager_move_resize_honoured },
    { "desktops_switch", desktops_switch },
    { "starts_on_desktop", starts_on_desktop },
    { "key_binding_runs", key_binding_runs },
    { "key_binding_ignores_num_lock", key_binding_ignores_num_lock },
    { "alt_tab_switches", alt_tab_switches },
    { "click_focuses_and_passes", click_focuses_and_passes },
    { "title_double_click_maximizes", title_double_click_maximizes },
    { "root_menu_opens_and_closes", root_menu_opens_and_closes },
    { "root_menu_chooses_window", root_menu_chooses_window },
    { "sideways_wheel_closes_menu", sideways_wheel_closes_menu },
    { "wheel_switch_waits", wheel_switch_waits },
    { "alt_drag_moves", alt_drag_moves },
    { "drag_unmaximizes", drag_unmaximizes },
    { "client_move_follows_pointer", client_move_follows_pointer },
    { "late_client_move_leaves_the_next_click",
      late_client_move_leaves_the_next_click },
    { "second_click_keeps_user_focus", second_click_keeps_user_focus },
    { "second_input_opens_for_second", second_input_opens_for_second },
    { "second_title_drag_leaves_user_pointer",
      second_title_drag_leaves_user_pointer },
    { "client_resize_follows_pointer", client_resize_follows_pointer },
    { "margin_resizes", margin_resizes },
    { "synced_resize_follows_pointer", synced_resize_follows_pointer },
    { "keyboard_move_steps", keyboard_move_steps },
    { "keyboard_move_ends_over_title", keyboard_move_ends_over_title },
    { "restore_move_destroy", restore_move_destroy },
    { "menu_outlives_window", menu_outlives_window },
    { "opacity_follows_client", opacity_follows_client },
    { "follow_mouse_focuses", follow_mouse_focuses, "follow-mouse" },
    { "focus_cycle_colors", focus_cycle_colors, "cycle-colors" },
    { "glass_theme_windows", glass_theme_windows, "glass" },
    { "glass_gtk_style", glass_gtk_style, "glass" },
    { "glass_theme_reload", glass_theme_reload, "glass" },
    { "starting_application_shows", starting_application_shows, "starting" },
    { NULL, NULL }
};
