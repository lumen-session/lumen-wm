/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   The icons of Wayland windows, which are those of their desktop files, in
   the title bar and on the shelf. icons DIR: where run.sh put desktop files
   (applications) and icons, all of one colour. Prints TAP. */

#define _GNU_SOURCE
#include "client.h"

#define PINK  0xff00ff          /* lumen-test's icon, found by its name */
#define GREEN 0x00ff00          /* lumen-other's, by its path */
#define SHELF 100               /* the shelf is within so much of the bottom */

static char text[128];

static bool icon(uint32_t color)
{
    int bar, tile;

    run_for(500);
    bar = shown(color, 0, -SHELF);
    tile = shown(color, -SHELF, 0);
    snprintf(text, sizeof(text), "%d pixels in the title bar, %d in the shelf",
             bar, tile);
    printf("# %s\n", text);
    return bar > 50 && tile > 200;
}

int main(void)
{
    uint64_t t;
    Win w;
    int i;

    setup();
    win_open(&w, "lumen-test", 0x404040);
    ok(icon(PINK), "a window has the icon of its desktop file");
    xdg_toplevel_set_app_id(w.top, "Lumen-Other");
    ok(icon(GREEN) && !shown(PINK, 0, 0),
       "another once it says it is another, whatever the case");
    xdg_toplevel_set_app_id(w.top, "Lumen Main Window");
    ok(icon(PINK), "one known by what its desktop file says of its windows");
    xdg_toplevel_set_app_id(w.top, "lumen-pixmap");
    ok(icon(GREEN), "one whose icon is in the old folder of pixmaps");
    xdg_toplevel_set_app_id(w.top, "../applications/lumen-test");
    ok(!icon(PINK) && !shown(GREEN, 0, 0), "a path isn't followed");
    xdg_toplevel_set_app_id(w.top, "lumen-broken");
    ok(!icon(PINK) && !shown(GREEN, 0, 0),
       "one whose picture can't be read has none");
    xdg_toplevel_set_app_id(w.top, "");
    ok(!icon(PINK), "nor one without a name");
    xdg_toplevel_set_app_id(w.top, "lumen-test");
    ok(icon(PINK), "and then has it again");
    for (i = 0; i < 5000; ++i)
        xdg_toplevel_set_app_id(w.top, i % 2 ? "lumen-test" : "lumen-other");
    t = now_ms();
    wl_display_roundtrip(dpy);
    printf("# %d ms\n", (int)(now_ms() - t));
    ok(now_ms() - t < 1000, "one that says another all the time is no burden");
    ok(icon(PINK) && !shown(GREEN, 0, 0), "and has the last it said");

    wl_display_disconnect(dpy);
    printf("1..%d\n", tests);
    return failed;
}
