/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   shelf.c for the Openbox window manager

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   See the COPYING file for a copy of the GNU General Public License.
*/

#include "appicon.h"
#include "appstart.h"
#include "shelf.h"
#include "obrender/color.h"
#include "shelf_kitty.h"
#include "audio.h"
#include "volume-panel.h"
#include "mpris.h"
#include "weather-details.h"
#include "equalizer.h"
#include "equalizer-spectrum.h"
#include "bluetooth.h"
#include "bluetooth-panel.h"
#include "network.h"
#include "network-panel.h"
#include "agenda.h"
#include "calendar-panel.h"
#include "alarms.h"
#include "compose.h"
#include "panel-common.h"
#include "event.h"
#include "grab.h"
#include "openbox.h"
#include "config.h"
#include "client.h"
#include "focus.h"
#include "menu.h"
#include "menuframe.h"
#include "screen.h"
#include "paint.h"
#include "tray.h"
#include "notify.h"
#include "gettext.h"
#include "obrender/render.h"
#include "obrender/font.h"
#include "obrender/theme.h"

#include <arpa/inet.h>
#include <langinfo.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <cairo.h>
#include <pango/pangocairo.h>
#include <math.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <glib/gstdio.h>
#include <time.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#ifdef __linux__
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <sys/socket.h>
#include <glib-unix.h>
#endif

/* The measurements of the "Studio" desktop: 40px tiles 8px apart in islands
   of 16px radius, held 16px off the edge of the screen. */
#define TILE        40
#define TILE_GAP    8
#define TILE_RADIUS 11
#define PAD         8
#define ISLAND_H    (TILE + 2 * PAD)
#define ISLAND_R    16
#define ISLAND_GAP  8
#define ISLANDS     7     /* dock, marked windows, media, weather, usage,
                             Kitty, status */
#define MARKED_W    66    /* the room for the label of the marked windows */
#define EDGE_INSET  16
#define DIVIDER_H   24
#define DIVIDER_W   (1 + 2 * 8)
#define CLOCK_W     78    /* at least */
#define CLOCK_PX    21
#define DATE_PX     11
#define CLOCK_GAP   10          /* from the clock's digits to the date's */
#define GLYPH       15
#define GLYPH_GAP   10
#define TRAY_W      30    /* a status icon and the room around it */
#define TRAY_ICON   20
#define LAN_W       86    /* the glyph and the two rates beside it */
#define LAN_SECS    2     /* what the rates are averaged over */
/* Room the shadow needs left and right of the islands, and above them */
#define SIDE        24
#define LIP         2
#define TICK_MS     250
#define HOP_US      550000   /* a hop of a tile that wants attention */
#define HOPS        3
#define START_HOPS  54           /* while a pin starts: half a minute */
#define APP_HOPS    18           /* and any other application: ten seconds */
#define STARTS_MAX  16           /* at once, */
#define STARTS_TILES 3           /* and those of no pin */
#define ENDED_US    3000000      /* from the end of what was run, when its window
                                    may be another program's to show */
#define BUS_US      300000       /* the word of a start may come so late */
#define SESSION_US  10000000     /* what starts by itself with the session */
#define APPS_US     1500000      /* the first tile waits for its menu */
#define PULSE_US    2000000  /* then its mark fades in and out */
#define HOP_MS      25       /* between the frames of each */
#define PULSE_MS    100
#define ZOOM_MS     16       /* and of the volume's zoom */
#define BEAT_US     1200000  /* between the zooms of what waits for a click */
#define GUEST_US    5000000  /* then a missing desktop file is looked for anew */
#define THUMB_W     224  /* a window's picture over its tile */
#define THUMB_H     140
#define CARD_PAD    8    /* around it, and around all of them */
#define CARD_HEAD   28   /* the icon and the title above it */
#define CARD_SHADOW 24
#define CARD_ICON   16
#define OPEN_MS     350  /* the pointer on a tile before its windows show */
#define CLOSE_MS    300  /* and away from them before they go */
#define LIVE_MS     1000 /* between one picture of them and the next */
#define NOTE_MS     700      /* what the player says about a new track, before
                                its notification is looked at */
#define ART         40
#define BTN         32
#define BTN_GAP     6
#define DAY_W       50   /* a day of the forecast: its glyph and temperature */
#define DAY_GLYPH   18
#define WPAD        16
#define RING        32   /* of a limit, and how thick it is */
#define RING_LINE   5
#define RING_GAP    10   /* to what is beside it */
#define GAUGE_GAP   18   /* between two of them */
#define GAUGES      3
#define KITTY_COLS 22        /* the grid kitty/sprites.py draws */
#define KITTY_ROWS 22
#define KITTY_PX   2
#define MENU_GAP    10    /* between a menu and the island it opens from */
#define HIT_KITTY   (-80)
#define HIT_NET     (-90)
#define HIT_VOL     (-91)
#define HIT_POWER   (-92)
#define HIT_BATT    (-93)
#define HIT_LAN     (-94)
#define HIT_BT      (-95)
#define HIT_CLOCK   (-96)
#define HIT_PREV    (-100)
#define HIT_TRAY    (-200)   /* the first icon; the nth is HIT_TRAY - n */
#define HIT_TOGGLE  (-101)
#define HIT_NEXT    (-102)

StrutPartial shelf_strut;

/* the commands behind the entries of the status glyphs' menus */
static GPtrArray *sys_cmds;

typedef struct {
    gdouble r, g, b;
} Rgb;

typedef enum { G_SOLID, G_VERT, G_HORIZ, G_DIAG, G_CROSS, G_MIRROR } GradKind;

/* A fill: one colour, or stops of the theme's gradient (0, 0.5 and 1; a
   split gradient has a hard edge at 0.5 between c[1] and c[2]). */
typedef struct {
    GradKind kind;
    gboolean split;
    Rgb      c[4];
} Fill;

typedef struct {
    gboolean light;
    Fill     fill;       /* the island's gradient; body is its mean */
    Rgb      body;       /* island material */
    Rgb      ink;
    gdouble  stroke_a;   /* white stroke alpha */
    Rgb      stroke;
    Rgb      shadow;
    gdouble  shadow_near_a, shadow_mid_a;
    gdouble  hover_a;
    Rgb      hover;
    gdouble  divider_a;
    Rgb      divider;
    Rgb      accent;     /* the running mark of the focused window */
    Fill     hover_fill;
    Fill     accent_fill;
} Material;

#define RGB(r, g, b) { (r) / 255.0, (g) / 255.0, (b) / 255.0 }

static const Material mat_dark = {
    FALSE, { G_SOLID }, RGB(0x21, 0x25, 0x2b), RGB(0xe7, 0xe9, 0xe8),
    0.045, RGB(255, 255, 255), RGB(9, 11, 14), 0.38, 0.72,
    0.10, RGB(255, 255, 255), 0.22, RGB(255, 255, 255),
    RGB(0xe7, 0xe9, 0xe8), { G_SOLID }, { G_SOLID }
};
static const Material mat_light = {
    TRUE, { G_SOLID }, RGB(0xec, 0xee, 0xf1), RGB(0x2b, 0x30, 0x36),
    0.82, RGB(255, 255, 255), RGB(20, 22, 26), 0.14, 0.40,
    0.07, RGB(25, 27, 31), 0.22, RGB(30, 34, 39),
    RGB(0x2b, 0x30, 0x36), { G_SOLID }, { G_SOLID }
};

/* The material taken from the Openbox theme in use, see theme_material(). */
static Material mat_theme;

static void set_rgb(cairo_t *cr, Rgb c, gdouble a);

static Rgb rr_rgb(const RrColor *c)
{
    Rgb o = { RrColorRed(c) / 255.0, RrColorGreen(c) / 255.0,
              RrColorBlue(c) / 255.0 };
    return o;
}

static gdouble linear(gdouble v)
{
    return v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

/* WCAG relative luminance */
static gdouble luminance(Rgb c)
{
    return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b);
}

static gdouble contrast(Rgb a, Rgb b)
{
    gdouble la = luminance(a), lb = luminance(b);
    return la > lb ? (la + 0.05) / (lb + 0.05) : (lb + 0.05) / (la + 0.05);
}

/* the colour when it reads on the body, else black or white, whichever does */
static Rgb readable(Rgb c, Rgb body, gdouble min)
{
    const Rgb white = RGB(255, 255, 255), black = RGB(0, 0, 0);
    if (contrast(c, body) >= min) return c;
    return contrast(white, body) > contrast(black, body) ? white : black;
}

static Rgb mix(Rgb a, Rgb b)
{
    Rgb o = { (a.r + b.r) / 2, (a.g + b.g) / 2, (a.b + b.b) / 2 };
    return o;
}

/* the gradient of an Openbox appearance, as a Fill */
static Fill rr_fill(const RrAppearance *a)
{
    const RrSurface *sf = &a->surface;
    Fill f;

    memset(&f, 0, sizeof f);
    f.c[0] = f.c[1] = f.c[2] = f.c[3] = rr_rgb(sf->primary);
    if (!sf->secondary) return f;
    f.c[1] = f.c[2] = f.c[3] = rr_rgb(sf->secondary);
    switch (sf->grad) {
    case RR_SURFACE_SPLIT_VERTICAL:
        f.kind = G_VERT;
        f.split = TRUE;
        if (sf->split_primary && sf->split_secondary) {
            f.c[2] = rr_rgb(sf->split_primary);
            f.c[3] = rr_rgb(sf->split_secondary);
        }
        break;
    case RR_SURFACE_HORIZONTAL:        f.kind = G_HORIZ; break;
    case RR_SURFACE_DIAGONAL:          f.kind = G_DIAG; break;
    case RR_SURFACE_CROSS_DIAGONAL:    f.kind = G_CROSS; break;
    case RR_SURFACE_MIRROR_HORIZONTAL:
    case RR_SURFACE_PYRAMID:           f.kind = G_MIRROR; break;
    case RR_SURFACE_VERTICAL:          f.kind = G_VERT; break;
    default:                           break;
    }
    return f;
}

static Rgb fill_mean(const Fill *f)
{
    return f->kind == G_SOLID ? f->c[0] : mix(f->c[0], f->c[3]);
}

/* make the fill the source of cr for a box */
static void fill_source(cairo_t *cr, const Fill *f, gdouble x, gdouble y,
                        gdouble w, gdouble h, gdouble alpha)
{
    cairo_pattern_t *p;
    gdouble x1 = x, y1 = y, x2 = x, y2 = y + h;

    if (f->kind == G_SOLID) { set_rgb(cr, f->c[0], alpha); return; }
    if (f->kind == G_HORIZ)      { x2 = x + w; y2 = y; }
    else if (f->kind == G_DIAG)  { x2 = x + w; }
    else if (f->kind == G_CROSS) { x1 = x + w; x2 = x; }
    p = cairo_pattern_create_linear(x1, y1, x2, y2);
    #define STOP(o, c) cairo_pattern_add_color_stop_rgba(p, o, c.r, c.g, c.b, alpha)
    if (f->kind == G_MIRROR) {
        STOP(0, f->c[0]); STOP(0.5, f->c[1]); STOP(1, f->c[0]);
    } else if (f->split) {
        STOP(0, f->c[0]); STOP(0.5, f->c[1]);
        STOP(0.5, f->c[2]); STOP(1, f->c[3]);
    } else {
        STOP(0, f->c[0]); STOP(1, f->c[1]);
    }
    #undef STOP
    cairo_set_source(cr, p);
    cairo_pattern_destroy(p);
}

static void hover_source(cairo_t *cr, const Material *m, gdouble x,
                         gdouble y)
{
    if (m->hover_fill.kind != G_SOLID)
        fill_source(cr, &m->hover_fill, x, y, TILE, TILE, m->hover_a);
    else
        set_rgb(cr, m->hover, m->hover_a);
}

/* Build the shelf's material from the colours of the Openbox theme: the
   island is the menu's background, the text its text, the hover its selected
   item and the running mark the title bar of the focused window. */
static const Material *theme_material(void)
{
    const RrTheme *t = ob_rr_theme;
    Material *m = &mat_theme;
    Rgb body, hover, accent;

    if (!t || !t->a_menu || !t->a_menu_selected || !t->a_focused_title ||
        !t->menu_color || !t->menu_border_color || !t->menu_selected_color)
        return &mat_dark;

    m->fill = rr_fill(t->a_menu);
    m->hover_fill = rr_fill(t->a_menu_selected);
    body = fill_mean(&m->fill);
    hover = fill_mean(&m->hover_fill);
    m->accent_fill = rr_fill(t->a_focused_title);
    accent = fill_mean(&m->accent_fill);
    /* a titlebar like the island marks nothing: then the selected item */
    if (contrast(accent, body) < 3.0 && contrast(hover, body) >= 3.0) {
        m->accent_fill = m->hover_fill;
        accent = hover;
    }

    m->body = body;
    m->light = luminance(body) > 0.4;
    m->ink = readable(rr_rgb(t->menu_color), body, 4.5);
    m->stroke = rr_rgb(t->menu_border_color);
    m->stroke_a = contrast(m->stroke, body) > 1.15 ? 0.85 : 0.0;
    m->shadow = m->light ? mat_light.shadow : mat_dark.shadow;
    m->shadow_near_a = m->light ? mat_light.shadow_near_a :
                                  mat_dark.shadow_near_a;
    m->shadow_mid_a = m->light ? mat_light.shadow_mid_a :
                                 mat_dark.shadow_mid_a;
    /* the selected item, but only when it stands out from the island */
    if (contrast(hover, body) >= 1.12 && contrast(m->ink, hover) >= 3.0) {
        m->hover = hover;
        m->hover_a = 0.9;
    } else {
        m->hover_fill.kind = G_SOLID;
        m->hover = m->ink;
        m->hover_a = 0.10;
    }
    m->divider = m->ink;
    m->divider_a = 0.22;
    m->accent = contrast(accent, body) >= 3.0 ? accent : m->ink;
    if (m->accent.r != accent.r || m->accent.g != accent.g ||
        m->accent.b != accent.b)
        m->accent_fill.kind = G_SOLID;
    return m;
}

static gboolean parse_hex(const gchar *s, Rgb *out)
{
    guint r, g, b;
    gchar tail;
    if (!s || sscanf(s, " #%2x%2x%2x %c", &r, &g, &b, &tail) != 3)
        return FALSE;
    out->r = r / 255.0; out->g = g / 255.0; out->b = b / 255.0;
    return TRUE;
}

/* the material with the colours of <colors> laid over it */
static const Material *override_material(const Material *base)
{
    static Material m;
    Rgb c;
    gboolean any = FALSE;

    m = *base;
    if (parse_hex(config_shelf_color_body, &c)) {
        m.body = c; m.fill.kind = G_SOLID; m.fill.c[0] = c;
        m.light = luminance(c) > 0.4;
        if (!parse_hex(config_shelf_color_text, &m.ink))
            m.ink = readable(m.ink, c, 4.5);
        any = TRUE;
    }
    if (parse_hex(config_shelf_color_text, &c)) { m.ink = c; any = TRUE; }
    if (parse_hex(config_shelf_color_hover, &c)) {
        m.hover = c; m.hover_a = 0.9; m.hover_fill.kind = G_SOLID; any = TRUE;
    }
    if (parse_hex(config_shelf_color_accent, &c)) {
        m.accent = c; m.accent_fill.kind = G_SOLID; any = TRUE;
    }
    return any ? &m : base;
}

/* OB_SHELF_DEBUG=1: print the material, for tools/shelf-themes.sh */
static void dump_material(const Material *m)
{
    g_printerr("shelf-material light=%d body=%.3f,%.3f,%.3f "
               "ink=%.3f,%.3f,%.3f contrast=%.2f hover=%.2f accent=%.2f "
               "hover_ink=%.2f\n",
               m->light, m->body.r, m->body.g, m->body.b,
               m->ink.r, m->ink.g, m->ink.b, contrast(m->ink, m->body),
               contrast(m->hover_fill.kind != G_SOLID ?
                        fill_mean(&m->hover_fill) : m->hover, m->body),
               contrast(m->accent, m->body),
               m->hover_a < 0.5 ? 21.0 :
               contrast(m->ink, m->hover_fill.kind != G_SOLID ?
                        fill_mean(&m->hover_fill) : m->hover));
}

/* An application that runs in the windows of another, such as a web
   application installed from a browser: the window's class is the browser's,
   its name the one a desktop file of its own gives in StartupWMClass */
typedef struct {
    gboolean known;      /* there is such a file; else only since matters */
    gint64   since;
    gchar   *name, *command, *icon;
} Guest;

typedef struct {
    ObShelfPin *pin;     /* the pinned application, or NULL */
    RrImage    *pin_icon;    /* or that of one that starts, without a pin */
    ObClient   *client;  /* its window; NULL for a pin that is not running, and
                            for an application that starts */
    gint        x;       /* in window coordinates */
    gint64      alert;   /* since when it wants attention, or 0 */
    gint64      start, rest;   /* it starts since when, and until when */
    const gchar *label;  /* of one that starts, without pin or window: its
                            Start's */
} Tile;

/* An application that somebody started and has no window yet. With neither pin
   nor app it isn't known which one, and nothing shows. */
typedef struct {
    guint       serial;
    ObShelfPin *pin;     /* its pin, or NULL */
    ObApp      *app;     /* or what else is known of it, or NULL */
    RrImage    *icon;
    ObClient   *beside;  /* the window whose menu it was started from */
    const ObClient *tile;     /* the window whose tile hops, for layout() */
    const ObClient *focus;    /* the one in use when it was started */
    gchar      *id;      /* its startup id, or NULL */
    GPid        pid;     /* of its command, or 0 once that ended well */
    gboolean    child;   /* which is ours: we are told how it ended */
    gboolean    landed;  /* it is in its last hop */
    gint64      from;    /* a window that came after this is a new one */
    gint64      ended;   /* when its command did, or 0 */
    gint64      since, until;
} Start;

/* Something to look at: a window that asks for attention, or an application
   that sent a notification (then client is NULL) */
typedef struct {
    ObClient *client;
    gchar    *app, *entry;   /* as app_key() makes them */
    gint64    since;
} Alert;

/* What the volume's glyph tells */
typedef struct {
    gint     level;     /* -1 when it is not a number */
    gboolean muted;
    gchar   *text;      /* under the glyph, or NULL */
    gchar   *device;    /* whose it is, when that is known */
} Volume;

/* What a command prints, kept and refreshed on a timer. */
typedef struct {
    const gchar *command;
    guint        interval;
    gchar       *out;        /* everything it printed, or NULL */
    guint        timer;
    gboolean     running;
} Feed;

typedef struct {
    gchar *day, *temp, *glyph;
} Day;

/* How much of a limit is used */
typedef struct {
    gchar   *label;
    gdouble  used;       /* 0 to 100 */
    gint64   again;      /* when it starts again; 0 when it has */
    gchar   *left;       /* until then */
} Gauge;

static struct {
    ObWindowId           win;
    Feed             media, weather, usage, net, vol;
    gboolean         has_media, has_weather;
    gchar           *art_file;   /* the picture the media island shows */
    RrImage         *art;
    gint             media_x, media_w, weather_x, weather_w;
    gint             usage_x, usage_w, gauge_w;
    gint             kitty_x, kitty_w;   /* Kitty's island, 0 wide when off */
    gint             text_w;     /* the title's room in the media island */
    gboolean         argb;       /* a compositor is running */
    gboolean         shown;
    gint             wx, wy, ww, wh;
    gint             dock_x, dock_w, status_x, status_w, island_y;
    gint             marked_x, marked_w;
    gdouble          volume_x;   /* the middle of the volume's column */
    Volume           volume;     /* as last painted */
    gboolean         volume_own; /* it was the sound server's */
    gint64           zoom;       /* when it last went up or down, or 0 */
    gint             zoom_dir;
    gboolean         show_bt;    /* there is an adapter */
    gdouble          bt_x;       /* the middle of its column */
    guint            bt_n;       /* the connected devices, as last painted */
    gboolean         bt_known;   /* they were counted before */
    gint64           bt_zoom;    /* when one came or went, or 0 */
    gint             bt_dir;
    gint             clock_w;
    gint             tray_n;     /* how many status icons are shown */
    gchar           *lan;        /* the wired interface in use, or NULL */
    guint64          lan_rx, lan_tx;      /* its counters at lan_at */
    gint64           lan_at;
    gchar           *lan_down, *lan_up;   /* the rates, as shown */
    gdouble          lan_x;      /* the middle of its glyph and rates */
    gint             links_fd;   /* the kernel tells of the links here, or -1 */
    guint            links_id, links_later;
    gboolean         show_net;   /* the wifi glyph has something to tell */
    gdouble          net_x;      /* the middle of its column */
    gchar           *net_key;    /* what it is connected to, or NULL */
    gboolean         net_known;  /* net_key is from before */
    gint64           net_zoom;   /* when that changed, or 0 */
    gint             net_dir;
    GArray          *tiles;      /* Tile, the dock's app tiles */
    gboolean         tiles_old;  /* they name a pin or a start that is gone */
    GHashTable      *pin_icons;  /* ObShelfPin* -> RrImage* (or NULL) */
    gint             hover;      /* -1 nothing, 0 the apps tile, n the nth app */
    gchar           *sig;
    gint             press, press_x;  /* a tile held down with button 1 */
    const ObShelfPin *press_pin;      /* whose it is: the tiles may change */
    const ObClient  *press_client;
    gint64           apps_until; /* the first tile stays pressed, or 0 */
    gint64           apps_was;   /* start_menu_since() when it was */
    gboolean         dragging;
    gint             batt_pct;   /* -1 when there is no battery */
    gboolean         batt_charging;
    guint            pins_rev;   /* bumped when the pins change */
    guint            tick_id;
    guint            snap_id;
    cairo_surface_t *bg;         /* what the wallpaper looks like under us */
    GHashTable      *guests;     /* Guest, by the name of the window */
    GSList          *alerts;     /* Alert */
    GSList          *starts;     /* Start */
    cairo_surface_t *base;       /* what paint() drew, but for the tiles that
                                    want attention: those move */
    guint            anim_id;
    GHashTable      *icons;      /* what icon_scaled() drew */
    ObWindowId       backs[ISLANDS];   /* behind each island, when it lets see */
    cairo_surface_t *islands;    /* what islands() drew, and for which sizes */
    gint             islands_x[ISLANDS], islands_w[ISLANDS];
    const Material  *m;
    gboolean         ready;
} S;

/* ---- drawing helpers ---------------------------------------------------- */

static void rrect(cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h,
                  gdouble r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0,          G_PI / 2);
    cairo_arc(cr, x + r,     y + h - r, r, G_PI / 2,   G_PI);
    cairo_arc(cr, x + r,     y + r,     r, G_PI,       3 * G_PI / 2);
    cairo_close_path(cr);
}

static void set_rgb(cairo_t *cr, Rgb c, gdouble a)
{
    cairo_set_source_rgba(cr, c.r, c.g, c.b, a);
}

/* A box blur in three passes closely follows a gaussian of this sigma. */
static void box_blur(guint8 *a, gint w, gint h, gint r)
{
    guint8 *tmp = g_malloc(MAX(w, h));
    gint pass, x, y;
    if (r < 1) { g_free(tmp); return; }
    for (pass = 0; pass < 3; ++pass) {
        for (y = 0; y < h; ++y) {
            guint8 *row = a + y * w;
            gint sum = 0, n = 2 * r + 1;
            for (x = -r; x <= r; ++x) sum += (x >= 0 && x < w ? row[x] : 0);
            for (x = 0; x < w; ++x) {
                tmp[x] = sum / n;
                sum += (x + r + 1 < w ? row[x + r + 1] : 0)
                     - (x - r >= 0 ? row[x - r] : 0);
            }
            memcpy(row, tmp, w);
        }
        for (x = 0; x < w; ++x) {
            gint sum = 0, n = 2 * r + 1;
            for (y = -r; y <= r; ++y)
                sum += (y >= 0 && y < h ? a[y * w + x] : 0);
            for (y = 0; y < h; ++y) {
                tmp[y] = sum / n;
                sum += (y + r + 1 < h ? a[(y + r + 1) * w + x] : 0)
                     - (y - r >= 0 ? a[(y - r) * w + x] : 0);
            }
            for (y = 0; y < h; ++y) a[y * w + x] = tmp[y];
        }
    }
    g_free(tmp);
}

/* css: box-shadow: 0 <dy>px <blur>px <spread>px colour, blur radius = 2 sigma */
static void shadow(cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h,
                   gdouble r, gdouble dy, gdouble blur, gdouble spread,
                   Rgb col, gdouble alpha, gint ww, gint wh)
{
    cairo_surface_t *mask = cairo_image_surface_create(CAIRO_FORMAT_A8, ww, wh);
    cairo_t *mc = cairo_create(mask);
    gint stride = cairo_image_surface_get_stride(mask);
    guint8 *data, *packed;
    gint yy;

    cairo_set_source_rgba(mc, 0, 0, 0, 1);
    rrect(mc, x - spread, y + dy - spread, w + 2 * spread, h + 2 * spread,
          MAX(0, r + spread));
    cairo_fill(mc);
    cairo_destroy(mc);
    cairo_surface_flush(mask);
    data = cairo_image_surface_get_data(mask);
    packed = g_malloc(ww * wh);
    for (yy = 0; yy < wh; ++yy) memcpy(packed + yy * ww, data + yy * stride, ww);
    box_blur(packed, ww, wh, MAX(1, (gint)(blur / 2.0 * 0.6 + 0.5)));
    for (yy = 0; yy < wh; ++yy) memcpy(data + yy * stride, packed + yy * ww, ww);
    g_free(packed);
    cairo_surface_mark_dirty(mask);

    set_rgb(cr, col, alpha);
    cairo_mask_surface(cr, mask, 0, 0);
    cairo_surface_destroy(mask);
}

/* The colour to draw behind a text of colour C; FALSE if there is none, or it
   is too near to the text's and would only smear it. */
static gboolean text_effect(const ObTextEffect *e, const Rgb *c, Rgb *out)
{
    if (!e->on) return FALSE;
    if (!parse_hex(e->color, out)) out->r = out->g = out->b = 0;
    return ABS(0.3 * (c->r - out->r) + 0.59 * (c->g - out->g) +
               0.11 * (c->b - out->b)) > 0.4;
}

/* Shows a text in the current colour, over the shadow and the outline of the
   configuration, to be read on glass with anything behind. lumen_theme.py's
   draw_text() paints the same. */
void shelf_show_text(cairo_t *cr, PangoLayout *l)
{
    static const struct { gdouble width, alpha; } soft[] = {
        { 1, 0.2 }, { 0.6, 0.35 }, { 0.25, 0.6 }
    };
    const ObTextEffect *sh = &config_shelf_text_shadow;
    const ObTextEffect *ol = &config_shelf_text_outline;
    Rgb c, sc, oc;
    gdouble a, x, y;
    gboolean shade, line;
    guint i;

    if ((sh->on || ol->on) &&
        cairo_pattern_get_rgba(cairo_get_source(cr), &c.r, &c.g, &c.b, &a) ==
        CAIRO_STATUS_SUCCESS)
    {
        const gdouble thick = ol->on ? 2 * ol->size : 0;

        shade = text_effect(sh, &c, &sc);
        line = text_effect(ol, &c, &oc);
        cairo_get_current_point(cr, &x, &y);
        cairo_save(cr);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        if (shade) {
            const gdouble s = sh->strength / 100.0 * a;

            cairo_new_path(cr);
            cairo_move_to(cr, x + sh->distance, y + sh->distance);
            pango_cairo_layout_path(cr, l);
            for (i = 0; sh->size && i < G_N_ELEMENTS(soft); ++i) {
                set_rgb(cr, sc, soft[i].alpha * s);
                cairo_set_line_width(cr, (line ? thick : 0) +
                                     2 * sh->size * soft[i].width);
                cairo_stroke_preserve(cr);
            }
            set_rgb(cr, sc, s);
            if (line) {
                cairo_set_line_width(cr, thick);
                cairo_stroke_preserve(cr);
            }
            cairo_fill(cr);
        }
        if (line) {
            cairo_new_path(cr);
            cairo_move_to(cr, x, y);
            pango_cairo_layout_path(cr, l);
            set_rgb(cr, oc, ol->strength / 100.0 * a);
            cairo_set_line_width(cr, thick);
            cairo_stroke(cr);
        }
        cairo_new_path(cr);
        cairo_restore(cr);
        cairo_move_to(cr, x, y);
    }
    pango_cairo_show_layout(cr, l);
}

/* Around what draws an icon or a graphic in the w x h at x, y: back() puts it
   over the same shadow and outline as shelf_show_text(), whatever its shape. ink:
   the colour of the texts beside it. */
typedef struct { gboolean shade, line; Rgb sc, oc; } Back;

static Back back_begin(cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h,
                       Rgb ink)
{
    const ObTextEffect *sh = &config_shelf_text_shadow;
    const ObTextEffect *ol = &config_shelf_text_outline;
    Back b;

    b.shade = text_effect(sh, &ink, &b.sc);
    b.line = text_effect(ol, &ink, &b.oc);
    if (b.shade || b.line) {
        const gdouble m = 2 + (b.line ? ol->size : 0) +
            (b.shade ? sh->distance + 2 * sh->size : 0);

        cairo_save(cr);
        cairo_new_path(cr);
        cairo_rectangle(cr, x - m, y - m, w + 2 * m, h + 2 * m);
        cairo_clip(cr);
        cairo_push_group(cr);
    }
    return b;
}

/* a, w x h, grown by r pixels to every side */
static guint8 *grown(const guint8 *a, gint w, gint h, gdouble r)
{
    guint8 *out = g_memdup2(a, w * h);
    const gint n = (gint)ceil(r);
    gint dx, dy, x, y;

    for (dy = -n; dy <= n; ++dy)
        for (dx = -n; dx <= n; ++dx) {
            const guint part =
                256 * CLAMP(r + 1 - sqrt(dx * dx + dy * dy), 0, 1);
            const gint x0 = MAX(0, dx), x1 = MIN(w, w + dx);

            if (!part) continue;
            for (y = MAX(0, dy); y < MIN(h, h + dy); ++y) {
                const guint8 *from = a + (y - dy) * w - dx;
                guint8 *to = out + y * w;
                for (x = x0; x < x1; ++x) {
                    const guint8 v = from[x] * part >> 8;
                    to[x] = MAX(to[x], v);
                }
            }
        }
    return out;
}

/* Paints a, w x h, in a colour where the group at is, d pixels lower and to
   the right */
static void back_paint(cairo_t *cr, cairo_pattern_t *at, const guint8 *a,
                       gint w, gint h, gdouble d, Rgb c, gdouble alpha)
{
    cairo_surface_t *group, *mask = cairo_image_surface_create(
        CAIRO_FORMAT_A8, w, h);
    const gint stride = cairo_image_surface_get_stride(mask);
    guint8 *data = cairo_image_surface_get_data(mask);
    cairo_pattern_t *p;
    cairo_matrix_t to;
    gdouble ox, oy;
    gint y;

    if (data) {
        for (y = 0; y < h; ++y) memcpy(data + y * stride, a + y * w, w);
        cairo_surface_mark_dirty(mask);
        cairo_pattern_get_surface(at, &group);
        cairo_surface_get_device_offset(group, &ox, &oy);
        cairo_surface_set_device_offset(mask, ox + d, oy + d);
        p = cairo_pattern_create_for_surface(mask);
        cairo_pattern_get_matrix(at, &to);
        cairo_pattern_set_matrix(p, &to);
        set_rgb(cr, c, alpha);
        cairo_mask(cr, p);
        cairo_pattern_destroy(p);
    }
    cairo_surface_destroy(mask);
}

static void back(cairo_t *cr, Back b)
{
    const ObTextEffect *sh = &config_shelf_text_shadow;
    const ObTextEffect *ol = &config_shelf_text_outline;
    cairo_pattern_t *group;
    cairo_surface_t *img;
    gint w, h;

    if (!b.shade && !b.line) return;
    group = cairo_pop_group(cr);
    if (cairo_pattern_get_surface(group, &img) == CAIRO_STATUS_SUCCESS &&
        cairo_surface_get_type(img) == CAIRO_SURFACE_TYPE_IMAGE &&
        cairo_image_surface_get_format(img) == CAIRO_FORMAT_ARGB32 &&
        (w = cairo_image_surface_get_width(img)) > 0 &&
        (h = cairo_image_surface_get_height(img)) > 0)
    {
        guint8 *a = g_malloc(w * h);
        gdouble k = 1, k0 = 0;    /* the pixels of a unit: some are drawn larger */
        guint8 *whole = NULL, top = 0;
        gint x, y;

        cairo_user_to_device_distance(cr, &k, &k0);
        k = hypot(k, k0);
        cairo_surface_flush(img);
        for (y = 0; y < h; ++y) {
            const guint32 *row = (const guint32*)
                (cairo_image_surface_get_data(img) +
                 y * cairo_image_surface_get_stride(img));
            for (x = 0; x < w; ++x) {
                a[y * w + x] = row[x] >> 24;
                top = MAX(top, a[y * w + x]);
            }
        }
        if (b.line) {
            guint8 *more = grown(a, w, h, ol->size * k);
            whole = a;
            a = more;
        }
        if (b.shade) {
            guint8 *soft = g_memdup2(a, w * h);
            const gint r = sh->size ? MAX(1, (gint)(sh->size * k / 2 + 0.5)) : 0;

            box_blur(soft, w, h, r);
            /* thin lines blurred are faint */
            for (x = 0; r && x < w * h; ++x)
                soft[x] = 255 - (255 - soft[x]) * (255 - soft[x]) / 255;
            back_paint(cr, group, soft, w, h, sh->distance * k, b.sc,
                       sh->strength / 100.0);
            g_free(soft);
        }
        if (b.line) {
            /* only around what is faded: through it the outline would show */
            for (x = 0; top < 160 && x < w * h; ++x) a[x] -= whole[x];
            back_paint(cr, group, a, w, h, 0, b.oc, ol->strength / 100.0);
        }
        g_free(whole);
        g_free(a);
    }
    cairo_set_source(cr, group);
    cairo_paint(cr);
    cairo_pattern_destroy(group);
    cairo_restore(cr);
}

void shelf_show_picture(cairo_t *cr, cairo_surface_t *alone,
                        const struct _RrColor *ink)
{
    const Rgb c = { ink->r / 255.0, ink->g / 255.0, ink->b / 255.0 };
    const Back b = back_begin(cr, 0, 0, cairo_image_surface_get_width(alone),
                              cairo_image_surface_get_height(alone), c);

    cairo_set_source_surface(cr, alone, 0, 0);
    cairo_paint(cr);
    back(cr, b);
}

static PangoLayout *text(cairo_t *cr, const gchar *str, gdouble px,
                         PangoWeight weight)
{
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd =
        pango_font_description_from_string(config_shelf_font &&
                                           *config_shelf_font ?
                                           config_shelf_font : "Sans");
    pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
    pango_font_description_set_weight(fd, weight);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, str, -1);
    pango_font_description_free(fd);
    return l;
}

/* How far below the top of its digits the middle of a line is, which is what
   the functions that draw text take, and how tall the digits are */
static gdouble digits_offset(cairo_t *cr, gdouble px, PangoWeight weight,
                             gdouble *height)
{
    PangoLayout *l = text(cr, "0", px, weight);
    PangoRectangle ink, logical;

    pango_layout_get_pixel_extents(l, &ink, &logical);
    g_object_unref(l);
    *height = ink.height;
    return logical.height / 2.0 - ink.y;
}

/* The two lines an island at y holds, the large one over the small one, as the
   clock and the date: the middle of each (what the functions that draw text
   take) and of the large one's digits. They are centred by the digits' own
   height, since where they sit in a line depends on the font. */
typedef struct { gdouble large, small, digits; } Lines;

static Lines island_lines(cairo_t *cr, gdouble y)
{
    Lines r;
    gdouble ch, co = digits_offset(cr, CLOCK_PX, PANGO_WEIGHT_SEMIBOLD, &ch);
    gdouble dh, d0 = digits_offset(cr, DATE_PX, PANGO_WEIGHT_MEDIUM, &dh);
    gdouble top = y + floor((ISLAND_H - (ch + CLOCK_GAP + dh)) / 2.0 + 0.5);

    r.large = top + co;
    r.small = top + ch + CLOCK_GAP + d0;
    r.digits = top + ch / 2.0;
    return r;
}

static void centred_text(cairo_t *cr, const gchar *str, gdouble px,
                         PangoWeight weight, gdouble cx, gdouble cy,
                         Rgb col, gdouble alpha)
{
    PangoLayout *l = text(cr, str, px, weight);
    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(l, &ink, &logical);
    set_rgb(cr, col, alpha);
    cairo_move_to(cr, cx - logical.width / 2.0, cy - logical.height / 2.0);
    shelf_show_text(cr, l);
    g_object_unref(l);
}

/* Text whose digits all take the same room, so a clock doesn't shake when
   they change. Returns its width; draws it centred on cy, in the current
   colour, when asked to. */
static gdouble steady_text(cairo_t *cr, const gchar *str, gdouble px,
                           PangoWeight weight, gdouble x, gdouble cy,
                           gboolean draw)
{
    gdouble x0 = x, cell = 0;
    const gchar *c;
    PangoLayout *l = text(cr, "", px, weight);
    PangoRectangle r;

    for (c = "0123456789"; *c; ++c) {
        pango_layout_set_text(l, c, 1);
        pango_layout_get_extents(l, NULL, &r);
        cell = MAX(cell, (gdouble)r.width / PANGO_SCALE);
    }
    cell = ceil(cell);
    for (c = str; *c; ) {
        /* what is between digits goes together */
        gint n = 1;
        gdouble w;
        if (!g_ascii_isdigit(*c))
            while (c[n] && !g_ascii_isdigit(c[n])) ++n;
        pango_layout_set_text(l, c, n);
        pango_layout_get_extents(l, NULL, &r);
        w = (gdouble)r.width / PANGO_SCALE;
        if (draw) {
            gdouble off = g_ascii_isdigit(*c) ? (cell - w) / 2.0 : 0;
            cairo_move_to(cr, x + off,
                          cy - (gdouble)r.height / PANGO_SCALE / 2.0);
            shelf_show_text(cr, l);
        }
        x += g_ascii_isdigit(*c) ? cell : w;
        c += n;
    }
    g_object_unref(l);
    return x - x0;
}

/* Lucide-style glyphs, 24 unit grid drawn with a 2 unit round stroke. */
static void glyph_begin(cairo_t *cr, gdouble x, gdouble y, Rgb ink)
{
    cairo_new_path(cr);   /* text leaves a current point behind */
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, GLYPH / 24.0, GLYPH / 24.0);
    cairo_set_line_width(cr, 2);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    set_rgb(cr, ink, 1);
}

/* A line across a glyph, with some air at its side: it is off */
static void glyph_slash(cairo_t *cr)
{
    cairo_new_path(cr);
    cairo_move_to(cr, 4, 2.5); cairo_line_to(cr, 22, 20.5);
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
    cairo_set_line_width(cr, 3);
    cairo_stroke(cr);
    cairo_restore(cr);
    cairo_move_to(cr, 2.5, 3); cairo_line_to(cr, 21, 21.5);
    cairo_stroke(cr);
}

/* waves: how many of the three are lit; -1 when it is off */
static void glyph_wifi(cairo_t *cr, gdouble x, gdouble y, Rgb ink, gint waves)
{
    static const gdouble radius[] = { 4.8, 8.5, 13 };
    static const gdouble middle[] = { 18.5, 19, 18.5 };
    gint i;
    const Back b = back_begin(cr, x, y, GLYPH, GLYPH, ink);

    cairo_push_group(cr);
    glyph_begin(cr, x, y, ink);
    cairo_arc(cr, 12, 20, 0.01, 0, 2 * G_PI);
    set_rgb(cr, ink, waves ? 1 : 0.35);
    cairo_stroke(cr);
    for (i = 0; i < 3; ++i) {
        cairo_new_path(cr);
        cairo_arc(cr, 12, middle[i], radius[i], G_PI * 1.2, G_PI * 1.8);
        set_rgb(cr, ink, waves < 0 || i < waves ? 1 : 0.35);
        cairo_stroke(cr);
    }
    if (waves < 0) {
        set_rgb(cr, ink, 1);
        glyph_slash(cr);
    }
    cairo_restore(cr);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, waves < 0 ? 0.5 : 1);
    back(cr, b);
}

static void glyph_lan(cairo_t *cr, gdouble x, gdouble y, Rgb ink)
{
    const Back b = back_begin(cr, x, y, GLYPH, GLYPH, ink);

    glyph_begin(cr, x, y, ink);
    cairo_rectangle(cr, 9, 2, 6, 6);
    cairo_rectangle(cr, 2, 16, 6, 6);
    cairo_rectangle(cr, 16, 16, 6, 6);
    cairo_move_to(cr, 5, 16); cairo_line_to(cr, 5, 12);
    cairo_line_to(cr, 19, 12); cairo_line_to(cr, 19, 16);
    cairo_move_to(cr, 12, 12); cairo_line_to(cr, 12, 8);
    cairo_stroke(cr);
    cairo_restore(cr);
    back(cr, b);
}

/* A small arrow centred on x, y: not every font has one */
static void glyph_arrow(cairo_t *cr, gdouble x, gdouble y, gboolean up,
                        Rgb ink, gdouble alpha)
{
    gdouble d = up ? -1 : 1;
    const Back b = back_begin(cr, x - 4, y - 5, 8, 10, ink);

    cairo_new_path(cr);
    cairo_save(cr);
    cairo_set_line_width(cr, 1.2);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    set_rgb(cr, ink, alpha);
    cairo_move_to(cr, x, y - 3.5 * d); cairo_line_to(cr, x, y + 3.5 * d);
    cairo_move_to(cr, x - 2.5, y + d); cairo_line_to(cr, x, y + 3.5 * d);
    cairo_line_to(cr, x + 2.5, y + d);
    cairo_stroke(cr);
    cairo_restore(cr);
    back(cr, b);
}

/* A wave less when it is low, none at 0; a level of -1 is not known */
static void glyph_volume(cairo_t *cr, gdouble x, gdouble y, Rgb ink,
                         gint level, gboolean muted)
{
    const Back b = back_begin(cr, x, y, GLYPH, GLYPH, ink);

    cairo_push_group(cr);
    glyph_begin(cr, x, y, ink);
    cairo_move_to(cr, 11, 4.7); cairo_line_to(cr, 6.5, 9); cairo_line_to(cr, 3, 9);
    cairo_line_to(cr, 3, 15); cairo_line_to(cr, 6.5, 15); cairo_line_to(cr, 11, 19.3);
    cairo_close_path(cr); cairo_stroke(cr);
    if (level) {
        cairo_new_path(cr); cairo_arc(cr, 11, 12, 6, -G_PI / 4, G_PI / 4);
        cairo_stroke(cr);
    }
    if (level < 0 || level >= 50) {
        cairo_new_path(cr); cairo_arc(cr, 11, 12, 10.5, -G_PI / 4, G_PI / 4);
        cairo_stroke(cr);
    }
    if (muted) glyph_slash(cr);
    cairo_restore(cr);
    cairo_pop_group_to_source(cr);
    cairo_paint(cr);
    back(cr, b);
}

static void glyph_mic(cairo_t *cr, gdouble x, gdouble y, Rgb ink,
                      gboolean muted)
{
    const Back b = back_begin(cr, x, y, GLYPH, GLYPH, ink);

    cairo_push_group(cr);
    glyph_begin(cr, x, y, ink);
    rrect(cr, 9, 2, 6, 13, 3);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_move_to(cr, 19, 10); cairo_line_to(cr, 19, 12);
    cairo_arc(cr, 12, 12, 7, 0, G_PI);
    cairo_line_to(cr, 5, 10);
    cairo_stroke(cr);
    cairo_move_to(cr, 12, 19); cairo_line_to(cr, 12, 22);
    cairo_stroke(cr);
    if (muted) glyph_slash(cr);
    cairo_restore(cr);
    cairo_pop_group_to_source(cr);
    cairo_paint(cr);
    back(cr, b);
}

/* on: 0 it is off, 1 on, 2 with something connected */
static void glyph_bluetooth(cairo_t *cr, gdouble x, gdouble y, Rgb ink,
                            Rgb accent, gint on)
{
    const Back b = back_begin(cr, x, y, GLYPH, GLYPH, ink);

    cairo_push_group(cr);
    glyph_begin(cr, x, y, ink);
    cairo_move_to(cr, 7, 7); cairo_line_to(cr, 17, 17);
    cairo_line_to(cr, 12, 22); cairo_line_to(cr, 12, 2);
    cairo_line_to(cr, 17, 7); cairo_line_to(cr, 7, 17);
    cairo_stroke(cr);
    if (!on) glyph_slash(cr);
    if (on > 1) {
        cairo_new_path(cr);
        cairo_arc(cr, 21, 12, 3, 0, 2 * G_PI);
        set_rgb(cr, accent, 1);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, on ? 1 : 0.5);
    back(cr, b);
}

static void glyph_battery(cairo_t *cr, gdouble x, gdouble y, Rgb ink,
                          gint pct, gboolean charging)
{
    const Back b = back_begin(cr, x, y, GLYPH, GLYPH, ink);

    glyph_begin(cr, x, y, ink);
    rrect(cr, 2, 6.5, 17, 11, 2.5);
    cairo_stroke(cr);
    cairo_move_to(cr, 22, 10.5); cairo_line_to(cr, 22, 13.5);
    cairo_stroke(cr);
    if (charging) {
        cairo_move_to(cr, 11.5, 8); cairo_line_to(cr, 8.5, 12.5);
        cairo_line_to(cr, 12.5, 12.5); cairo_line_to(cr, 9.5, 17);
        cairo_stroke(cr);
    } else {
        rrect(cr, 4.5, 9, MAX(1.5, 12 * CLAMP(pct, 0, 100) / 100.0), 6, 1);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    back(cr, b);
}

static void glyph_power(cairo_t *cr, gdouble x, gdouble y, Rgb ink)
{
    const Back b = back_begin(cr, x, y, GLYPH, GLYPH, ink);

    glyph_begin(cr, x, y, ink);
    cairo_move_to(cr, 12, 2); cairo_line_to(cr, 12, 12); cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_arc(cr, 12, 13, 9, -G_PI * 0.30, G_PI * 1.30 - 2 * G_PI + 2 * G_PI);
    cairo_stroke(cr);
    cairo_restore(cr);
    back(cr, b);
}

static void glyph_apps(cairo_t *cr, gdouble cx, gdouble cy, Rgb ink)
{
    const Back b = back_begin(cr, cx - 8, cy - 8, 16, 16, ink);

    gint i;
    for (i = 0; i < 4; ++i) {
        cairo_arc(cr, cx + (i % 2 ? 5 : -5), cy + (i / 2 ? 5 : -5), 2.6, 0,
                  2 * G_PI);
        set_rgb(cr, ink, 1);
        cairo_fill(cr);
    }
    back(cr, b);
}

/* The picture of an icon that suits a size */
static RrImagePic *icon_pic(RrImage *image, gint size)
{
    RrImagePic *best = NULL;
    RrImageSet *set;
    gint i;

    if (!image || !(set = image->set)) return NULL;
    for (i = 0; i < set->n_original; ++i) {
        RrImagePic *p = set->original[i];
        if (!best ||
            (best->width < size && p->width > best->width) ||
            (p->width >= size && p->width < best->width))
            best = p;
    }
    return best && best->width > 0 && best->height > 0 ? best : NULL;
}

/* The same as a premultiplied cairo surface; NULL when cairo can't hold it */
static cairo_surface_t *icon_surface(RrImage *image, gint size)
{
    RrImagePic *best = icon_pic(image, size);
    cairo_surface_t *s;
    guint32 *dst;
    gint i, n;

    if (!best) return NULL;
    s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                   best->width, best->height);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(s);
        return NULL;
    }
    dst = (guint32*)cairo_image_surface_get_data(s);
    n = best->width * best->height;
    cairo_surface_flush(s);
    for (i = 0; i < n; ++i) {
        guint32 p = best->data[i];
        guint a = p >> 24, r = (p >> 16) & 0xff, g = (p >> 8) & 0xff,
              b = p & 0xff;
        dst[i] = (a << 24) | ((r * a / 255) << 16) | ((g * a / 255) << 8) |
                 (b * a / 255);
    }
    cairo_surface_mark_dirty(s);
    return s;
}

/* An icon drawn at a size, centred in a square of it or stretched over it.
   Kept, since every repaint wants the same ones and shrinking a large picture
   is slow; by what the picture is, as applications change theirs. The surface
   stays ours. */
#define ICONS_KEPT 128

static cairo_surface_t *icon_scaled(RrImage *image, gint size, gint from,
                                    gboolean stretch)
{
    RrImagePic *pic = icon_pic(image, from);
    cairo_surface_t *src, *s;
    cairo_t *cr;
    gdouble kx, ky;
    guint64 hash = G_GUINT64_CONSTANT(14695981039346656037);
    gsize i, n;
    gchar *key;

    if (!pic) return NULL;
    /* pic->sum is the same for the frames of an icon that turns */
    n = (gsize)pic->width * pic->height;
    for (i = 0; i < n; ++i)
        hash = (hash ^ pic->data[i]) * G_GUINT64_CONSTANT(1099511628211);
    key = g_strdup_printf("%" G_GINT64_MODIFIER "x:%dx%d:%d:%d", hash,
                          pic->width, pic->height, size, stretch);
    if (!S.icons)
        S.icons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                        (GDestroyNotify)cairo_surface_destroy);
    if ((s = g_hash_table_lookup(S.icons, key))) {
        g_free(key);
        return s;
    }
    if (g_hash_table_size(S.icons) >= ICONS_KEPT)
        g_hash_table_remove_all(S.icons);

    if (!(src = icon_surface(image, from))) {
        g_free(key);
        return NULL;
    }
    kx = (gdouble)size / pic->width;
    ky = (gdouble)size / pic->height;
    if (!stretch) kx = ky = MIN(kx, ky);
    s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cr = cairo_create(s);
    cairo_translate(cr, (size - pic->width * kx) / 2.0,
                    (size - pic->height * ky) / 2.0);
    cairo_scale(cr, kx, ky);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(src);
    g_hash_table_insert(S.icons, key, s);
    return s;
}

static void guest_free(Guest *g)
{
    g_free(g->name);
    g_free(g->command);
    g_free(g->icon);
    g_slice_free(Guest, g);
}

/* Whose window it is when it isn't its class's, or NULL */
static const Guest *guest_of(const ObClient *c)
{
    const gint64 now = g_get_monotonic_time();
    GKeyFile *kf;
    Guest *g;
    gchar *file, *wm;

    if (!c->name || !*c->name || !c->class || strchr(c->name, '/') ||
        !g_ascii_strcasecmp(c->name, c->class))
        return NULL;
    if (!S.guests)
        S.guests = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                         (GDestroyNotify)guest_free);
    g = g_hash_table_lookup(S.guests, c->name);
    if (g && (g->known || now - g->since < GUEST_US))
        return g->known ? g : NULL;

    g = g_slice_new0(Guest);
    g->since = now;
    kf = g_key_file_new();
    file = g_strdup_printf("applications/%s.desktop", c->name);
    if (g_key_file_load_from_data_dirs(kf, file, NULL, G_KEY_FILE_NONE, NULL))
    {
        wm = g_key_file_get_string(kf, "Desktop Entry", "StartupWMClass",
                                   NULL);
        if (!g_strcmp0(wm, c->name)) {
            gchar *exec = g_key_file_get_string(kf, "Desktop Entry", "Exec",
                                                NULL);
            g->known = TRUE;
            g->name = g_key_file_get_locale_string(kf, "Desktop Entry", "Name",
                                                   NULL, NULL);
            g->icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
            g->command = app_plain_command(exec);
            g_free(exec);
        }
        g_free(wm);
    }
    g_free(file);
    g_key_file_free(kf);
    g_hash_table_replace(S.guests, g_strdup(c->name), g);
    return g->known ? g : NULL;
}

/* The label's first letter, for a tile without a picture */
static const gchar *tile_label(const Tile *t)
{
    ObClient *c = t->client;
    if (t->pin && t->pin->name && *t->pin->name) return t->pin->name;
    if (c) {
        const Guest *g = guest_of(c);
        if (g && g->name && *g->name) return g->name;
        return c->class && *c->class ? c->class : c->name;
    }
    return t->pin ? t->pin->command : t->label;
}

static void draw_tile(cairo_t *cr, const Tile *t, gdouble x, gdouble y,
                      const Material *m)
{
    ObClient *c = t->client;
    gboolean iconic = c && c->iconic;
    cairo_surface_t *ic = icon_scaled(t->pin_icon ? t->pin_icon :
                                      c ? c->icon_set : NULL, TILE, TILE,
                                      TRUE);
    Back b;

    if (ic) b = back_begin(cr, x, y, TILE, TILE, m->ink);
    cairo_save(cr);
    rrect(cr, x, y, TILE, TILE, TILE_RADIUS);
    cairo_clip(cr);
    if (ic) {
        cairo_set_source_surface(cr, ic, x, y);
        cairo_paint_with_alpha(cr, iconic ? 0.5 : 1.0);
    } else {
        gchar init[8] = "?";
        const gchar *name = tile_label(t);
        if (name && *name)
            g_unichar_to_utf8(g_unichar_toupper(g_utf8_get_char(name)), init),
            init[g_utf8_next_char(name) - name] = 0;
        cairo_set_source_rgba(cr, m->ink.r, m->ink.g, m->ink.b, 0.14);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_save(cr);
        centred_text(cr, init, 20, PANGO_WEIGHT_SEMIBOLD, x + TILE / 2.0,
                     y + TILE / 2.0, m->ink, iconic ? 0.5 : 1);
    }
    cairo_restore(cr);
    if (ic) back(cr, b);
}

/* A status icon, centred in its column; its first letter when the
   application gave no picture we can read */
static void draw_tray_item(cairo_t *cr, const ObTrayItem *it, gdouble x,
                           gdouble y, gboolean hover, const Material *m)
{
    gboolean symbolic;
    cairo_surface_t *ic = icon_scaled(tray_item_icon(it, &symbolic), TRAY_ICON,
                                      2 * TRAY_ICON, FALSE);
    gdouble ox = x + (TRAY_W - TRAY_ICON) / 2.0, oy = y - TRAY_ICON / 2.0;

    if (hover) {
        rrect(cr, x, y - TRAY_W / 2.0, TRAY_W, TRAY_W, 8);
        set_rgb(cr, m->ink, 0.12);
        cairo_fill(cr);
    }
    cairo_save(cr);
    if (ic) {
        const Back b = back_begin(cr, ox, oy, TRAY_ICON, TRAY_ICON, m->ink);

        if (symbolic) {
            set_rgb(cr, m->ink, 1);
            cairo_mask_surface(cr, ic, ox, oy);
        } else {
            cairo_set_source_surface(cr, ic, ox, oy);
            cairo_paint(cr);
        }
        back(cr, b);
    } else {
        gchar init[8] = "";
        init[g_unichar_to_utf8(g_unichar_toupper(
                                   g_utf8_get_char(tray_item_title(it))),
                               init)] = 0;
        rrect(cr, ox, oy, TRAY_ICON, TRAY_ICON, 5);
        set_rgb(cr, m->ink, 0.14);
        cairo_fill(cr);
        centred_text(cr, init, 12, PANGO_WEIGHT_SEMIBOLD, x + TRAY_W / 2.0, y,
                     m->ink, 1);
    }
    cairo_restore(cr);
}

/* ---- layout --------------------------------------------------------------- */

static gboolean listed(ObClient *c)
{
    return !c->skip_taskbar &&
           (c->desktop == DESKTOP_ALL || c->desktop == screen_desktop);
}

static gboolean covered_by_fullscreen(void)
{
    return focus_client && focus_client->fullscreen &&
           (focus_client->desktop == DESKTOP_ALL ||
            focus_client->desktop == screen_desktop);
}

/* The pin's window class: named in rc.xml, else the command's first word */
/* The class of a pin's windows: what it says, or its command's first word */
static gchar *pin_class(const ObShelfPin *p)
{
    gchar *first, *word;

    if (p->wmclass && *p->wmclass) return g_strdup(p->wmclass);
    first = g_strndup(p->command, strcspn(p->command, " \t"));
    word = g_path_get_basename(first);
    g_free(first);
    return word;
}

static gboolean pin_matches(const ObShelfPin *p, const ObClient *c)
{
    gchar *want;
    gboolean ok;

    if (c->mark) return FALSE;
    want = pin_class(p);
    ok = (c->class && !g_ascii_strcasecmp(c->class, want) && !guest_of(c)) ||
         (c->name && !g_ascii_strcasecmp(c->name, want));
    g_free(want);
    return ok;
}

static gboolean pinned(const ObClient *c)
{
    GSList *it;
    for (it = config_shelf_pins; it; it = g_slist_next(it))
        if (pin_matches(it->data, c)) return TRUE;
    return FALSE;
}

/* ---- the media and weather islands --------------------------------------- */

/* The nth line a feed printed, stripped ("" when it has none) */
static gchar *feed_line(const Feed *f, gint n)
{
    gchar **v;
    gchar *r;
    if (!f->out) return g_strdup("");
    v = g_strsplit(f->out, "\n", 0);
    r = g_strdup(g_strv_length(v) > (guint)n ? v[n] : "");
    g_strfreev(v);
    return g_strstrip(r);
}

static gboolean media_shown(void)
{
    gchar *st;
    gboolean ok;
    if (!S.has_media) return FALSE;
    st = feed_line(&S.media, 0);
    ok = !g_ascii_strcasecmp(st, "playing") || !g_ascii_strcasecmp(st, "paused");
    g_free(st);
    return ok;
}

static gboolean media_playing(void)
{
    gchar *st = feed_line(&S.media, 0);
    gboolean ok = !g_ascii_strcasecmp(st, "playing");
    g_free(st);
    return ok;
}

static gboolean weather_shown(void)
{
    gchar *t;
    gboolean ok;
    if (!S.has_weather) return FALSE;
    t = feed_line(&S.weather, 0);
    ok = !!*t;
    g_free(t);
    return ok;
}

/* The forecast days ("day|temperature|glyph" lines): up to three */
static gint weather_days(Day days[3])
{
    gint i, n = 0;
    for (i = 2; i < 5; ++i) {
        gchar *l = feed_line(&S.weather, i);
        gchar **v;

        if (!*l) { g_free(l); break; }   /* the rest is for its card */
        v = g_strsplit(l, "|", 3);
        if (g_strv_length(v) == 3) {
            days[n].day = g_strdup(v[0]);
            days[n].temp = g_strdup(v[1]);
            days[n].glyph = g_strdup(v[2]);
            ++n;
        }
        g_strfreev(v);
        g_free(l);
    }
    return n;
}

static void days_free(Day days[3], gint n)
{
    while (n--) {
        g_free(days[n].day);
        g_free(days[n].temp);
        g_free(days[n].glyph);
    }
}

/* How long it takes, in its two largest units */
static gchar *time_left(gint64 secs)
{
    const gint64 m = MAX((secs + 59) / 60, 1);

    if (m >= 24 * 60)
        return g_strdup_printf(_("%d d %d h"), (gint)(m / (24 * 60)),
                               (gint)(m / 60 % 24));
    if (m >= 60)
        return g_strdup_printf(_("%d h %d min"), (gint)(m / 60),
                               (gint)(m % 60));
    return g_strdup_printf(_("%d min"), (gint)m);
}

static void gauges_free(Gauge *g, gint n)
{
    while (n--) {
        g_free(g[n].label);
        g_free(g[n].left);
    }
}

/* What the usage command printed, as it is now. told: for how many seconds
   that is known. */
static gint gauges(Gauge g[GAUGES], gint64 *told)
{
    const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
    gchar *l = feed_line(&S.usage, 0);
    gint i, n = 0;

    *told = MAX(now - g_ascii_strtoll(l, NULL, 10), 0);
    g_free(l);
    for (i = 1; i <= GAUGES; ++i) {
        gchar **v;

        l = feed_line(&S.usage, i);
        v = g_strsplit(l, "|", 3);
        if (g_strv_length(v) == 3 && g_utf8_validate(v[0], -1, NULL)) {
            const gdouble used = g_ascii_strtod(v[1], NULL);

            g[n].again = g_ascii_strtoll(v[2], NULL, 10);
            /* nothing is used of what started again */
            if (g[n].again <= now) g[n].again = 0;
            g[n].used = g[n].again && used > 0 ? MIN(used, 100) : 0;
            g[n].left = g[n].again ? time_left(g[n].again - now) :
                g_strdup("\342\200\224");
            g[n].label = g_strdup(v[0]);
            ++n;
        }
        g_strfreev(v);
        g_free(l);
    }
    return n;
}

static gint text_width(cairo_t *cr, const gchar *str, gdouble px,
                       PangoWeight weight)
{
    PangoLayout *l = text(cr, str, px, weight);
    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(l, &ink, &logical);
    g_object_unref(l);
    return logical.width;
}

/* Sizes of the two islands, from what their commands printed */
static void layout_islands(void)
{
    cairo_surface_t *sc = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t *cr = cairo_create(sc);

    S.media_w = S.weather_w = S.usage_w = S.kitty_w = 0;
    if (media_shown()) {
        gchar *title = feed_line(&S.media, 1), *artist = feed_line(&S.media, 2);
        gint tw = MAX(text_width(cr, title, 15, PANGO_WEIGHT_SEMIBOLD),
                      text_width(cr, artist, 13, PANGO_WEIGHT_NORMAL));
        S.text_w = CLAMP(tw, 60, 150);
        S.media_w = PAD + ART + 12 + S.text_w + 16 +
                    3 * BTN + 2 * BTN_GAP + PAD;
        g_free(title);
        g_free(artist);
    }
    if (weather_shown()) {
        gchar *temp = feed_line(&S.weather, 0), *sky = feed_line(&S.weather, 1);
        Day days[3];
        gint lw = MAX(text_width(cr, temp, CLOCK_PX, PANGO_WEIGHT_SEMIBOLD),
                      text_width(cr, sky, DATE_PX, PANGO_WEIGHT_MEDIUM));
        gint n = weather_days(days);
        lw = MIN(lw, 130);
        S.weather_w = 2 * WPAD + lw +
                      (n ? DIVIDER_W + n * DAY_W + (n - 1) * 4 : 0);
        days_free(days, n);
        g_free(temp);
        g_free(sky);
    }
    if (S.usage.out) {
        Gauge g[GAUGES];
        gint64 told;
        const gint n = gauges(g, &told);
        gint i;

        /* as wide as it gets, for the island not to move by the minute */
        gchar *days = g_strdup_printf(_("%d d %d h"), 8, 88);
        gchar *hours = g_strdup_printf(_("%d h %d min"), 8, 88);

        S.gauge_w = MAX(text_width(cr, days, DATE_PX, PANGO_WEIGHT_MEDIUM),
                        text_width(cr, hours, DATE_PX, PANGO_WEIGHT_MEDIUM));
        for (i = 0; i < n; ++i)
            S.gauge_w = MAX(S.gauge_w, text_width(cr, "100%", 15,
                                                  PANGO_WEIGHT_SEMIBOLD) + 6 +
                            text_width(cr, g[i].label, DATE_PX,
                                       PANGO_WEIGHT_MEDIUM));
        if (n)
            S.usage_w = 2 * WPAD + n * (RING + RING_GAP + S.gauge_w) +
                (n - 1) * GAUGE_GAP;
        g_free(days);
        g_free(hours);
        gauges_free(g, n);
    }
    if (config_shelf_kitty) {
        /* her sprite has one size for every face, so the island never jumps */
        S.kitty_w = 2 * WPAD + KITTY_COLS * KITTY_PX;
    }
    cairo_destroy(cr);
    cairo_surface_destroy(sc);
}

/* The first battery the kernel lists, or -1 */
static void battery_poll(void)
{
    GDir *dir;
    const gchar *name, *root;

    S.batt_pct = -1;
    S.batt_charging = FALSE;
    if (!config_shelf_battery) return;
    root = config_shelf_battery_dir && *config_shelf_battery_dir ?
           config_shelf_battery_dir : "/sys/class/power_supply";
    dir = g_dir_open(root, 0, NULL);
    while (dir && (name = g_dir_read_name(dir))) {
        gchar *base = g_build_filename(root, name, NULL);
        gchar *f, *type = NULL, *cap = NULL, *st = NULL;

        f = g_build_filename(base, "type", NULL);
        g_file_get_contents(f, &type, NULL, NULL);
        g_free(f);
        f = g_build_filename(base, "capacity", NULL);
        g_file_get_contents(f, &cap, NULL, NULL);
        g_free(f);
        f = g_build_filename(base, "status", NULL);
        g_file_get_contents(f, &st, NULL, NULL);
        g_free(f);
        if (type && cap && g_ascii_isdigit(*cap) &&
            g_str_has_prefix(type, "Battery")) {
            S.batt_pct = CLAMP((gint)g_ascii_strtoll(cap, NULL, 10), 0, 100);
            S.batt_charging = st && g_str_has_prefix(st, "Charging");
        }
        g_free(base); g_free(type); g_free(cap); g_free(st);
        if (S.batt_pct >= 0) break;
    }
    if (dir) g_dir_close(dir);
}

static const gchar *lan_root(void)
{
    return config_shelf_lan_dir && *config_shelf_lan_dir ?
           config_shelf_lan_dir : "/sys/class/net";
}

/* What the kernel says in one of an interface's files, or NULL */
static gchar *lan_read(const gchar *name, const gchar *file)
{
    gchar *p = g_build_filename(lan_root(), name, file, NULL), *s = NULL;

    g_file_get_contents(p, &s, NULL, NULL);
    g_free(p);
    return s ? g_strstrip(s) : NULL;
}

static guint64 lan_count(const gchar *name, const gchar *file)
{
    gchar *s = lan_read(name, file);
    guint64 n = s ? g_ascii_strtoull(s, NULL, 10) : 0;

    g_free(s);
    return n;
}

static gboolean lan_has(const gchar *name, const gchar *file)
{
    gchar *p = g_build_filename(lan_root(), name, file, NULL);
    gboolean r = g_file_test(p, G_FILE_TEST_EXISTS);

    g_free(p);
    return r;
}

/* A network card (not a bridge, a tunnel or the loopback), wired, with its
   cable connected */
static gboolean lan_connected(const gchar *name)
{
    gchar *type = lan_read(name, "type"), *st = lan_read(name, "operstate");
    gboolean r = type && st && !strcmp(type, "1") && !strcmp(st, "up") &&
        lan_has(name, "device") && !lan_has(name, "wireless");

    g_free(type); g_free(st);
    return r;
}

static gchar *lan_rate(gdouble bytes)
{
    if (bytes >= 999.5e6) return g_strdup_printf("%.1f GB/s", bytes / 1e9);
    if (bytes >= 99.95e6) return g_strdup_printf("%.0f MB/s", bytes / 1e6);
    if (bytes >= 999.5e3) return g_strdup_printf("%.1f MB/s", bytes / 1e6);
    return g_strdup_printf("%.0f kB/s", bytes / 1e3);
}

/* The wired interface and how fast it goes. tick() asks often; the kernel is
   only read every LAN_SECS. */
static void lan_poll(void)
{
    gint64 now = g_get_monotonic_time();
    gdouble secs = (now - S.lan_at) / (gdouble)G_USEC_PER_SEC;
    const gchar *name;
    gchar *found = NULL;
    guint64 rx, tx;
    GDir *dir;

    if (!config_shelf_lan) return;
    /* the kernel tells when a cable goes (links_changed()); until then, only
       so often */
    if (S.lan_at && secs < LAN_SECS && !(S.lan && !lan_connected(S.lan)))
        return;

    /* stay with the one shown while it is connected */
    if (S.lan && lan_connected(S.lan))
        found = g_strdup(S.lan);
    else if ((dir = g_dir_open(lan_root(), 0, NULL))) {
        while (!found && (name = g_dir_read_name(dir)))
            if (lan_connected(name)) found = g_strdup(name);
        g_dir_close(dir);
    }

    rx = found ? lan_count(found, "statistics/rx_bytes") : 0;
    tx = found ? lan_count(found, "statistics/tx_bytes") : 0;
    g_free(S.lan_down); g_free(S.lan_up);
    S.lan_down = S.lan_up = NULL;
    if (found) {
        /* the counters start again when the card does */
        gboolean same = S.lan && !strcmp(S.lan, found) &&
            rx >= S.lan_rx && tx >= S.lan_tx;
        S.lan_down = lan_rate(same ? (rx - S.lan_rx) / secs : 0);
        S.lan_up = lan_rate(same ? (tx - S.lan_tx) / secs : 0);
    }
    g_free(S.lan);
    S.lan = found;
    S.lan_rx = rx;
    S.lan_tx = tx;
    S.lan_at = now;
}

/* What a strftime format says now; the usual when there is none */
static void time_text(gchar *buf, gsize n, const gchar *format,
                      const gchar *usual, const struct tm *tm)
{
    if (!format || !*format || !strftime(buf, n, format, tm) ||
        !g_utf8_validate(buf, -1, NULL))
        strftime(buf, n, usual, tm);
}

static void clock_text(gchar *buf, gsize n, const struct tm *tm)
{
    time_text(buf, n, config_shelf_clock, "%H:%M", tm);
}

static void date_text(gchar *buf, gsize n, const struct tm *tm)
{
    time_text(buf, n, config_shelf_date, "%a %-d %b", tm);
}

static gint clock_width(void)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t *cr = cairo_create(s);
    time_t now = time(NULL);
    gchar buf[64];
    struct tm tm;
    PangoLayout *l;
    gdouble w;
    gint dw;

    localtime_r(&now, &tm);
    clock_text(buf, sizeof buf, &tm);
    w = steady_text(cr, buf, CLOCK_PX, PANGO_WEIGHT_SEMIBOLD, 0, 0, FALSE);
    date_text(buf, sizeof buf, &tm);
    l = text(cr, buf, DATE_PX, PANGO_WEIGHT_MEDIUM);
    pango_layout_get_pixel_size(l, &dw, NULL);
    g_object_unref(l);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    /* some air at the sides of a text wider than the usual ones */
    return MAX(CLOCK_W, (gint)ceil(MAX(w, dw)) + 10);
}

static gint tray_w(void)
{
    return S.tray_n * TRAY_W;
}

static gint lan_w(void)
{
    return S.lan ? LAN_W : 0;
}

/* Whether the machine has a wireless card, NetworkManager's or not */
static gboolean have_wifi(void)
{
    GDir *dir = g_dir_open(lan_root(), 0, NULL);
    const gchar *name;
    gboolean found = FALSE;

    if (!dir) return FALSE;
    while (!found && (name = g_dir_read_name(dir)))
        found = lan_has(name, "wireless");
    g_dir_close(dir);
    return found;
}

/* The networks are NetworkManager's, and not what a command of rc.xml says */
static gboolean own_network(void)
{
    return config_shelf_network && config_shelf_network->fallback;
}

/* A network list from rc.xml always shows; without one it needs a card */
static void net_poll(void)
{
    S.show_net = config_shelf_network &&
        (!own_network() || network_present() || have_wifi());
}

/* A column of the status island: the glyph, and under it a value when the
   config can tell one. Wider when there are values to show. */
static gint col_w(void)
{
    return config_shelf_battery ||
           S.show_net ||
           (config_shelf_volume && config_shelf_volume->level) ?
           34 : GLYPH + GLYPH_GAP;
}

static gint battery_w(void)
{
    return S.batt_pct >= 0 ? col_w() : 0;
}

/* The active network's signal: from the "in-use:signal:name" lines when a
   command tells them */
static gchar *net_text(void)
{
    gchar **lines, *res = NULL;
    gint i;

    if (own_network()) {
        const ObNetwork *n = network_connected();
        return n ? g_strdup_printf("%u%%", n->strength) : NULL;
    }
    if (!S.net.out) return NULL;
    lines = g_strsplit(S.net.out, "\n", -1);
    for (i = 0; lines[i] && !res; ++i) {
        gchar *c = lines[i], *e;
        if (*c != '*' || !(c = strchr(c, ':'))) continue;
        for (e = ++c; g_ascii_isdigit(*e); ++e);
        if (e > c && *e == ':') res = g_strdup_printf("%.*s%%", (gint)(e - c), c);
    }
    g_strfreev(lines);
    return res;
}

/* The volume as the command prints it: a number gets a percent sign */
static gchar *vol_text(void)
{
    gchar *t, *e;

    if (!S.vol.out || !*S.vol.out) return NULL;
    t = g_strdup(S.vol.out);
    t[strcspn(t, "\n \t")] = 0;
    for (e = t; g_ascii_isdigit(*e); ++e);
    if (e > t && !*e) {
        gchar *p = g_strdup_printf("%s%%", t);
        g_free(t);
        return p;
    }
    if (strlen(t) > 5) t[5] = 0;
    return t;
}

/* The sound server's devices are what the volume is about: nothing in rc.xml
   says otherwise, and the server answers */
static gboolean own_volume(void)
{
    return config_shelf_volume && config_shelf_volume->fallback &&
        audio_ready();
}

static void volume_clear(Volume *v)
{
    g_free(v->text);
    g_free(v->device);
    memset(v, 0, sizeof *v);
    v->level = -1;
}

static Volume volume_now(void)
{
    Volume v = { -1, FALSE, NULL, NULL };

    if (own_volume()) {
        const ObAudioDevice *d = audio_default(OB_AUDIO_OUTPUT);
        if (!d) return v;
        v.level = d->volume;
        v.muted = d->muted;
        v.text = g_strdup_printf("%d%%", v.level);
        v.device = g_strdup(d->name);
    } else if ((v.text = vol_text())) {
        if (g_ascii_isdigit(*v.text)) v.level = atoi(v.text);
        v.muted = !strcmp(v.text, "muted");
    }
    return v;
}

/* Take what is to be painted now, and zoom when it is another level of the
   same device */
static void volume_follow(void)
{
    Volume v = volume_now(), *old = &S.volume;
    gint dir = 0;

    if (!g_strcmp0(v.device, old->device)) {
        if (v.muted != old->muted)
            dir = v.muted ? -1 : 1;
        else if (v.level >= 0 && old->level >= 0)
            dir = (v.level > old->level) - (v.level < old->level);
        /* the first one read is no change */
        if (!old->text) dir = 0;
    }
    if (dir) {
        S.zoom = g_get_monotonic_time();
        S.zoom_dir = dir;
    }
    volume_clear(old);
    *old = v;
}

/* ---- what wants attention ------------------------------------------------- */

/* The letters and digits of a name, in lower case: "Google Chrome",
   "google-chrome" and "Google-chrome" are one application */
static gchar *app_key(const gchar *s)
{
    GString *k = g_string_new(NULL);

    for (; s && *s; ++s)
        if (g_ascii_isalnum(*s)) g_string_append_c(k, g_ascii_tolower(*s));
    return g_string_free(k, FALSE);
}

/* key and the name mean the same application; one may have a domain before it,
   as in org.telegram.desktop */
static gboolean key_is(const gchar *key, const gchar *name)
{
    gchar *other = app_key(name);
    const gsize a = strlen(key), b = strlen(other);
    gboolean r = a && b &&
        (!strcmp(key, other) ||
         (b >= 5 && a > b && g_str_has_suffix(key, other)) ||
         (a >= 5 && b > a && g_str_has_suffix(other, key)));

    g_free(other);
    return r;
}

static gboolean alert_names(const Alert *a, const gchar *name)
{
    return name && *name && (key_is(a->entry, name) || key_is(a->app, name));
}

static gboolean alert_of_client(const Alert *a, const ObClient *c)
{
    const Guest *g;

    if (a->client) return a->client == c;
    if ((g = guest_of(c)))
        return alert_names(a, c->name) || alert_names(a, g->name);
    return alert_names(a, c->class) || alert_names(a, c->name);
}

static gboolean alert_of_pin(const Alert *a, const ObShelfPin *p)
{
    gchar *class;
    gboolean r;

    if (a->client) return pin_matches(p, a->client);
    class = pin_class(p);
    r = alert_names(a, class) || alert_names(a, p->name);
    g_free(class);
    return r;
}

static gint64 client_alert(const ObClient *c)
{
    gint64 since = 0;
    GSList *it;

    for (it = S.alerts; it; it = g_slist_next(it))
        if (alert_of_client(it->data, c))
            since = MAX(since, ((Alert*)it->data)->since);
    return since;
}

static gint64 pin_alert(const ObShelfPin *p)
{
    gint64 since = 0;
    GSList *it;

    for (it = S.alerts; it; it = g_slist_next(it))
        if (alert_of_pin(it->data, p))
            since = MAX(since, ((Alert*)it->data)->since);
    return since;
}

static void alert_free(Alert *a)
{
    g_free(a->app);
    g_free(a->entry);
    g_slice_free(Alert, a);
}

/* The application of a notification is the one in use */
static gboolean note_in_use(const Alert *a)
{
    GSList *it;

    if (!focus_client) return FALSE;
    if (alert_of_client(a, focus_client)) return TRUE;
    for (it = config_shelf_pins; it; it = g_slist_next(it))
        if (pin_matches(it->data, focus_client) && alert_of_pin(a, it->data))
            return TRUE;
    return FALSE;
}

/* Forget what was seen to, and find the windows that ask for it now */
static void alerts_sync(void)
{
    GSList *it, *next;
    GList *l;

    for (it = S.alerts; it; it = next) {
        Alert *a = it->data;
        next = g_slist_next(it);
        if (a->client ? !g_list_find(client_list, a->client) ||
                        !a->client->demands_attention : note_in_use(a))
        {
            S.alerts = g_slist_delete_link(S.alerts, it);
            alert_free(a);
        }
    }
    if (!config_shelf_attention) return;
    for (l = client_list; l; l = g_list_next(l)) {
        ObClient *c = l->data;
        Alert *a;
        if (!c->demands_attention || c->skip_taskbar) continue;
        for (it = S.alerts; it; it = g_slist_next(it))
            if (((Alert*)it->data)->client == c) break;
        if (it) continue;
        a = g_slice_new0(Alert);
        a->client = c;
        a->since = g_get_monotonic_time();
        S.alerts = g_slist_prepend(S.alerts, a);
    }
}

/* The end of the hop that it is in at that time */
static gint64 hop_end(const Start *s, gint64 at)
{
    return s->since + (MAX(0, at - s->since) / HOP_US + 1) * HOP_US;
}

/* It hops no more after this one */
static void start_land(Start *s)
{
    s->until = MIN(s->until, hop_end(s, g_get_monotonic_time()));
    s->landed = TRUE;
}

static void start_free(gpointer data)
{
    Start *s = data;

    app_free(s->app);
    if (s->icon) RrImageUnref(s->icon);
    g_free(s->id);
    g_slice_free(Start, s);
}

static gboolean start_known(const Start *s)
{
    return s->pin || s->app;
}

static void start_drop(Start *s)
{
    S.starts = g_slist_remove(S.starts, s);
    if (start_known(s)) S.tiles_old = TRUE;
    start_free(s);
}

/* The window came after the application was started */
static gboolean start_new_window(const Start *s, const ObClient *c)
{
    return c->managed_at >= s->from;
}

/* It is a window of that application, a new one or not */
static gboolean start_matches(const Start *s, const ObClient *c)
{
    if (s->pid && (GPid)c->pid == s->pid) return TRUE;
    if (s->id && c->startup_id && !strcmp(s->id, c->startup_id)) return TRUE;
    if (s->pin && pin_matches(s->pin, c)) return TRUE;
    if (!s->app) return FALSE;
    /* it shows in whichever terminal there is */
    if (s->app->terminal && start_new_window(s, c)) return TRUE;
    return app_has_window(s->app, guest_of(c) ? NULL : c->class, c->name);
}

/* Those with a new window by now hop no more, nor those that won't have one */
static void starts_sync(void)
{
    const gint64 now = g_get_monotonic_time();
    GSList *it, *next;
    GList *l;

    for (it = S.starts; it; it = next) {
        Start *s = it->data;
        gboolean other = FALSE;

        next = g_slist_next(it);
        if (now >= s->until) {
            start_drop(s);
            continue;
        }
        if (!start_known(s) || s->landed) continue;
        for (l = client_list; l && !s->landed; l = g_list_next(l)) {
            const ObClient *c = l->data;
            if (!start_matches(s, c)) continue;
            /* or it only told the one that runs to show what it has */
            if (start_new_window(s, c) ||
                (s->ended && c == focus_client && c != s->focus))
                start_land(s);
            other = TRUE;
        }
        if (s->pid && !s->child && kill(s->pid, 0) && errno == ESRCH) {
            s->pid = 0;
            s->ended = now;
        }
        /* a pin's command may leave the application running, and then nobody
           can tell */
        if (s->ended && !s->landed && (other || !s->pin || !s->child))
            s->until = MIN(s->until, hop_end(s, s->ended + ENDED_US));
    }
}

static gint marked_label_w(void)
{
    return config_shelf_marked_label && *config_shelf_marked_label ?
        MARKED_W : 0;
}

/* The window has a tile when no pin claims it */
static gboolean has_tile(ObClient *c, gint64 alert)
{
    return !c->skip_taskbar && (c->mark || listed(c) || alert);
}

/* Which tile each application that starts and has no pin hops on: that of the
   window it was started from, or the first of its own */
static void starts_place(void)
{
    GSList *it;
    GList *l;

    for (it = S.starts; it; it = g_slist_next(it)) {
        Start *s = it->data;

        s->tile = NULL;
        if (s->pin || !s->app) continue;
        if (s->beside && has_tile(s->beside, client_alert(s->beside)))
            s->tile = s->beside;
        for (l = client_list; l && !s->tile; l = g_list_next(l))
            if (start_matches(s, l->data) &&
                has_tile(l->data, client_alert(l->data)))
                s->tile = l->data;
    }
}

/* The tile hops for what starts on it */
static void tile_starts(Tile *t)
{
    GSList *it;

    for (it = S.starts; it; it = g_slist_next(it)) {
        const Start *s = it->data;
        if (s->pin ? s->pin == t->pin : s->tile && s->tile == t->client) {
            t->start = s->since;
            t->rest = s->until;
        }
    }
}

/* The tile of one that starts and has no other to hop on */
static gboolean tile_of_start(Start *s, Tile *t)
{
    if (s->pin || !s->app || s->tile) return FALSE;
    if (!s->icon && s->app->icon) {
        s->icon = RrImageNewFromName(ob_rr_icons, s->app->icon);
        g_free(s->app->icon);   /* once, also when it can't be read */
        s->app->icon = NULL;
    }
    memset(t, 0, sizeof *t);
    t->pin_icon = s->icon;
    t->start = s->since;
    t->rest = s->until;
    t->label = s->app->name ? s->app->name : s->app->id;
    return TRUE;
}

static void layout(void)
{
    const Rect *mon = screen_physical_area_monitor(screen_monitor_primary(FALSE));
    GList *it;
    GSList *is;
    gint n = 0, dock_n, row_w, row_x, bottom, x;

    alerts_sync();
    starts_sync();
    starts_place();
    if (S.tiles) g_array_set_size(S.tiles, 0);
    else S.tiles = g_array_new(FALSE, TRUE, sizeof(Tile));
    S.tiles_old = FALSE;

    /* the pins, each with its most recently focused window if it has one */
    for (is = config_shelf_pins; is; is = g_slist_next(is)) {
        Tile t = { is->data, g_hash_table_lookup(S.pin_icons, is->data),
                   NULL, 0, pin_alert(is->data), 0, 0, NULL };

        /* or the one that wants attention, wherever it is */
        for (it = t.alert ? client_list : NULL; it; it = g_list_next(it)) {
            ObClient *c = it->data;
            if (c->demands_attention && !c->skip_taskbar &&
                pin_matches(t.pin, c))
            {
                t.client = c;
                break;
            }
        }
        for (it = t.client ? NULL : focus_order; it; it = g_list_next(it))
            if (listed(it->data) && pin_matches(t.pin, it->data)) {
                t.client = it->data;
                break;
            }
        for (it = t.client || !t.alert ? NULL : client_list; it;
             it = g_list_next(it))
            if (!((ObClient*)it->data)->skip_taskbar &&
                pin_matches(t.pin, it->data))
            {
                t.client = it->data;
                break;
            }
        tile_starts(&t);
        g_array_append_val(S.tiles, t);
        ++n;
    }
    /* then the windows no pin claims */
    for (it = client_list; it; it = g_list_next(it)) {
        Tile t = { NULL, NULL, it->data, 0, client_alert(it->data), 0, 0,
                   NULL };
        if (has_tile(t.client, t.alert) && !t.client->mark &&
            !pinned(t.client))
        {
            tile_starts(&t);
            g_array_append_val(S.tiles, t);
            ++n;
        }
    }
    /* then what has no window yet, where its first one will be */
    for (is = S.starts; is; is = g_slist_next(is)) {
        Tile t;
        if (!tile_of_start(is->data, &t)) continue;
        g_array_append_val(S.tiles, t);
        ++n;
    }

    S.dock_w = 2 * PAD + TILE;
    if (n) S.dock_w += DIVIDER_W + n * TILE + (n - 1) * TILE_GAP;

    /* the marked windows, from every desktop: after the dock's tiles */
    dock_n = n;
    for (it = client_list; it; it = g_list_next(it)) {
        Tile t = { NULL, NULL, it->data, 0, client_alert(it->data), 0, 0,
                   NULL };
        if (t.client->mark && !t.client->skip_taskbar) {
            tile_starts(&t);
            g_array_append_val(S.tiles, t);
            ++n;
        }
    }
    S.marked_w = n == dock_n ? 0 : 2 * PAD + marked_label_w() +
        (n - dock_n) * (TILE + TILE_GAP) - TILE_GAP;
    layout_islands();
    battery_poll();
    net_poll();
    lan_poll();
    S.show_bt = config_shelf_bluetooth && bluetooth_present();
    S.tray_n = config_shelf_tray ? tray_count() : 0;
    S.clock_w = clock_width();
    S.status_w = 2 * PAD + S.clock_w + DIVIDER_W + tray_w() + battery_w() +
        lan_w() +
        (2 + !!S.show_net + !!S.show_bt) * col_w();
    row_w = S.dock_w + ISLAND_GAP + S.status_w;
    if (S.marked_w) row_w += ISLAND_GAP + S.marked_w;
    if (S.media_w) row_w += ISLAND_GAP + S.media_w;
    if (S.weather_w) row_w += ISLAND_GAP + S.weather_w;
    if (S.usage_w) row_w += ISLAND_GAP + S.usage_w;
    if (S.kitty_w) row_w += ISLAND_GAP + S.kitty_w;
    row_x = mon->x + (mon->width - row_w) / 2;
    bottom = mon->y + mon->height;

    S.ww = row_w + 2 * SIDE;
    S.wx = row_x - SIDE;
    S.island_y = LIP;
    S.wh = LIP + ISLAND_H + EDGE_INSET;
    S.wy = bottom - S.wh;
    S.dock_x = SIDE;
    x = SIDE + S.dock_w + ISLAND_GAP;
    S.marked_x = x;
    if (S.marked_w) x += S.marked_w + ISLAND_GAP;
    S.media_x = x;
    if (S.media_w) x += S.media_w + ISLAND_GAP;
    S.weather_x = x;
    if (S.weather_w) x += S.weather_w + ISLAND_GAP;
    S.usage_x = x;
    if (S.usage_w) x += S.usage_w + ISLAND_GAP;
    S.kitty_x = x;
    if (S.kitty_w) x += S.kitty_w + ISLAND_GAP;
    S.status_x = x;

    x = S.dock_x + PAD + TILE + DIVIDER_W;
    for (n = 0; n < (gint)S.tiles->len; ++n) {
        if (n == dock_n) x = S.marked_x + PAD + marked_label_w();
        g_array_index(S.tiles, Tile, n).x = x;
        x += TILE + TILE_GAP;
    }

    STRUT_PARTIAL_SET(shelf_strut, 0, 0, 0,
                      EDGE_INSET + ISLAND_H + SHELF_GAP,
                      0, 0, 0, 0, 0, 0,
                      mon->x, mon->x + mon->width - 1);
}

/* ---- painting ------------------------------------------------------------- */

/* Glyphs of the media buttons: filled, centred on (cx, cy), 12 px high. */
static void glyph_prev(cairo_t *cr, gdouble cx, gdouble cy, Rgb ink)
{
    const Back b = back_begin(cr, cx - 7, cy - 7, 14, 14, ink);

    set_rgb(cr, ink, 1);
    cairo_rectangle(cr, cx - 6, cy - 6, 2, 12);
    cairo_fill(cr);
    cairo_move_to(cr, cx + 6, cy - 6);
    cairo_line_to(cr, cx + 6, cy + 6);
    cairo_line_to(cr, cx - 3, cy);
    cairo_close_path(cr);
    cairo_fill(cr);
    back(cr, b);
}

static void glyph_next(cairo_t *cr, gdouble cx, gdouble cy, Rgb ink)
{
    const Back b = back_begin(cr, cx - 7, cy - 7, 14, 14, ink);

    set_rgb(cr, ink, 1);
    cairo_rectangle(cr, cx + 4, cy - 6, 2, 12);
    cairo_fill(cr);
    cairo_move_to(cr, cx - 6, cy - 6);
    cairo_line_to(cr, cx - 6, cy + 6);
    cairo_line_to(cr, cx + 3, cy);
    cairo_close_path(cr);
    cairo_fill(cr);
    back(cr, b);
}

static void glyph_pause(cairo_t *cr, gdouble cx, gdouble cy, Rgb ink)
{
    const Back b = back_begin(cr, cx - 7, cy - 7, 14, 14, ink);

    set_rgb(cr, ink, 1);
    rrect(cr, cx - 5, cy - 6, 3.5, 12, 1);
    cairo_fill(cr);
    rrect(cr, cx + 1.5, cy - 6, 3.5, 12, 1);
    cairo_fill(cr);
    back(cr, b);
}

static void glyph_play(cairo_t *cr, gdouble cx, gdouble cy, Rgb ink)
{
    const Back b = back_begin(cr, cx - 7, cy - 7, 14, 14, ink);

    set_rgb(cr, ink, 1);
    cairo_move_to(cr, cx - 4, cy - 7);
    cairo_line_to(cr, cx - 4, cy + 7);
    cairo_line_to(cr, cx + 7, cy);
    cairo_close_path(cr);
    cairo_fill(cr);
    back(cr, b);
}

static void cloud_shape(cairo_t *cr, gdouble cx, gdouble cy, gdouble k)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, cx - 5 * k, cy + 1 * k, 4 * k, 0, 2 * G_PI);
    cairo_new_sub_path(cr);
    cairo_arc(cr, cx - 0.5 * k, cy - 2 * k, 5 * k, 0, 2 * G_PI);
    cairo_new_sub_path(cr);
    cairo_arc(cr, cx + 5 * k, cy + 1 * k, 4 * k, 0, 2 * G_PI);
    cairo_rectangle(cr, cx - 5 * k, cy + 1 * k, 10 * k, 4 * k);
}

/* A weather glyph in a 20 px box centred on (cx, cy). */
static void glyph_weather(cairo_t *cr, const gchar *kind, gdouble cx,
                          gdouble cy, Rgb ink)
{
    gboolean sun = !strcmp(kind, "sun") || !strcmp(kind, "cloud-sun");
    gboolean cloud = !strcmp(kind, "cloud") || !strcmp(kind, "cloud-sun") ||
                     !strcmp(kind, "rain") || !strcmp(kind, "snow") ||
                     !strcmp(kind, "storm");
    gint i;
    const Back b = back_begin(cr, cx - 12, cy - 12, 24, 24, ink);

    cairo_save(cr);
    set_rgb(cr, ink, 1);
    if (sun) {
        gdouble sx = cloud ? cx + 2 : cx, sy = cloud ? cy - 2 : cy;
        gdouble r = cloud ? 3.2 : 4.2;
        cairo_arc(cr, sx, sy, r, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_set_line_width(cr, 1.5);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        for (i = 0; i < 8; ++i) {
            gdouble a = i * G_PI / 4;
            if (cloud && (i == 2 || i == 3 || i == 4 || i == 5)) continue;
            cairo_move_to(cr, sx + cos(a) * (r + 2), sy + sin(a) * (r + 2));
            cairo_line_to(cr, sx + cos(a) * (r + 4), sy + sin(a) * (r + 4));
        }
        cairo_stroke(cr);
    }
    if (cloud) {
        gdouble k = !strcmp(kind, "cloud-sun") ? 0.62 : 0.8;
        gdouble ox = !strcmp(kind, "cloud-sun") ? -4 : 0;
        gdouble oy = !strcmp(kind, "cloud-sun") ? 5 : 0;
        if (!strcmp(kind, "rain") || !strcmp(kind, "snow") ||
            !strcmp(kind, "storm")) oy = -3;
        cloud_shape(cr, cx + ox, cy + oy, k);
        cairo_fill(cr);
        if (!strcmp(kind, "rain")) {
            cairo_set_line_width(cr, 1.6);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            for (i = 0; i < 3; ++i) {
                cairo_move_to(cr, cx - 4 + i * 4 + 1, cy + 3);
                cairo_line_to(cr, cx - 4 + i * 4 - 1, cy + 7);
            }
            cairo_stroke(cr);
        } else if (!strcmp(kind, "snow")) {
            for (i = 0; i < 3; ++i) {
                cairo_arc(cr, cx - 4 + i * 4, cy + 5 + (i % 2), 1.2, 0,
                          2 * G_PI);
                cairo_fill(cr);
            }
        } else if (!strcmp(kind, "storm")) {
            cairo_move_to(cr, cx + 1, cy + 2);
            cairo_line_to(cr, cx - 3, cy + 6);
            cairo_line_to(cr, cx, cy + 6);
            cairo_line_to(cr, cx - 2, cy + 9);
            cairo_line_to(cr, cx + 3, cy + 5);
            cairo_line_to(cr, cx, cy + 5);
            cairo_close_path(cr);
            cairo_fill(cr);
        }
    } else if (!strcmp(kind, "fog")) {
        cairo_set_line_width(cr, 1.8);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        for (i = 0; i < 3; ++i) {
            cairo_move_to(cr, cx - 7, cy - 4 + i * 4);
            cairo_line_to(cr, cx + 7, cy - 4 + i * 4);
        }
        cairo_stroke(cr);
    }
    cairo_restore(cr);
    back(cr, b);
}

static void paint_media(cairo_t *cr, const Material *m, gint y)
{
    gdouble x = S.media_x + PAD, cy = y + ISLAND_H / 2.0;
    gchar *title = feed_line(&S.media, 1), *artist = feed_line(&S.media, 2);
    PangoLayout *l;
    PangoRectangle ink, lg;
    gint i;
    gboolean playing = media_playing();
    cairo_surface_t *ic = icon_scaled(S.art, ART, ART, TRUE);
    Back b;

    /* the cover, or a note on a tinted square */
    if (ic) b = back_begin(cr, x, y + PAD, ART, ART, m->ink);
    cairo_save(cr);
    rrect(cr, x, y + PAD, ART, ART, 9);
    cairo_clip(cr);
    if (ic) {
        cairo_set_source_surface(cr, ic, x, y + PAD);
        cairo_paint(cr);
    } else {
        set_rgb(cr, m->ink, 0.14);
        cairo_paint(cr);
    }
    cairo_restore(cr);
    if (ic) back(cr, b);

    /* title over artist */
    x += ART + 12;
    l = text(cr, title, 15, PANGO_WEIGHT_SEMIBOLD);
    pango_layout_set_width(l, S.text_w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_get_pixel_extents(l, &ink, &lg);
    set_rgb(cr, m->ink, 1);
    cairo_move_to(cr, x, cy - 1 - lg.height);
    shelf_show_text(cr, l);
    g_object_unref(l);
    l = text(cr, artist, 13, PANGO_WEIGHT_NORMAL);
    pango_layout_set_width(l, S.text_w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    set_rgb(cr, m->ink, 0.62);
    cairo_move_to(cr, x, cy + 1);
    shelf_show_text(cr, l);
    g_object_unref(l);
    g_free(title);
    g_free(artist);

    /* previous, play/pause, next: round buttons */
    x += S.text_w + 16;
    for (i = 0; i < 3; ++i) {
        gdouble bx = x + i * (BTN + BTN_GAP) + BTN / 2.0;
        cairo_arc(cr, bx, cy, BTN / 2.0, 0, 2 * G_PI);
        set_rgb(cr, m->ink, (i == 1 ? 0.18 : 0.09) +
                (S.hover == HIT_PREV - i ? 0.10 : 0));
        cairo_fill(cr);
        if (i == 0) glyph_prev(cr, bx, cy, m->ink);
        else if (i == 1) (playing ? glyph_pause : glyph_play)(cr, bx, cy, m->ink);
        else glyph_next(cr, bx, cy, m->ink);
    }
}

static void paint_weather(cairo_t *cr, const Material *m, gint y)
{
    gdouble x = S.weather_x + WPAD;
    Lines at = island_lines(cr, y);
    gchar *temp = feed_line(&S.weather, 0), *sky = feed_line(&S.weather, 1);
    Day days[3];
    gint i, n = weather_days(days);
    gint lw = S.weather_w - 2 * WPAD -
              (n ? DIVIDER_W + n * DAY_W + (n - 1) * 4 : 0);
    PangoLayout *l;
    PangoRectangle ink, lg;

    l = text(cr, temp, CLOCK_PX, PANGO_WEIGHT_SEMIBOLD);
    pango_layout_get_pixel_extents(l, &ink, &lg);
    set_rgb(cr, m->ink, 1);
    cairo_move_to(cr, x, at.large - lg.height / 2.0);
    shelf_show_text(cr, l);
    g_object_unref(l);
    l = text(cr, sky, DATE_PX, PANGO_WEIGHT_MEDIUM);
    pango_layout_set_width(l, lw * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_get_pixel_extents(l, &ink, &lg);
    set_rgb(cr, m->ink, 0.62);
    cairo_move_to(cr, x, at.small - lg.height / 2.0);
    shelf_show_text(cr, l);
    g_object_unref(l);

    if (n) {
        gdouble dx = x + lw + 12;
        cairo_rectangle(cr, dx, y + (ISLAND_H - DIVIDER_H) / 2.0, 1, DIVIDER_H);
        set_rgb(cr, m->divider, m->divider_a);
        cairo_fill(cr);
        dx += DIVIDER_W - 8;
        for (i = 0; i < n; ++i) {
            gdouble mx = dx + i * (DAY_W + 4) + DAY_W / 2.0;
            gint tw = text_width(cr, days[i].temp, 13, PANGO_WEIGHT_SEMIBOLD);
            gdouble th, to = digits_offset(cr, 13, PANGO_WEIGHT_SEMIBOLD, &th);
            gdouble gx = mx - (DAY_GLYPH + 4 + tw) / 2.0;

            glyph_weather(cr, days[i].glyph, gx + DAY_GLYPH / 2.0, at.digits,
                          m->ink);
            centred_text(cr, days[i].temp, 13, PANGO_WEIGHT_SEMIBOLD,
                         gx + DAY_GLYPH + 4 + tw / 2.0,
                         at.digits - th / 2.0 + to, m->ink, 1);
            centred_text(cr, days[i].day, DATE_PX, PANGO_WEIGHT_MEDIUM, mx,
                         at.small, m->ink, 0.62);
        }
    }
    days_free(days, n);
    g_free(temp);
    g_free(sky);
}

/* The accent, until there is little left */
static Rgb gauge_colour(const Material *m, gdouble used)
{
    static const Rgb orange = { 0.96, 0.58, 0.16 }, red = { 0.93, 0.27, 0.27 };

    return used >= 90 ? red : used >= 75 ? orange : m->accent;
}

/* A ring for each limit, which closes as it is used; beside it how much that
   is, and under it when it starts again. How old that is only its card says:
   on glass what is faded can't be read. */
static void paint_usage(cairo_t *cr, const Material *m, gint y)
{
    const Lines at = island_lines(cr, y);
    const gdouble cy = y + ISLAND_H / 2.0, r = (RING - RING_LINE) / 2.0;
    gdouble x = S.usage_x + WPAD;
    Gauge g[GAUGES];
    gint64 told;
    const gint n = gauges(g, &told);
    gint i;

    cairo_save(cr);
    cairo_set_line_width(cr, RING_LINE);
    for (i = 0; i < n; ++i) {
        const gdouble cx = x + RING / 2.0, tx = x + RING + RING_GAP;
        gchar *used = g_strdup_printf("%.0f%%", g[i].used);
        gint w;
        const Back b = back_begin(cr, x, cy - RING / 2.0, RING, RING, m->ink);

        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
        set_rgb(cr, m->ink, 0.16);
        cairo_stroke(cr);
        if (g[i].used > 0) {
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_arc(cr, cx, cy, r, -G_PI / 2,
                      -G_PI / 2 + 2 * G_PI * g[i].used / 100);
            set_rgb(cr, gauge_colour(m, g[i].used), 1);
            cairo_stroke(cr);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        }
        back(cr, b);
        w = text_width(cr, used, 15, PANGO_WEIGHT_SEMIBOLD);
        centred_text(cr, used, 15, PANGO_WEIGHT_SEMIBOLD, tx + w / 2.0,
                     at.large, m->ink, 1);
        centred_text(cr, g[i].label, DATE_PX, PANGO_WEIGHT_MEDIUM, tx + w + 6 +
                     text_width(cr, g[i].label, DATE_PX,
                                PANGO_WEIGHT_MEDIUM) / 2.0,
                     at.large + 1, m->ink, 0.62);
        centred_text(cr, g[i].left, DATE_PX, PANGO_WEIGHT_MEDIUM, tx +
                     text_width(cr, g[i].left, DATE_PX,
                                PANGO_WEIGHT_MEDIUM) / 2.0,
                     at.small, m->ink, 0.62);
        x += RING + RING_GAP + S.gauge_w + GAUGE_GAP;
        g_free(used);
    }
    cairo_restore(cr);
    gauges_free(g, n);
}

static gboolean kitty_colour(gchar c, gdouble *r, gdouble *g, gdouble *b)
{
    switch (c) {
    case 'k': *r = 0.17; *g = 0.09; *b = 0.03; return TRUE;
    case 'o': *r = 1.0;  *g = 0.604; *b = 0.18; return TRUE;
    case 'd': *r = 0.80; *g = 0.40; *b = 0.08; return TRUE;
    case 'l': *r = 1.0;  *g = 0.85; *b = 0.60; return TRUE;
    case 'p': *r = 1.0;  *g = 0.45; *b = 0.58; return TRUE;
    case 'w': *r = 1.0;  *g = 1.0;  *b = 1.0;  return TRUE;
    case 'y': *r = 1.0;  *g = 0.86; *b = 0.20; return TRUE;
    case 'b': *r = 0.55; *g = 0.80; *b = 1.0;  return TRUE;
    }
    return FALSE;
}

/* Her 8-bit sprite with its top left corner at (x, y): one square per pixel */
static void paint_sprite(cairo_t *cr, const gchar *rows, gdouble x, gdouble y,
                         gdouble alpha)
{
    gint col = 0, row = 0;
    const gchar *p;

    for (p = rows; *p; p++) {
        gdouble r, g, b;
        if (*p == '\n') { row++; col = 0; continue; }
        if (col < KITTY_COLS && row < KITTY_ROWS &&
            kitty_colour(*p, &r, &g, &b)) {
            cairo_set_source_rgba(cr, r, g, b, alpha);
            cairo_rectangle(cr, x + col * KITTY_PX, y + row * KITTY_PX,
                            KITTY_PX, KITTY_PX);
            cairo_fill(cr);
        }
        col++;
    }
}

/* Kitty's island: her face, centred. A bar under it while she works, a dot
   beside it when something went wrong; faded while she is not running. */
static void paint_kitty(cairo_t *cr, const Material *m, gint y)
{
    const gchar *state = shelf_kitty_state();
    gboolean off = !shelf_kitty_present();
    gdouble cx = S.kitty_x + S.kitty_w / 2.0, cy = y + ISLAND_H / 2.0;
    gint tw = KITTY_COLS * KITTY_PX;

    gint th = KITTY_ROWS * KITTY_PX;

    const Back b = back_begin(cr, cx - tw / 2.0, cy - th / 2.0, tw + 14, th + 5,
                              m->ink);

    /* centred in the island; the working bar goes in the room left under her */
    paint_sprite(cr, shelf_kitty_sprite(), floor(cx - tw / 2.0),
                 floor(cy - th / 2.0), off ? 0.45 : 1);
    if (!strcmp(state, "working")) {
        rrect(cr, cx - 9, floor(cy + th / 2.0) + 1, 18, 3, 1.5);
        set_rgb(cr, m->accent, 1);
        cairo_fill(cr);
    } else if (!strcmp(state, "error") || !strcmp(state, "confused")) {
        cairo_arc(cr, cx + tw / 2.0 + 8, cy - 10, 3.5, 0, 2 * G_PI);
        set_rgb(cr, m->accent, 1);
        cairo_fill(cr);
    }
    back(cr, b);
}

static void update_art(void);

/* The islands without what is on them: shadow, material, stroke. Kept until
   one of them changes size, since the clock may repaint every second and the
   shadows are most of the work. */
static cairo_surface_t *islands(const Material *m, gint y)
{
    const gint xs[ISLANDS] = { S.dock_x, S.marked_x, S.media_x,
                               S.weather_x, S.usage_x, S.kitty_x,
                               S.status_x };
    const gint ws[ISLANDS] = { S.dock_w, S.marked_w, S.media_w,
                               S.weather_w, S.usage_w, S.kitty_w,
                               S.status_w };
    const gdouble a = S.argb ? config_shelf_opacity / 100.0 : 1.0;
    cairo_t *cr;
    gint i;

    if (S.islands && !memcmp(xs, S.islands_x, sizeof xs) &&
        !memcmp(ws, S.islands_w, sizeof ws) &&
        cairo_image_surface_get_width(S.islands) == S.ww &&
        cairo_image_surface_get_height(S.islands) == S.wh)
        return S.islands;
    if (S.islands) cairo_surface_destroy(S.islands);
    memcpy(S.islands_x, xs, sizeof xs);
    memcpy(S.islands_w, ws, sizeof ws);
    S.islands = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, S.ww, S.wh);
    cr = cairo_create(S.islands);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    for (i = 0; i < ISLANDS; ++i) {
        if (!ws[i]) continue;
        shadow(cr, xs[i], y, ws[i], ISLAND_H, ISLAND_R, 22, 52, -15, m->shadow,
               m->shadow_mid_a, S.ww, S.wh);
        shadow(cr, xs[i], y, ws[i], ISLAND_H, ISLAND_R, 3, 8, 0, m->shadow,
               m->shadow_near_a, S.ww, S.wh);
    }
    for (i = 0; i < ISLANDS; ++i) {
        if (!ws[i]) continue;
        rrect(cr, xs[i], y, ws[i], ISLAND_H, ISLAND_R);
        if (a < 1) {
            /* the shadow is not seen through it */
            cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
            cairo_fill_preserve(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        }
        if (m->fill.kind == G_SOLID) set_rgb(cr, m->body, a);
        else fill_source(cr, &m->fill, xs[i], y, ws[i], ISLAND_H, a);
        cairo_fill(cr);
        rrect(cr, xs[i] + 0.5, y + 0.5, ws[i] - 1, ISLAND_H - 1,
              ISLAND_R - 0.5);
        cairo_set_line_width(cr, 1);
        set_rgb(cr, m->stroke, m->stroke_a);
        cairo_stroke(cr);
    }
    cairo_destroy(cr);
    return S.islands;
}

/* A tile with what goes on it: the icon and the running mark, 18x3 on the
   island's lower edge; a pin that is not running has none. One that wants
   attention hops for a moment, and its mark, longer and in a colour of its
   own, comes and goes until it is seen to. One that starts only hops. */
static void draw_app(cairo_t *cr, const Tile *t, gdouble tx, gdouble ty,
                     const Material *m)
{
    const gdouble cx = tx + TILE / 2.0, low = ty - PAD + ISLAND_H;
    const gboolean focused = t->client && t->client == focus_client;
    const Rgb call_dark = { 1.0, 0.69, 0.25 }, call_light = { 0.76, 0.3, 0.0 };
    const Rgb call = m->light ? call_light : call_dark;
    gdouble half = 9, glow = 0;

    if (t->start && !t->alert) {
        const gint64 now = g_get_monotonic_time();
        if (now < t->rest) {
            const gdouble p = (gdouble)((now - t->start) % HOP_US) / HOP_US;
            ty -= 9 * 4 * p * (1 - p);
        }
    }
    if (t->alert) {
        const gint64 d = MAX(0, g_get_monotonic_time() - t->alert);
        half = 13;
        if (d < HOPS * HOP_US) {
            const gdouble p = (gdouble)(d % HOP_US) / HOP_US;
            /* each lower than the one before; there are PAD + LIP pixels */
            ty -= (9 - 2.5 * (d / HOP_US)) * 4 * p * (1 - p);
            glow = 1;
        } else {
            glow = 0.5 + 0.5 * cos(2 * G_PI * ((d - HOPS * HOP_US) %
                                               PULSE_US) / PULSE_US);
        }
        rrect(cr, tx, low - PAD - TILE, TILE, TILE, TILE_RADIUS);
        set_rgb(cr, call, 0.06 + 0.16 * glow);
        cairo_fill(cr);
    }
    draw_tile(cr, t, tx, ty, m);
    if (t->client && t->client->mark) {
        const guint32 c = t->client->mark;
        const Rgb ring = { ((c >> 16) & 0xff) / 255.0,
                           ((c >> 8) & 0xff) / 255.0, (c & 0xff) / 255.0 };
        rrect(cr, tx + 1, ty + 1, TILE - 2, TILE - 2, TILE_RADIUS);
        set_rgb(cr, ring, 1.0);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }
    if (!t->client && !t->alert) return;

    cairo_new_path(cr);
    cairo_move_to(cr, cx - half, low);
    cairo_line_to(cr, cx - half, low - 1);
    cairo_arc(cr, cx - half + 2, low - 1, 2, G_PI, 1.5 * G_PI);
    cairo_line_to(cr, cx + half - 2, low - 3);
    cairo_arc(cr, cx + half - 2, low - 1, 2, 1.5 * G_PI, 2 * G_PI);
    cairo_line_to(cr, cx + half, low);
    cairo_close_path(cr);
    if (t->alert)
        set_rgb(cr, call, 0.45 + 0.55 * glow);
    else if (!focused)
        set_rgb(cr, m->ink, 0.45);
    else if (m->accent_fill.kind != G_SOLID)
        fill_source(cr, &m->accent_fill, cx - half, low - 3, 2 * half, 3, 1.0);
    else
        set_rgb(cr, m->accent, 1.0);
    cairo_fill(cr);
}

/* The volume's column, with its middle at x */
static void draw_volume(cairo_t *cr, const Volume *v, gdouble x,
                        const Material *m)
{
    const gint y = S.island_y;

    glyph_volume(cr, x - GLYPH / 2.0,
                 v->text ? y + 13 : y + (ISLAND_H - GLYPH) / 2.0, m->ink,
                 v->level, v->muted);
    if (v->text)
        centred_text(cr, v->text, 10, PANGO_WEIGHT_MEDIUM, x, y + 38, m->ink,
                     v->muted ? 0.4 : 0.7);
}

/* The volume, and after it goes up or down a copy of it that grows or shrinks
   as it fades. FALSE when nothing of it moves. */
static gboolean draw_volume_frame(cairo_t *cr, gint64 now)
{
    const gdouble cy = S.island_y + ISLAND_H / 2.0;
    gdouble scale, alpha;

    draw_volume(cr, &S.volume, S.volume_x, S.m);
    if (!S.zoom ||
        !volume_zoom(now - S.zoom, S.zoom_dir, &scale, &alpha))
    {
        S.zoom = 0;
        return FALSE;
    }
    cairo_push_group(cr);
    cairo_translate(cr, S.volume_x, cy);
    cairo_scale(cr, scale, scale);
    cairo_translate(cr, -S.volume_x, -cy);
    draw_volume(cr, &S.volume, S.volume_x, S.m);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
    return TRUE;
}

/* A device came or went since the last time */
static void bt_follow(void)
{
    const guint n = bluetooth_connected();

    if (S.show_bt && S.bt_known && n != S.bt_n) {
        S.bt_zoom = g_get_monotonic_time();
        S.bt_dir = n > S.bt_n ? 1 : -1;
    }
    S.bt_n = n;
    S.bt_known = S.show_bt;
}

/* The network is another one since the last time */
static void net_follow(void)
{
    const ObNetwork *n = own_network() ? network_connected() : NULL;
    const gchar *key = n ? n->key : NULL;

    if (S.show_net && S.net_known && g_strcmp0(key, S.net_key)) {
        S.net_zoom = g_get_monotonic_time();
        S.net_dir = key ? 1 : -1;
    }
    if (g_strcmp0(key, S.net_key)) {
        g_free(S.net_key);
        S.net_key = g_strdup(key);
    }
    /* what there was before this started is no news */
    S.net_known = S.show_net && own_network() && network_present();
}

static void draw_net(cairo_t *cr)
{
    const ObNetwork *n = own_network() ? network_connected() : NULL;
    gchar *t = net_text();

    glyph_wifi(cr, S.net_x - GLYPH / 2.0,
               t ? S.island_y + 13 : S.island_y + (ISLAND_H - GLYPH) / 2.0,
               S.m->ink, !own_network() || !network_present() ? 3 :
               !network_powered() ? -1 : n ? net_waves(n->strength) : 0);
    if (t)
        centred_text(cr, t, 10, PANGO_WEIGHT_MEDIUM, S.net_x, S.island_y + 38,
                     S.m->ink, 0.7);
    g_free(t);
}

/* The Wi-Fi, and a copy that grows or shrinks when it connects or
   disconnects. FALSE when nothing of it moves. */
static gboolean draw_net_frame(cairo_t *cr, gint64 now)
{
    const gdouble cy = S.island_y + ISLAND_H / 2.0;
    gdouble scale, alpha;

    if (!S.show_net) return FALSE;
    draw_net(cr);
    if (!S.net_zoom ||
        !volume_zoom(now - S.net_zoom, S.net_dir, &scale, &alpha))
    {
        S.net_zoom = 0;
        return FALSE;
    }
    cairo_push_group(cr);
    cairo_translate(cr, S.net_x, cy);
    cairo_scale(cr, scale, scale);
    cairo_translate(cr, -S.net_x, -cy);
    draw_net(cr);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
    return TRUE;
}

static gboolean bt_waits(void);

static void draw_bt(cairo_t *cr)
{
    glyph_bluetooth(cr, S.bt_x - GLYPH / 2.0,
                    S.island_y + (ISLAND_H - GLYPH) / 2.0, S.m->ink,
                    S.m->accent, bluetooth_powered() ? 1 + !!S.bt_n : 0);
}

/* The same for Bluetooth, which also beats while a device waits for an answer.
   When to draw it again, in ms, or 0. */
static guint draw_bt_frame(cairo_t *cr, gint64 now)
{
    const gdouble cy = S.island_y + ISLAND_H / 2.0;
    const gboolean waits = bt_waits();
    gdouble scale, alpha;

    if (!S.show_bt) return 0;
    draw_bt(cr);
    if (waits && now - S.bt_zoom >= BEAT_US) {
        S.bt_zoom = now;
        S.bt_dir = 1;
    }
    if (!S.bt_zoom || !volume_zoom(now - S.bt_zoom, S.bt_dir, &scale, &alpha))
    {
        if (!waits) S.bt_zoom = 0;
        return waits ? PULSE_MS : 0;
    }
    cairo_push_group(cr);
    cairo_translate(cr, S.bt_x, cy);
    cairo_scale(cr, scale, scale);
    cairo_translate(cr, -S.bt_x, -cy);
    draw_bt(cr);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
    return ZOOM_MS;
}

/* Not part of what paint() keeps */
static gboolean moves(const Tile *t)
{
    return t->alert || t->start;
}

/* A tile's window, or whatever it is of, is gone since the last layout */
static gboolean stale(void)
{
    guint i;

    if (S.tiles_old) return TRUE;
    for (i = 0; S.tiles && i < S.tiles->len; ++i) {
        const Tile *t = &g_array_index(S.tiles, Tile, i);
        if (t->client && !g_list_find(client_list, t->client)) return TRUE;
    }
    return FALSE;
}

static void paint(void);
static void paint_frame(void);
static void panel_follow(void);

static gboolean anim_cb(gpointer data)
{
    S.anim_id = 0;
    if (stale()) paint();
    else paint_frame();
    return FALSE;
}

/* Show what paint() drew, with the volume and the tiles that want attention as
   they are at this moment, and come back for the next frame while there are
   any that move. */
static void paint_frame(void)
{
    const gint64 now = g_get_monotonic_time();
    cairo_surface_t *img;
    ObImage pic;
    cairo_t *cr;
    guint i, next = 0, bt;

    if (!S.ready || !S.shown || !S.base) return;
    if (S.tiles_old) {
        paint();    /* which places them, and comes back */
        return;
    }
    img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                     cairo_image_surface_get_width(S.base),
                                     cairo_image_surface_get_height(S.base));
    cr = cairo_create(img);
    cairo_set_source_surface(cr, S.base, 0, 0);
    cairo_paint(cr);
    for (i = 0; i < S.tiles->len; ++i) {
        const Tile *t = &g_array_index(S.tiles, Tile, i);
        if (!moves(t)) continue;
        draw_app(cr, t, t->x, S.island_y + PAD, S.m);
        if (now - t->alert < HOPS * HOP_US || now < t->rest) next = HOP_MS;
        else if (!next) next = PULSE_MS;
    }
    if (draw_volume_frame(cr, now)) next = ZOOM_MS;
    if (draw_net_frame(cr, now)) next = ZOOM_MS;
    bt = draw_bt_frame(cr, now);
    if (bt && (!next || bt < next)) next = bt;
    cairo_destroy(cr);
    if (S.anim_id) g_source_remove(S.anim_id);
    S.anim_id = next ? g_timeout_add(next, anim_cb, NULL) : 0;

    cairo_surface_flush(img);
    pic.data = (const guint32*)cairo_image_surface_get_data(img);
    pic.width = cairo_image_surface_get_width(img);
    pic.height = cairo_image_surface_get_height(img);
    pic.stride = cairo_image_surface_get_stride(img);
    ob_backend->canvas_present(S.win, &pic, NULL);
    cairo_surface_destroy(img);
    ob_backend->flush(FALSE);
}

static void place(void);

static void paint(void)
{
    cairo_surface_t *img;
    cairo_t *cr;
    const Material *m = S.m;
    gint i, y = S.island_y;
    time_t now = time(NULL);
    struct tm tm;
    gchar tbuf[64], dbuf[64];
    gdouble cx;

    if (!S.ready || !S.shown) return;
    if (stale()) place();
    y = S.island_y;
    update_art();
    volume_follow();
    bt_follow();
    net_follow();

    img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, S.ww, S.wh);
    cr = cairo_create(img);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    if (!S.argb && S.bg) {
        cairo_set_source_surface(cr, S.bg, 0, 0);
        cairo_paint(cr);
    } else if (!S.argb) {
        cairo_set_source_rgb(cr, m->body.r, m->body.g, m->body.b);
        cairo_paint(cr);
    }

    cairo_set_source_surface(cr, islands(m, y), 0, 0);
    cairo_paint(cr);

    /* the dock: apps tile, rule, one tile per window */
    {
        gdouble ax = S.dock_x + PAD, ay = y + PAD;
        if (S.hover == 0 || S.apps_until) {
            rrect(cr, ax, ay, TILE, TILE, TILE_RADIUS);
            hover_source(cr, m, ax, ay);
            cairo_fill(cr);
        }
        if (S.apps_until) {
            rrect(cr, ax, ay, TILE, TILE, TILE_RADIUS);
            set_rgb(cr, m->ink, 0.25);
            cairo_fill(cr);
        }
        glyph_apps(cr, ax + TILE / 2.0, ay + TILE / 2.0, m->ink);

        if (S.tiles->len) {
            gdouble dx = ax + TILE + 8;
            cairo_rectangle(cr, dx, y + (ISLAND_H - DIVIDER_H) / 2.0, 1,
                            DIVIDER_H);
            set_rgb(cr, m->divider, m->divider_a);
            cairo_fill(cr);
        }
        for (i = 0; i < (gint)S.tiles->len; ++i) {
            Tile *t = &g_array_index(S.tiles, Tile, i);
            gdouble tx = t->x, ty = y + PAD;

            if (S.hover == i + 1) {
                rrect(cr, tx, ty, TILE, TILE, TILE_RADIUS);
                hover_source(cr, m, tx, ty);
                cairo_fill(cr);
            }
            if (!moves(t)) draw_app(cr, t, tx, ty, m);
        }
    }

    /* the label of the marked windows, in the colour of the first one */
    if (S.marked_w && marked_label_w()) {
        for (i = 0; i < (gint)S.tiles->len; ++i) {
            const ObClient *c = g_array_index(S.tiles, Tile, i).client;
            if (c && c->mark) {
                const Rgb ink = { ((c->mark >> 16) & 0xff) / 255.0,
                                  ((c->mark >> 8) & 0xff) / 255.0,
                                  (c->mark & 0xff) / 255.0 };
                centred_text(cr, config_shelf_marked_label, 12,
                             PANGO_WEIGHT_BOLD,
                             S.marked_x + PAD + (MARKED_W - TILE_GAP) / 2.0,
                             y + ISLAND_H / 2.0, ink, 1);
                break;
            }
        }
    }

    if (S.media_w) paint_media(cr, m, y);
    if (S.weather_w) paint_weather(cr, m, y);
    if (S.usage_w) paint_usage(cr, m, y);
    if (S.kitty_w) paint_kitty(cr, m, y);

    /* the status island: clock, rule, glyphs */
    localtime_r(&now, &tm);
    clock_text(tbuf, sizeof tbuf, &tm);
    date_text(dbuf, sizeof dbuf, &tm);
    cx = S.status_x + PAD + S.clock_w / 2.0;
    if (S.hover == HIT_CLOCK) {
        rrect(cr, S.status_x + 6, y + 6, PAD + S.clock_w - 6, ISLAND_H - 12, 8);
        set_rgb(cr, m->ink, 0.08);
        cairo_fill(cr);
    }
    set_rgb(cr, m->ink, 1);
    {
        Lines at = island_lines(cr, y);

        steady_text(cr, tbuf, CLOCK_PX, PANGO_WEIGHT_SEMIBOLD,
                    cx - steady_text(cr, tbuf, CLOCK_PX, PANGO_WEIGHT_SEMIBOLD,
                                     0, 0, FALSE) / 2.0, at.large, TRUE);
        centred_text(cr, dbuf, DATE_PX, PANGO_WEIGHT_MEDIUM, cx, at.small,
                     m->ink, 0.62);
    }
    {
        gdouble dx = S.status_x + PAD + S.clock_w + 8;
        gint cw = col_w();
        gdouble gx = S.status_x + PAD + S.clock_w + DIVIDER_W;
        gchar *bt = S.batt_pct >= 0 ?
                    g_strdup_printf("%d%%", S.batt_pct) : NULL;
        gdouble gy_text = y + 13, gy_bare = y + (ISLAND_H - GLYPH) / 2.0;

        cairo_rectangle(cr, dx, y + (ISLAND_H - DIVIDER_H) / 2.0, 1, DIVIDER_H);
        set_rgb(cr, m->divider, m->divider_a);
        cairo_fill(cr);
        for (i = 0; i < S.tray_n; ++i, gx += TRAY_W) {
            const ObTrayItem *it = tray_nth(i);
            if (it) draw_tray_item(cr, it, gx, y + ISLAND_H / 2.0,
                                   S.hover == HIT_TRAY - i, m);
        }
        if (bt) {
            gdouble cx0 = gx + cw / 2.0;
            glyph_battery(cr, cx0 - GLYPH / 2.0, gy_text, m->ink,
                          S.batt_pct, S.batt_charging);
            centred_text(cr, bt, 10, PANGO_WEIGHT_MEDIUM, cx0, y + 38, m->ink,
                         0.7);
            gx += cw;
        }
        if (S.lan) {
            gdouble tx = gx + 5 + GLYPH + 9, cy = y + ISLAND_H / 2.0;
            gint i;
            glyph_lan(cr, gx + 5, gy_bare, m->ink);
            S.lan_x = gx + lan_w() / 2.0;
            for (i = 0; i < 2; ++i) {
                PangoLayout *l = text(cr, i ? S.lan_up : S.lan_down, 10,
                                      PANGO_WEIGHT_MEDIUM);
                gdouble ly = cy + (i ? 8 : -8);
                PangoRectangle r;
                pango_layout_get_pixel_extents(l, NULL, &r);
                glyph_arrow(cr, tx, ly, i, m->ink, 0.7);
                set_rgb(cr, m->ink, 0.7);
                cairo_move_to(cr, tx + 7, ly - r.height / 2.0);
                shelf_show_text(cr, l);
                g_object_unref(l);
            }
            gx += lan_w();
        }
        /* paint_frame() draws the three */
        if (S.show_net) { S.net_x = gx + cw / 2.0; gx += cw; }
        if (S.show_bt) { S.bt_x = gx + cw / 2.0; gx += cw; }
        S.volume_x = gx + cw / 2.0;
        gx += cw;
        glyph_power(cr, gx + (cw - GLYPH) / 2.0, gy_bare, m->ink);
        g_free(bt);
    }
    cairo_destroy(cr);

    if (S.base) cairo_surface_destroy(S.base);
    S.base = img;
    paint_frame();
    panel_follow();
}

/* ---- window --------------------------------------------------------------- */

static void shape_input(void)
{
    Rect r[ISLANDS] = {
        { S.dock_x,    S.island_y, S.dock_w,    ISLAND_H },
        { S.marked_x,  S.island_y, S.marked_w,  ISLAND_H },
        { S.media_x,   S.island_y, S.media_w,   ISLAND_H },
        { S.weather_x, S.island_y, S.weather_w, ISLAND_H },
        { S.usage_x,   S.island_y, S.usage_w,   ISLAND_H },
        { S.kitty_x,   S.island_y, S.kitty_w,   ISLAND_H },
        { S.status_x,  S.island_y, S.status_w,  ISLAND_H }
    };
    gint n = 0, i;
    for (i = 0; i < ISLANDS; ++i)
        if (r[i].width) r[n++] = r[i];
    /* the pointer goes through between the islands */
    ob_backend->canvas_set_input(S.win, r, n);
}

static void snapshot(void)
{
    Rect area;
    ObImage im;
    gint y;

    if (S.argb) return;
    if (S.bg) { cairo_surface_destroy(S.bg); S.bg = NULL; }
    RECT_SET(area, S.wx, S.wy, S.ww, S.wh);
    if (!ob_backend->screen_read(&area, &im)) return;
    S.bg = cairo_image_surface_create(CAIRO_FORMAT_RGB24, S.ww, S.wh);
    cairo_surface_flush(S.bg);
    for (y = 0; y < S.wh; ++y)
        memcpy(cairo_image_surface_get_data(S.bg) +
               y * cairo_image_surface_get_stride(S.bg),
               (const guchar*)im.data + y * im.stride, 4 * S.ww);
    cairo_surface_mark_dirty(S.bg);
    g_free((guint32*)im.data);
}

/* keep what the compositor blurs right under the islands */
static void place_backs(void)
{
    const gint xs[ISLANDS] = { S.dock_x, S.marked_x, S.media_x,
                               S.weather_x, S.usage_x, S.kitty_x,
                               S.status_x };
    const gint ws[ISLANDS] = { S.dock_w, S.marked_w, S.media_w,
                               S.weather_w, S.usage_w, S.kitty_w,
                               S.status_w };
    gint i;

    for (i = 0; i < ISLANDS; ++i) {
        if (!S.backs[i]) continue;
        if (ws[i])
            paint_place(S.backs[i], S.wx + xs[i], S.wy + S.island_y, ws[i],
                        ISLAND_H);
        ob_backend->canvas_show(S.backs[i], S.shown && ws[i]);
    }
}

static void place(void)
{
    layout();
    paint_place(S.win, S.wx, S.wy, S.ww, S.wh);
    place_backs();
    shape_input();
}

/* above every window */
static void show_raised(void)
{
    guintptr w[ISLANDS + 1] = { S.win };
    gint i, n = 1;

    for (i = 0; i < ISLANDS; ++i)
        if (S.backs[i]) w[n++] = S.backs[i];
    ob_backend->restack(OB_SURFACE_NONE, w, n);
    place_backs();
    ob_backend->canvas_show(S.win, TRUE);
}

static gboolean snap_cb(gpointer data)
{
    S.snap_id = 0;
    snapshot();
    S.ready = TRUE;
    S.shown = !covered_by_fullscreen();
    if (S.shown) show_raised();
    paint();
    return FALSE;
}

/* The wallpaper under the islands is read with our window out of the way. */
static void resnap(guint delay)
{
    if (S.argb) { S.ready = TRUE; return; }
    ob_backend->canvas_show(S.win, FALSE);
    S.shown = FALSE;
    if (S.snap_id) g_source_remove(S.snap_id);
    S.snap_id = g_timeout_add(delay, snap_cb, NULL);
}

static gchar *signature(void)
{
    const Rect *mon =
        screen_physical_area_monitor(screen_monitor_primary(FALSE));
    GString *g = g_string_new(NULL);
    GList *it;
    time_t now = time(NULL);
    struct tm tm;
    gchar buf[64];

    localtime_r(&now, &tm);
    clock_text(buf, sizeof buf, &tm);
    g_string_append(g, buf);
    date_text(buf, sizeof buf, &tm);
    g_string_append(g, buf);
    battery_poll();
    g_string_append_printf(g, "|%d|%d|%u|b:%d%d", covered_by_fullscreen(),
                           S.hover, S.pins_rev, S.batt_pct, S.batt_charging);
    g_string_append_printf(g, "|t:%u|p:%d", tray_revision(), !!S.apps_until);
    /* its monitor may move, turn or change its mode */
    g_string_append_printf(g, "|M:%d,%d,%d,%d", mon->x, mon->y, mon->width,
                           mon->height);
    {
        GSList *a;
        for (a = S.alerts; a; a = g_slist_next(a))
            g_string_append_printf(g, "|a:%" G_GINT64_FORMAT,
                                   ((Alert*)a->data)->since);
        for (a = S.starts; a; a = g_slist_next(a))
            if (start_known(a->data))
                g_string_append_printf(g, "|s:%u:%" G_GINT64_FORMAT,
                                       ((Start*)a->data)->serial,
                                       ((Start*)a->data)->until);
    }
    lan_poll();
    if (S.lan)
        g_string_append_printf(g, "|l:%s %s %s", S.lan, S.lan_down, S.lan_up);
    if (config_shelf_bluetooth && bluetooth_present())
        g_string_append_printf(g, "|B:%d:%u:%d", bluetooth_powered(),
                               bluetooth_connected(), !!bluetooth_question());
    if (own_network() && network_present()) {
        const ObNetwork *n = network_connected();
        g_string_append_printf(g, "|N:%d:%s:%u", network_powered(),
                               n ? n->key : "", n ? n->strength : 0);
    }
    if (S.usage.out) {
        Gauge u[GAUGES];
        gint64 told;
        const gint n = gauges(u, &told);
        gint i;

        for (i = 0; i < n; ++i)
            g_string_append_printf(g, "|u:%s:%.1f:%s", u[i].label,
                                   u[i].used, u[i].left);
        gauges_free(u, n);
    }
    if (config_shelf_kitty)
        g_string_append_printf(g, "|k:%s:%s", shelf_kitty_state(),
                               shelf_kitty_sprite());
    {
        Volume v = volume_now();
        g_string_append_printf(g, "|v:%s:%d:%s", v.text ? v.text : "",
                               v.muted, v.device ? v.device : "");
        volume_clear(&v);
    }
    g_string_append_printf(g, "|m:%s|w:%s|n:%s",
                           S.media.out ? S.media.out : "",
                           S.weather.out ? S.weather.out : "",
                           S.net.out ? S.net.out : "");
    for (it = client_list; it; it = g_list_next(it)) {
        ObClient *c = it->data;
        if (!listed(c) && !c->mark) continue;
        g_string_append_printf(g, "|%p:%d:%d:%p", (void*)c,
                               c == focus_client, c->iconic,
                               (void*)c->icon_set);
    }
    return g_string_free(g, FALSE);
}

static void panel_close(void);

static void cal_tick(void);

/* When the start menu's window came, or 0 while there is none; it is known by
   the name of its command */
static gint64 start_menu_since(void)
{
    gchar *first, *name;
    gint64 since = 0;
    GList *it;

    if (!config_shelf_launcher || !*config_shelf_launcher) return 0;
    first = g_strndup(config_shelf_launcher,
                      strcspn(config_shelf_launcher, " \t"));
    name = g_path_get_basename(first);
    for (it = client_list; it; it = g_list_next(it)) {
        const ObClient *c = it->data;
        if ((c->class && !g_ascii_strcasecmp(c->class, name)) ||
            (c->name && !g_ascii_strcasecmp(c->name, name)))
            since = MAX(since, c->managed_at);
    }
    g_free(name);
    g_free(first);
    return since;
}

/* The first tile is let go once its menu shows, or goes, or takes too long */
static void apps_sync(void)
{
    if (S.apps_until && (g_get_monotonic_time() >= S.apps_until ||
                         start_menu_since() != S.apps_was))
        S.apps_until = 0;
}

static gboolean tick(gpointer data)
{
    gchar *sig;
    gboolean fs;

    if (!S.ready) return TRUE;
    cal_tick();
    alerts_sync();
    starts_sync();
    apps_sync();
    sig = signature();
    if (S.sig && !strcmp(sig, S.sig)) { g_free(sig); return TRUE; }
    g_free(S.sig);
    S.sig = sig;

    fs = covered_by_fullscreen();
    if (fs && S.shown) {
        ob_backend->canvas_show(S.win, FALSE);
        S.shown = FALSE;
        place_backs();
        panel_close();
        volume_clear(&S.volume);   /* what changes unseen does not zoom */
    } else if (!fs && !S.shown) {
        S.shown = TRUE;
        place();
        show_raised();
    }
    if (S.shown) {
        gint ow = S.ww, ox = S.wx;
        place();
        if ((ow != S.ww || ox != S.wx) && !S.argb) {
            /* the row changed width, so the picture behind it has to too;
               with alpha there is no picture, only the new row to paint */
            resnap(80);
            return TRUE;
        }
        paint();
    }
    return TRUE;
}

static void load_pin_icons(void)
{
    GSList *it;

    S.pin_icons = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (it = config_shelf_pins; it; it = g_slist_next(it)) {
        ObShelfPin *p = it->data;
        gchar *file = app_icon_file(config_shelf_icon_theme, p->icon);
        RrImage *im = file ? RrImageNewFromName(ob_rr_icons, file) : NULL;
        g_free(file);
        g_hash_table_insert(S.pin_icons, p, im);
    }
}

static void unload_pin_icons(void)
{
    GHashTableIter it;
    gpointer k, v;

    if (!S.pin_icons) return;
    g_hash_table_iter_init(&it, S.pin_icons);
    while (g_hash_table_iter_next(&it, &k, &v))
        if (v) RrImageUnref(v);
    g_hash_table_destroy(S.pin_icons);
    S.pin_icons = NULL;
}

/* ---- the commands behind the islands -------------------------------------- */

/* a script still running after this is stopped, and asked again */
#define FEED_TIMEOUT_S 20

typedef struct {
    Feed    *feed;
    GString *buf;
    GPid     pid;
    guint    watch, timeout;
} Run;

static void feed_done(Feed *f, GString *buf)
{
    /* one odd network name must not lose the whole list */
    gchar *out = f == &S.net ? g_utf8_make_valid(buf->str, -1) :
        g_strdup(buf->str);
    if (!g_utf8_validate(out, -1, NULL)) *out = 0;
    g_strstrip(out);
    if (g_strcmp0(f->out, out)) {
        g_free(f->out);
        f->out = out;
    } else {
        g_free(out);
    }
    f->running = FALSE;
}

/* S is zeroed when the shelf shuts down: the feed is then not ours */
static gboolean run_is_ours(const Run *r)
{
    return S.win && (r->feed == &S.media || r->feed == &S.weather ||
                     r->feed == &S.usage ||
                     r->feed == &S.net || r->feed == &S.vol);
}

static void run_free(Run *r)
{
    g_spawn_close_pid(r->pid);
    g_string_free(r->buf, TRUE);
    g_slice_free(Run, r);
}

static gboolean run_hung(gpointer data)
{
    Run *r = data;

    kill(-r->pid, SIGKILL); /* its whole group: the shell and what it runs */
    g_source_remove(r->watch); /* which closes the pipe */
    if (run_is_ours(r)) r->feed->running = FALSE;
    run_free(r);
    return FALSE;
}

static void run_child_setup(gpointer data)
{
    setpgid(0, 0);
}

static gboolean run_read(GIOChannel *ch, GIOCondition cond, gpointer data)
{
    Run *r = data;
    gchar chunk[512];
    gsize got;
    gboolean eof = FALSE;

    /* drain what is there first: the pipe can say HUP with data still in it */
    for (;;) {
        GIOStatus st = g_io_channel_read_chars(ch, chunk, sizeof chunk, &got,
                                               NULL);
        if (st == G_IO_STATUS_NORMAL) {
            g_string_append_len(r->buf, chunk, got);
            if (r->buf->len > 65536) { eof = TRUE; break; }
        } else {
            if (st == G_IO_STATUS_EOF || st == G_IO_STATUS_ERROR) eof = TRUE;
            break;
        }
    }
    if (!eof) return TRUE;

    if (run_is_ours(r))
        feed_done(r->feed, r->buf);
    g_io_channel_shutdown(ch, FALSE, NULL);
    g_source_remove(r->timeout);
    run_free(r);
    return FALSE;
}

/* Runs the feed's command without waiting for it (a slow one must not stall
   the window manager); Openbox reaps the child. */
static gboolean refresh_feed(Feed *f)
{
    gchar *argv[] = { "/bin/sh", "-c", (gchar*)f->command, NULL };
    gint out;
    GIOChannel *ch;
    GPid pid;
    Run *r;

    if (f->running || !f->command) return TRUE;
    if (!g_spawn_async_with_pipes(NULL, argv, NULL,
                                  G_SPAWN_STDERR_TO_DEV_NULL |
                                  G_SPAWN_DO_NOT_REAP_CHILD,
                                  run_child_setup, NULL, &pid, NULL, &out,
                                  NULL, NULL))
        return TRUE;
    ob_watch_child(pid);
    f->running = TRUE;
    r = g_slice_new0(Run);
    r->feed = f;
    r->buf = g_string_new(NULL);
    r->pid = pid;
    ch = g_io_channel_unix_new(out);
    g_io_channel_set_close_on_unref(ch, TRUE);
    g_io_channel_set_encoding(ch, NULL, NULL);
    g_io_channel_set_flags(ch, G_IO_FLAG_NONBLOCK, NULL);
    r->watch = g_io_add_watch(ch, G_IO_IN | G_IO_HUP | G_IO_ERR, run_read, r);
    r->timeout = g_timeout_add_seconds(FEED_TIMEOUT_S, run_hung, r);
    g_io_channel_unref(ch);
    return TRUE;
}

static gboolean feed_timer(gpointer data)
{
    return refresh_feed(data);
}

/* Kitty said something: show it now, not at the next tick */
static gboolean kitty_changed_idle(gpointer data)
{
    if (S.win) tick(NULL);
    return FALSE;
}

static void kitty_changed(void)
{
    if (S.win) g_idle_add(kitty_changed_idle, NULL);
}

static void volume_panel_update(void);

static void volume_changed(void)
{
    const gboolean own = own_volume();

    equalizer_follow();
    if (!S.win) return;
    if (own != S.volume_own) {
        /* what the command said is from before the server */
        g_free(S.vol.out);
        S.vol.out = NULL;
        S.volume_own = own;
        if (!own) refresh_feed(&S.vol);
    }
    tick(NULL);
    volume_panel_update();
}

static void bt_panel_update(void);

static void bt_changed(void)
{
    if (!S.win) return;
    tick(NULL);
    bt_panel_update();
}

static void net_panel_update(void);
static void cal_panel_update(void);

static void net_changed(void)
{
    if (!S.win) return;
    tick(NULL);
    net_panel_update();
}

#ifdef __linux__
static gboolean links_changed(gpointer data)
{
    S.links_later = 0;
    net_changed();
    return FALSE;
}

/* A link or an address is not what it was. What the messages say is read from
   where the rest is; many come together. */
static gboolean links_told(gint fd, GIOCondition cond, gpointer data)
{
    gchar buf[8192];
    gssize n;

    while ((n = recv(fd, buf, sizeof buf, MSG_DONTWAIT)) > 0);
    /* too many to keep is a change too */
    if (n < 0 && errno != EAGAIN && errno != EINTR && errno != ENOBUFS) {
        S.links_id = 0;
        close(fd);
        S.links_fd = -1;
        return FALSE;
    }
    if (!S.links_later) S.links_later = g_timeout_add(100, links_changed, NULL);
    return TRUE;
}

static void links_start(void)
{
    struct sockaddr_nl to = { .nl_family = AF_NETLINK, .nl_groups =
        RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR };

    S.links_fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK,
                        NETLINK_ROUTE);
    if (S.links_fd < 0) return;
    if (bind(S.links_fd, (struct sockaddr*)&to, sizeof to)) {
        close(S.links_fd);
        S.links_fd = -1;
        return;
    }
    S.links_id = g_unix_fd_add(S.links_fd, G_IO_IN | G_IO_ERR | G_IO_HUP,
                               links_told, NULL);
}

static void links_stop(void)
{
    if (S.links_later) g_source_remove(S.links_later);
    if (!S.links_id) return;
    g_source_remove(S.links_id);
    close(S.links_fd);
}
#else
static void links_start(void) {}
static void links_stop(void) {}
#endif

/* the command, while no sound server answers */
static gboolean volume_timer(gpointer data)
{
    if (!own_volume()) refresh_feed(&S.vol);
    return TRUE;
}

static void start_feeds(void)
{
    alarms_startup(cal_panel_update, tray_have_bus());
    agenda_startup(cal_panel_update, tray_have_bus());
    if (config_shelf_kitty) shelf_kitty_start(kitty_changed);
    if (config_shelf_media) {
        S.has_media = TRUE;
        S.media.command = config_shelf_media->command;
        S.media.interval = config_shelf_media->interval;
        refresh_feed(&S.media);
        S.media.timer = g_timeout_add_seconds(S.media.interval, feed_timer,
                                              &S.media);
    }
    if (own_network()) network_startup(net_changed);
    else network_shutdown();
    if (config_shelf_lan || own_network()) links_start();
    if (config_shelf_network && config_shelf_network->list) {
        S.net.command = config_shelf_network->list;
        S.net.interval = 10;
        refresh_feed(&S.net);
        S.net.timer = g_timeout_add_seconds(S.net.interval, feed_timer, &S.net);
    }
    if (config_shelf_volume && config_shelf_volume->level) {
        S.vol.command = config_shelf_volume->level;
        S.vol.interval = 3;
        refresh_feed(&S.vol);
        S.vol.timer = g_timeout_add_seconds(S.vol.interval, volume_timer, NULL);
    }
    if (config_shelf_volume && config_shelf_volume->fallback) {
        equalizer_startup(volume_panel_update, ob_watch_child);
        audio_startup(volume_changed);
    } else equalizer_shutdown();
    if (config_shelf_bluetooth) bluetooth_startup(bt_changed);
    else bluetooth_shutdown();
    if (config_shelf_weather) {
        S.has_weather = TRUE;
        S.weather.command = config_shelf_weather->command;
        S.weather.interval = config_shelf_weather->interval;
        refresh_feed(&S.weather);
        S.weather.timer = g_timeout_add_seconds(S.weather.interval,
                                                feed_timer, &S.weather);
    }
    if (config_shelf_usage) {
        S.usage.command = config_shelf_usage->command;
        S.usage.interval = config_shelf_usage->interval;
        refresh_feed(&S.usage);
        S.usage.timer = g_timeout_add_seconds(S.usage.interval, feed_timer,
                                              &S.usage);
    }
}

/* Some stay when only the configuration is read again: the equalizer, for the
   sound not to be cut; Bluetooth, because BlueZ would take the agent for a new
   one, that goes before any other program's; and the network: a connection may
   be under way. */
static void stop_feeds(gboolean reconfig)
{
    shelf_kitty_stop();
    audio_shutdown();
    if (!reconfig) {
        equalizer_shutdown();
        bluetooth_shutdown();
        network_shutdown();
        alarms_shutdown();
        agenda_shutdown();
    }
    links_stop();
    volume_clear(&S.volume);
    if (S.media.timer) g_source_remove(S.media.timer);
    if (S.weather.timer) g_source_remove(S.weather.timer);
    if (S.usage.timer) g_source_remove(S.usage.timer);
    if (S.net.timer) g_source_remove(S.net.timer);
    if (S.vol.timer) g_source_remove(S.vol.timer);
    g_free(S.lan); g_free(S.lan_down); g_free(S.lan_up);
    g_free(S.net_key);
    g_free(S.net.out);
    g_free(S.vol.out);
    g_free(S.media.out);
    g_free(S.weather.out);
    g_free(S.usage.out);
    if (S.art) RrImageUnref(S.art);
    g_free(S.art_file);
}

/* The cover the player printed (a file), loaded when it changes */
static void update_art(void)
{
    gchar *file = media_shown() ? feed_line(&S.media, 3) : g_strdup("");
    if (g_strcmp0(file, S.art_file ? S.art_file : "")) {
        if (S.art) RrImageUnref(S.art);
        S.art = NULL;
        g_free(S.art_file);
        S.art_file = file;
        if (*file && g_file_test(file, G_FILE_TEST_IS_REGULAR))
            S.art = RrImageNewFromName(ob_rr_icons, file);
    } else {
        g_free(file);
    }
}

static void launch(const gchar *command);
static void menu_text(cairo_t *cr, const gchar *text, const RrFont *font,
                      RrJustify justify, gdouble x, gdouble y, gdouble w,
                      gdouble h, Rgb c, gdouble alpha);

static gboolean refresh_status_later(gpointer data)
{
    if (S.net.command) refresh_feed(&S.net);
    if (S.vol.command) volume_timer(NULL);
    return FALSE;
}

typedef struct {
    Alert *alert;
    gchar *title;
} Note;

static gboolean note_due(gpointer data)
{
    Note *note = data;
    Alert *a = note->alert;
    gchar *track = S.win && media_shown() ? feed_line(&S.media, 1) : NULL;
    GSList *it, *next;
    GList *l;
    gboolean known = FALSE;

    /* it has a tile, or would on its own desktop */
    for (it = config_shelf_pins; it && !known; it = g_slist_next(it))
        known = alert_of_pin(a, it->data);
    for (l = client_list; l && !known; l = g_list_next(l))
        known = !((ObClient*)l->data)->skip_taskbar &&
            alert_of_client(a, l->data);

    /* a player that tells the new track is not calling for anybody */
    if (S.win && config_shelf_attention && known && !note_in_use(a) &&
        (!track || !*track || g_strcmp0(track, note->title)))
    {
        for (it = S.alerts; it; it = next) {
            Alert *b = it->data;
            next = g_slist_next(it);
            if (b->client || strcmp(a->app, b->app) ||
                strcmp(a->entry, b->entry)) continue;
            S.alerts = g_slist_delete_link(S.alerts, it);
            alert_free(b);
        }
        a->since = g_get_monotonic_time();
        S.alerts = g_slist_prepend(S.alerts, a);
        if (S.ready && S.shown) { place(); paint(); }
    } else {
        alert_free(a);
    }
    g_free(track);
    g_free(note->title);
    g_slice_free(Note, note);
    return FALSE;
}

void shelf_notified(const gchar *app, const gchar *entry, const gchar *title)
{
    Note *note;

    if (!S.win) return;
    if (S.has_media) refresh_feed(&S.media);
    note = g_slice_new0(Note);
    note->title = g_strstrip(g_strdup(title ? title : ""));
    note->alert = g_slice_new0(Alert);
    note->alert->app = app_key(app);
    note->alert->entry = app_key(entry);
    g_timeout_add(NOTE_MS, note_due, note);
}

static gboolean refresh_media_later(gpointer data)
{
    if (S.has_media) refresh_feed(&S.media);
    return FALSE;
}

static void launch(const gchar *command)
{
    gchar *argv[] = { "/bin/sh", "-c", (gchar*)command, NULL };
    GError *err = NULL;

    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH |
                       G_SPAWN_STDOUT_TO_DEV_NULL |
                       G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &err)) {
        g_message("Failed to run shelf pin \"%s\": %s", command,
                  err->message);
        g_error_free(err);
    }
}

/* The same for one to wait for: its process, or 0 */
static GPid run(const gchar *command)
{
    gchar *argv[] = { "/bin/sh", "-c", (gchar*)command, NULL };
    GError *err = NULL;
    GPid pid;

    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD |
                       G_SPAWN_STDOUT_TO_DEV_NULL |
                       G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &pid, &err))
    {
        g_message("Failed to run \"%s\": %s", command, err->message);
        g_error_free(err);
        return 0;
    }
    ob_watch_child(pid);
    return pid;
}

/* ---- what starts ---------------------------------------------------------- */

/* One that fails has nothing to wait for; one that ends well may have left
   the application running */
void shelf_child_exited(GPid pid, gint status)
{
    GSList *it;

    equalizer_child_exited(pid);
    for (it = S.starts; it; it = g_slist_next(it)) {
        Start *s = it->data;
        if (!s->child || s->pid != pid) continue;
        s->pid = 0;
        s->ended = g_get_monotonic_time();
        if (status) start_land(s);
    }
}

/* Until when nobody but the session has started anything, or 0 */
static gint64 session_until = -1;

/* pid's application, one of our children or not, was started; which one that
   is is still to be said. NULL when there are too many. */
static Start *start_new(GPid pid, gboolean child)
{
    static guint serial = 0;
    Start *s;

    if (!S.win || g_slist_length(S.starts) >= STARTS_MAX) return NULL;
    s = g_slice_new0(Start);
    s->serial = ++serial;
    s->pid = pid;
    s->child = child;
    s->focus = focus_client;
    s->from = s->since = g_get_monotonic_time();
    s->until = s->since + APP_HOPS * HOP_US;
    S.starts = g_slist_prepend(S.starts, s);
    return s;
}

/* It is known now which one it is: it hops, unless it does already, or ended
   by now, or there are too many. The start may be gone after this. */
static void start_show(Start *s)
{
    GSList *it, *next;
    guint n = 0;

    for (it = S.starts; it; it = next) {
        Start *o = it->data;
        next = g_slist_next(it);
        if (o == s || !start_known(o)) continue;
        if (s->pin ? o->pin == s->pin : !o->pin && s->beside == o->beside &&
            !g_strcmp0(o->app->id, s->app->id))
        {
            if (!o->landed) { start_drop(s); return; }
            start_drop(o);
        } else if (!o->pin)
            ++n;
    }
    if (s->landed || (!s->pin && n >= STARTS_TILES)) {
        start_drop(s);
        return;
    }
    s->since = g_get_monotonic_time();
    s->until = s->since + (s->pin ? START_HOPS : APP_HOPS) * HOP_US;
    if (S.win) tick(NULL);
}

static ObShelfPin *pin_of_app(const ObApp *app)
{
    GSList *it;

    for (it = config_shelf_pins; it; it = g_slist_next(it)) {
        gchar *class = pin_class(it->data);
        const gboolean is = app_has_window(app, class, NULL);
        g_free(class);
        if (is) return it->data;
    }
    return NULL;
}

/* What was looked for, perhaps after its start was forgotten */
static void start_found(guint serial, ObApp *app)
{
    GSList *it;
    Start *s;

    for (it = S.starts; it; it = g_slist_next(it))
        if (((Start*)it->data)->serial == serial) break;
    if (!it) {
        app_free(app);
        return;
    }
    s = it->data;
    if (!app) {
        start_drop(s);
        return;
    }
    s->app = app;
    s->pin = pin_of_app(app);
    start_show(s);
}

/* An application is started by its command, which is known to open a window or
   not */
static void start_command(const gchar *command, GPid pid, gboolean known)
{
    Start *s = pid ? start_new(pid, TRUE) : NULL;
    GSList *it;

    if (!s) return;
    for (it = config_shelf_pins; it; it = g_slist_next(it))
        if (!strcmp(((ObShelfPin*)it->data)->command, command)) {
            s->pin = it->data;
            start_show(s);
            return;
        }
    if (!app_find_command(command, config_shelf_icon_theme, known, s->serial,
                          start_found))
        start_drop(s);
}

/* Another program started one: its desktop file, its process if it said, and
   its startup id. Any program can say anything. */
static void start_launched(const gchar *file, gint pid, const gchar *id)
{
    Start *s;

    if (!S.win || g_get_monotonic_time() < session_until) return;
    if (!(s = start_new(pid, FALSE))) return;
    s->from -= BUS_US;
    s->id = g_strdup(id);
    if (!app_find_file(file, config_shelf_icon_theme, s->serial, start_found))
        start_drop(s);
}

/* Start a pin that isn't running: its tile hops until it has a window. While
   it does the program is on its way: not once more, unless its command ended
   a while ago. That one may never show a window, as a script that changes
   something, and is to be run again. */
static void start_pin(ObShelfPin *p)
{
    GSList *it;
    Start *s;
    GPid pid;

    for (it = S.starts; it; it = g_slist_next(it)) {
        s = it->data;
        if (s->pin != p || s->landed) continue;
        if (!s->ended || g_get_monotonic_time() - s->ended < ENDED_US) return;
        start_drop(s);
        break;
    }
    session_until = 0;
    if (!(pid = run(p->command)) || !(s = start_new(pid, TRUE))) return;
    s->pin = p;
    start_show(s);
}

/* One more window of a tile's application */
static void start_again(ObShelfPin *p, ObClient *c, const gchar *command)
{
    const GPid pid = run(command);
    const Guest *g;
    Start *s;

    session_until = 0;
    /* its window may have closed since the menu showed */
    if (!p && !c) {
        start_command(command, pid, TRUE);
        return;
    }
    if (!pid || !(s = start_new(pid, TRUE))) return;
    if (p) s->pin = p;
    else {
        g = guest_of(c);
        s->app = g_slice_new0(ObApp);
        s->app->id = g_strdup(g || !c->class ? c->name : c->class);
        s->app->wmclass = g_strdup(g ? NULL : c->name);
        if (!s->app->id) s->app->id = g_strdup("");
        s->app->name = g_strdup(g ? g->name : c->class);
        s->beside = c;
        if ((s->icon = c->icon_set)) RrImageRef(s->icon);
    }
    start_show(s);
}

/* The first tile stays pressed until its menu shows */
static void apps_press(void)
{
    S.apps_was = start_menu_since();
    S.apps_until = g_get_monotonic_time() + APPS_US;
    tick(NULL);
}

void shelf_client_shown(ObClient *c)
{
    if (!S.win) return;
    /* now, as it may be gone at the next tick */
    if (S.starts) starts_sync();
    apps_sync();
}

void shelf_started(const gchar *command, GPid pid)
{
    session_until = 0;
    if (!S.win) return;
    if (!g_strcmp0(command, config_shelf_launcher)) apps_press();
    else if (!app_windowless(command)) start_command(command, pid, FALSE);
}

/* ---- the windows of a tile ------------------------------------------------ */

/* The last that was seen of each window, cairo_surface_t by ObClient. What is
   hidden can't be read any more, so it is kept from before. */
static GHashTable *shots;

/* The panel over a tile, with its windows to choose from */
static struct {
    ObWindowId  win;       /* 0 when it isn't shown */
    ObShelfPin *pin;       /* whose windows they are, the pin's... */
    ObClient   *client;    /* ...or, without a pin, this one */
    GPtrArray  *clients;   /* ObClient */
    gint        per_row, hover;
    Rect        area;      /* on the screen, without the shadow */
    gint        margin;
    guint       open_id, close_id, live_id;
} P;

static void shot_take(ObClient *c)
{
    ObImage img;
    cairo_surface_t *s;
    gint y;

    if (!ob_backend->surface_thumbnail(c->window, THUMB_W, THUMB_H, &img))
        return;
    s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, img.width,
                                   img.height);
    cairo_surface_flush(s);
    for (y = 0; y < img.height; ++y)
        memcpy(cairo_image_surface_get_data(s) +
               y * cairo_image_surface_get_stride(s),
               (const guchar*)img.data + y * img.stride, 4 * img.width);
    cairo_surface_mark_dirty(s);
    g_free((guint32*)img.data);
    if (!shots)
        shots = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL,
                                      (GDestroyNotify)cairo_surface_destroy);
    g_hash_table_insert(shots, c, s);
}

void shelf_client_hiding(ObClient *c)
{
    if (S.win && config_shelf_previews && !c->skip_taskbar) shot_take(c);
}

static void preview_stop(guint *id)
{
    if (*id) g_source_remove(*id);
    *id = 0;
}

static void preview_close(void)
{
    preview_stop(&P.open_id);
    preview_stop(&P.close_id);
    preview_stop(&P.live_id);
    if (P.win) ob_backend->canvas_free(P.win);
    P.win = 0;
    P.pin = NULL;
    P.client = NULL;
}

/* The tile's windows, in the order they were opened. FALSE without any. */
static gboolean preview_find(void)
{
    GList *it;

    if (!P.clients) P.clients = g_ptr_array_new();
    g_ptr_array_set_size(P.clients, 0);
    for (it = client_list; it; it = g_list_next(it)) {
        ObClient *c = it->data;
        if (!P.pin ? c == P.client :
            (listed(c) || (c->demands_attention && !c->skip_taskbar)) &&
            pin_matches(P.pin, c))
            g_ptr_array_add(P.clients, c);
    }
    return P.clients->len > 0;
}

/* Whether a card or menu gets its shadow, and glass, from the backend */
static gboolean popup_effects(ObWindowId win, gint s, gint w, gint h, gint r)
{
    Rect body;

    RECT_SET(body, s, s, w, h);
    return ob_backend->canvas_set_effects(win, config_shelf_popup_effects && s ?
                                          &body : NULL, r);
}

/* An empty card of w by h, with s of room around it for its shadow */
static void card_back(cairo_t *cr, ObWindowId win, gint s, gint w, gint h)
{
    const gint ww = w + 2 * s, wh = h + 2 * s;
    const gboolean effects = popup_effects(win, s, w, h, ISLAND_R);
    const Material *m = S.m;

    if (effects) {
        /* nothing: what is behind shows */
    } else if (s) {
        shadow(cr, s, s, w, h, ISLAND_R, 8, 22, -4, m->shadow, 0.34, ww, wh);
        shadow(cr, s, s, w, h, ISLAND_R, 1, 4, 0, m->shadow, 0.22, ww, wh);
    } else {
        set_rgb(cr, m->body, 1);
        cairo_paint(cr);
    }
    rrect(cr, s, s, w, h, s ? ISLAND_R : 0);
    set_rgb(cr, m->body, effects ? config_shelf_opacity / 100.0 : 1);
    cairo_fill(cr);
    rrect(cr, s + 0.5, s + 0.5, w - 1, h - 1, s ? ISLAND_R - 0.5 : 0);
    cairo_set_line_width(cr, 1);
    set_rgb(cr, m->stroke, m->stroke_a);
    cairo_stroke(cr);
}

static void preview_card(gint n, gint *x, gint *y)
{
    *x = CARD_PAD + (n % P.per_row) * (THUMB_W + 2 * CARD_PAD);
    *y = CARD_PAD + (n / P.per_row) * (THUMB_H + CARD_HEAD + 2 * CARD_PAD);
}

static void preview_paint(void)
{
    const gint s = P.margin, w = P.area.width, h = P.area.height;
    const gint ww = w + 2 * s, wh = h + 2 * s;
    const Material *m = S.m;
    cairo_surface_t *dst;
    cairo_t *cr;
    ObImage img;
    guint i;

    dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ww, wh);
    cr = cairo_create(dst);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    card_back(cr, P.win, s, w, h);
    cairo_translate(cr, s, s);

    for (i = 0; i < P.clients->len; ++i) {
        ObClient *c = g_ptr_array_index(P.clients, i);
        cairo_surface_t *shot = shots ? g_hash_table_lookup(shots, c) : NULL;
        cairo_surface_t *icon = icon_scaled(c->icon_set, CARD_ICON, TILE,
                                            FALSE);
        gint x, y, tx;

        preview_card(i, &x, &y);
        if (P.hover == (gint)i) {
            rrect(cr, x, y, THUMB_W + 2 * CARD_PAD,
                  THUMB_H + CARD_HEAD + 2 * CARD_PAD, TILE_RADIUS);
            set_rgb(cr, m->hover, m->hover_a);
            cairo_fill(cr);
        }
        x += CARD_PAD;
        y += CARD_PAD;
        tx = x;
        if (icon) {
            cairo_set_source_surface(cr, icon, x,
                                     y + (CARD_HEAD - 8 - CARD_ICON) / 2);
            cairo_paint(cr);
            tx += CARD_ICON + 8;
        }
        menu_text(cr, c->title, ob_rr_theme->menu_font, RR_JUSTIFY_LEFT, tx,
                  y, x + THUMB_W - tx, CARD_HEAD - 8, m->ink, 1);
        y += CARD_HEAD;

        if (shot) {
            const gint pw = cairo_image_surface_get_width(shot);
            const gint ph = cairo_image_surface_get_height(shot);
            const gint px = x + (THUMB_W - pw) / 2;
            const gint py = y + (THUMB_H - ph) / 2;
            cairo_save(cr);
            rrect(cr, px, py, pw, ph, MIN(6, MIN(pw, ph) / 2.0));
            cairo_clip(cr);
            cairo_set_source_surface(cr, shot, px, py);
            cairo_paint(cr);
            cairo_restore(cr);
        } else {
            /* never seen: its icon, large */
            cairo_surface_t *big = icon_scaled(c->icon_set, 48, 48, FALSE);
            rrect(cr, x, y, THUMB_W, THUMB_H, 6);
            set_rgb(cr, m->ink, 0.06);
            cairo_fill(cr);
            if (big) {
                cairo_set_source_surface(cr, big, x + (THUMB_W - 48) / 2,
                                         y + (THUMB_H - 48) / 2);
                cairo_paint(cr);
            }
        }
    }
    cairo_destroy(cr);
    cairo_surface_flush(dst);
    img.data = (const guint32*)cairo_image_surface_get_data(dst);
    img.width = ww;
    img.height = wh;
    img.stride = cairo_image_surface_get_stride(dst);
    ob_backend->canvas_present(P.win, &img, NULL);
    cairo_surface_destroy(dst);
    ob_backend->flush(FALSE);
}

/* Show the windows of P's tile over it. FALSE when it has none. */
static gboolean preview_show(void)
{
    const Rect *mon =
        screen_physical_area_monitor(screen_monitor_primary(FALSE));
    const gint cw = THUMB_W + 2 * CARD_PAD;
    const gint ch = THUMB_H + CARD_HEAD + 2 * CARD_PAD;
    gint i, rows, middle = -1;
    Rect r;

    if (!S.ready || !S.shown || !S.tiles || !preview_find()) return FALSE;
    for (i = 0; i < (gint)S.tiles->len; ++i) {
        const Tile *t = &g_array_index(S.tiles, Tile, i);
        if (P.pin ? t->pin == P.pin : !t->pin && t->client == P.client)
            middle = S.wx + t->x + TILE / 2;
    }
    if (middle < 0) return FALSE;

    P.per_row = CLAMP((mon->width - 2 * CARD_PAD) / cw, 1,
                      (gint)P.clients->len);
    rows = MAX(1, (S.wy - mon->y - 2 * CARD_PAD) / ch);
    if ((gint)P.clients->len > rows * P.per_row)
        g_ptr_array_set_size(P.clients, rows * P.per_row);
    rows = (P.clients->len + P.per_row - 1) / P.per_row;
    P.area.width = P.per_row * cw + 2 * CARD_PAD;
    P.area.height = rows * ch + 2 * CARD_PAD;
    P.area.x = CLAMP(middle - P.area.width / 2, mon->x,
                     MAX(mon->x, mon->x + mon->width - P.area.width));
    P.area.y = S.wy + S.island_y - 8 - P.area.height;
    if (P.hover >= (gint)P.clients->len) P.hover = -1;

    for (i = 0; i < (gint)P.clients->len; ++i) {
        ObClient *c = g_ptr_array_index(P.clients, i);
        if (!c->iconic) shot_take(c);   /* else it may still be going */
    }
    if (!P.win) {
        P.win = (ObWindowId)ob_backend->canvas_new(
            OB_CANVAS_POPUP, OB_SURFACE_NONE, OB_CANVAS_INPUT_PRESS |
            OB_CANVAS_INPUT_MOTION | OB_CANVAS_INPUT_CROSSING |
            OB_CANVAS_ALPHA);
        P.margin = ob_backend->canvas_has_alpha(P.win) ? CARD_SHADOW : 0;
    }
    paint_place(P.win, P.area.x - P.margin, P.area.y - P.margin,
                P.area.width + 2 * P.margin, P.area.height + 2 * P.margin);
    RECT_SET(r, P.margin, P.margin, P.area.width, P.area.height);
    ob_backend->canvas_set_input(P.win, &r, 1);
    preview_paint();
    ob_backend->canvas_show(P.win, TRUE);
    return TRUE;
}

static gboolean preview_live(gpointer data)
{
    gint x, y;

    /* should the pointer have left unseen */
    if (!P.close_id && (!ob_backend->pointer_position(&x, &y) ||
                        (!RECT_CONTAINS(P.area, x, y) && S.hover < 1)))
    {
        P.live_id = 0;
        preview_close();
        return FALSE;
    }
    if (preview_show()) return TRUE;
    P.live_id = 0;
    preview_close();
    return FALSE;
}

static gboolean preview_open(gpointer data)
{
    P.open_id = 0;
    P.hover = -1;
    if (!preview_show()) preview_close();
    else if (!P.live_id)
        P.live_id = g_timeout_add(LIVE_MS, preview_live, NULL);
    return FALSE;
}

static gboolean preview_leave(gpointer data)
{
    P.close_id = 0;
    preview_close();
    return FALSE;
}

/* The pointer is on another tile, or on none (NULL) */
static void preview_hover(const Tile *t)
{
    preview_stop(&P.open_id);
    if (!config_shelf_previews || !t || !t->client) {
        if (P.win && !P.close_id)
            P.close_id = g_timeout_add(CLOSE_MS, preview_leave, NULL);
        return;
    }
    preview_stop(&P.close_id);
    if (P.win && P.pin == t->pin && (t->pin || P.client == t->client)) return;
    P.pin = t->pin;
    P.client = t->pin ? NULL : t->client;
    /* at once from one tile to the next */
    if (P.win) preview_open(NULL);
    else P.open_id = g_timeout_add(OPEN_MS, preview_open, NULL);
}

static void preview_input(const ObInputEvent *e)
{
    gint i, n = -1;

    for (i = 0; i < (gint)P.clients->len; ++i) {
        gint x, y;
        preview_card(i, &x, &y);
        x += P.margin;
        y += P.margin;
        if (e->x >= x && e->x < x + THUMB_W + 2 * CARD_PAD && e->y >= y &&
            e->y < y + THUMB_H + CARD_HEAD + 2 * CARD_PAD) n = i;
    }
    switch (e->type) {
    case OB_INPUT_LEAVE:
        n = -1;
        if (!P.close_id)
            P.close_id = g_timeout_add(CLOSE_MS, preview_leave, NULL);
        break;
    case OB_INPUT_ENTER:
    case OB_INPUT_MOTION:
        preview_stop(&P.close_id);
        break;
    case OB_INPUT_BUTTON_PRESS:
        if (e->button == 1 && n >= 0) {
            ObClient *c = g_ptr_array_index(P.clients, n);
            preview_close();
            client_activate(c, TRUE, listed(c), TRUE, TRUE, TRUE);
            return;
        }
        break;
    default:
        break;
    }
    if (n != P.hover) { P.hover = n; preview_paint(); }
}

static void preview_client_gone(ObClient *c, gpointer data)
{
    GSList *it;

    for (it = S.starts; it; it = g_slist_next(it)) {
        Start *s = it->data;
        if (s->beside == c) s->beside = NULL;
        if (s->focus == c) s->focus = NULL;
        s->tile = NULL;
    }
    if (shots) g_hash_table_remove(shots, c);
    if (P.client == c) preview_close();
    else if (P.win && P.clients && g_ptr_array_remove(P.clients, c)) {
        /* the window's are on their way out of client_list: draw what is
           left when that is done */
        if (!P.clients->len) preview_close();
        else {
            preview_stop(&P.open_id);
            P.open_id = g_timeout_add(0, preview_open, NULL);
        }
    }
}

/* One of the island's, HIT_PREV and on */
static void media_button(gint h)
{
    const gchar *cmd = h == HIT_PREV ? config_shelf_media->previous :
                       h == HIT_TOGGLE ? config_shelf_media->toggle :
                       config_shelf_media->next;
    if (!cmd) return;
    launch(cmd);
    /* show what the click changed (the track, play or pause) */
    g_timeout_add(600, refresh_media_later, NULL);
}

/* ---- the cards of the weather, usage and music ---------------------------- */

#define INFO_W      320
#define INFO_PAD    16
#define INFO_IN     (INFO_W - 2 * INFO_PAD)
#define INFO_MS     500  /* how often what they show is looked at */
#define INFO_NOW_H  42   /* the temperature and the sky */
#define INFO_FACT_H 20
#define INFO_HOUR_H 62
#define INFO_ROW_H  26   /* a day, and a track */
#define INFO_GAP    12   /* and a line in its middle */
#define INFO_ART    72
#define INFO_BAR_H  26
#define INFO_LIMIT_H 58  /* a limit: how much of it, and until when */
#define INFO_TRACKS 6    /* that are seen at a time */

typedef enum { INFO_NONE, INFO_WEATHER, INFO_USAGE, INFO_MUSIC } InfoKind;

/* What an island has no room for, over it while the pointer is there */
static struct {
    InfoKind    kind;      /* the one that shows, or that will */
    InfoKind    over;      /* the island under the pointer */
    ObWindowId  win;       /* 0 when it isn't shown */
    Rect        area;      /* on the screen, without the shadow */
    gint        margin;
    gint        buttons_y, tracks_y, tracks;   /* the music's, in the card */
    guint       first;     /* of the tracks that are seen */
    gint        hover;     /* a track, or HIT_PREV and on, or -1 */
    guint       open_id, close_id, live_id;
} I = { .hover = -1 };

/* A line in w pixels from x, its middle at y */
static void info_text(cairo_t *cr, const gchar *str, gdouble px,
                      PangoWeight weight, PangoAlignment align, gdouble x,
                      gdouble y, gdouble w, gdouble alpha)
{
    PangoLayout *l = text(cr, str, px, weight);
    PangoRectangle lg;

    pango_layout_set_single_paragraph_mode(l, TRUE);
    pango_layout_set_width(l, w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(l, align);
    pango_layout_get_pixel_extents(l, NULL, &lg);
    set_rgb(cr, S.m->ink, alpha);
    cairo_move_to(cr, x, y - lg.height / 2.0);
    shelf_show_text(cr, l);
    g_object_unref(l);
}

static void info_rule(cairo_t *cr, gint y)
{
    cairo_rectangle(cr, INFO_PAD, y + INFO_GAP / 2, INFO_IN, 1);
    set_rgb(cr, S.m->divider, S.m->divider_a);
    cairo_fill(cr);
}

/* The weather's card. Without cr, only its height; the days are fewer when
   they don't fit. */
static gint info_weather(cairo_t *cr, const WeatherDetails *w, gint max_h)
{
    const gint facts = (w->n_facts + 1) / 2 * INFO_FACT_H;
    gint y = INFO_PAD, days = w->n_days;
    gint i;

    if (cr) {
        gchar *temp = feed_line(&S.weather, 0);
        gchar *sky = feed_line(&S.weather, 1);
        const gint tw = MIN(text_width(cr, temp, 32, PANGO_WEIGHT_SEMIBOLD),
                            INFO_IN / 2);
        info_text(cr, temp, 32, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT,
                  INFO_PAD, y + INFO_NOW_H / 2 - 4, tw + 1, 1);
        info_text(cr, sky, 15, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT,
                  INFO_PAD + tw + 12, y + INFO_NOW_H / 2 - 2,
                  INFO_IN - tw - 12, 0.75);
        g_free(temp);
        g_free(sky);
    }
    y += INFO_NOW_H;
    for (i = 0; cr && i < (gint)w->n_facts; ++i) {
        const gdouble cw = (INFO_IN - 20) / 2.0;
        const gdouble x = INFO_PAD + i % 2 * (cw + 20);
        const gdouble cy = y + i / 2 * INFO_FACT_H + INFO_FACT_H / 2.0;
        const gint vw = MIN(text_width(cr, w->facts[i].value, 13,
                                       PANGO_WEIGHT_SEMIBOLD), cw * 0.6);
        info_text(cr, w->facts[i].name, 13, PANGO_WEIGHT_NORMAL,
                  PANGO_ALIGN_LEFT, x, cy, cw - vw - 6, 0.62);
        info_text(cr, w->facts[i].value, 13, PANGO_WEIGHT_SEMIBOLD,
                  PANGO_ALIGN_RIGHT, x + cw - vw - 1, cy, vw + 1, 1);
    }
    y += facts;
    if (w->n_hours) {
        if (cr) info_rule(cr, y);
        y += INFO_GAP;
        for (i = 0; cr && i < (gint)w->n_hours; ++i) {
            const gdouble cw = INFO_IN / (gdouble)w->n_hours;
            const gdouble x = INFO_PAD + i * cw;
            info_text(cr, w->hours[i].name, DATE_PX, PANGO_WEIGHT_MEDIUM,
                      PANGO_ALIGN_CENTER, x, y + 10, cw, 0.62);
            glyph_weather(cr, w->hours[i].glyph, x + cw / 2, y + 31,
                          S.m->ink);
            info_text(cr, w->hours[i].temp, 13, PANGO_WEIGHT_SEMIBOLD,
                      PANGO_ALIGN_CENTER, x, y + 52, cw, 1);
        }
        y += INFO_HOUR_H;
    }
    max_h -= y + INFO_PAD + (w->foot ? INFO_FACT_H + INFO_GAP : 0) + INFO_GAP;
    days = CLAMP(max_h / INFO_ROW_H, 0, days);
    if (days) {
        if (cr) info_rule(cr, y);
        y += INFO_GAP;
        for (i = 0; cr && i < days; ++i) {
            const WeatherDay *d = &w->days[i];
            const gdouble cy = y + i * INFO_ROW_H + INFO_ROW_H / 2.0;
            info_text(cr, d->name, 13, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT,
                      INFO_PAD, cy, 84, 1);
            glyph_weather(cr, d->glyph, INFO_PAD + 104, cy, S.m->ink);
            info_text(cr, d->rain, 12, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_RIGHT,
                      INFO_PAD + 122, cy, 48, 0.62);
            info_text(cr, d->low, 13, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_RIGHT,
                      INFO_PAD + INFO_IN - 108, cy, 48, 0.62);
            info_text(cr, d->high, 13, PANGO_WEIGHT_SEMIBOLD,
                      PANGO_ALIGN_RIGHT, INFO_PAD + INFO_IN - 52, cy, 52, 1);
        }
        y += days * INFO_ROW_H;
    }
    if (w->foot) {
        if (cr) {
            info_rule(cr, y);
            info_text(cr, w->foot, 12, PANGO_WEIGHT_NORMAL,
                      PANGO_ALIGN_CENTER, INFO_PAD,
                      y + INFO_GAP + INFO_FACT_H / 2.0, INFO_IN, 0.62);
        }
        y += INFO_GAP + INFO_FACT_H;
    }
    return y + INFO_PAD;
}

static gchar *info_time(gint64 us)
{
    const gint s = MIN(us / 1000000, 359999);

    return s >= 3600 ?
        g_strdup_printf("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) :
        g_strdup_printf("%d:%02d", s / 60, s % 60);
}

/* What the player says, if it is of what the island shows: it may be a moment
   behind */
static const MprisNow *info_player(void)
{
    const MprisNow *n = mpris_now();
    gchar *title = feed_line(&S.media, 1);
    const gboolean same = n && !strcmp(n->title, title);

    g_free(title);
    return same ? n : NULL;
}

/* The music's card, as the weather's: the tracks are fewer */
static gint info_music(cairo_t *cr, gint max_h)
{
    const MprisNow *n = info_player();
    const gint64 at = n ? mpris_position() : -1;
    const guint tracks = n ? n->next->len : 0;
    gint y = INFO_PAD;
    guint i;

    if (cr) {
        gchar *title = feed_line(&S.media, 1);
        gchar *artist = feed_line(&S.media, 2);
        cairo_surface_t *ic = icon_scaled(S.art, INFO_ART, INFO_ART, TRUE);
        const gint x = INFO_PAD + INFO_ART + 14, w = INFO_W - INFO_PAD - x;
        const gboolean album = n && *n->album;
        Back b;

        if (ic) b = back_begin(cr, INFO_PAD, y, INFO_ART, INFO_ART, S.m->ink);
        cairo_save(cr);
        rrect(cr, INFO_PAD, y, INFO_ART, INFO_ART, 10);
        cairo_clip(cr);
        if (ic) cairo_set_source_surface(cr, ic, INFO_PAD, y);
        else set_rgb(cr, S.m->ink, 0.14);
        cairo_paint(cr);
        cairo_restore(cr);
        if (ic) back(cr, b);
        info_text(cr, title, 16, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_LEFT, x,
                  y + (album ? 14 : 24), w, 1);
        info_text(cr, artist, 13, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_LEFT, x,
                  y + (album ? 37 : 48), w, 0.75);
        if (album)
            info_text(cr, n->album, 12, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_LEFT,
                      x, y + 57, w, 0.55);
        g_free(title);
        g_free(artist);
    }
    y += INFO_ART + 6;
    if (at >= 0 && n->length > 0) {
        if (cr) {
            const gdouble bx = INFO_PAD + 46, bw = INFO_IN - 92;
            const gdouble cy = y + INFO_BAR_H / 2.0;
            gchar *t = info_time(at);
            Back b;

            info_text(cr, t, DATE_PX, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT,
                      INFO_PAD, cy, 44, 0.62);
            g_free(t);
            t = info_time(n->length);
            info_text(cr, t, DATE_PX, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_RIGHT,
                      INFO_PAD + INFO_IN - 44, cy, 44, 0.62);
            g_free(t);
            b = back_begin(cr, bx, cy - 2, bw, 4, S.m->ink);
            rrect(cr, bx, cy - 2, bw, 4, 2);
            set_rgb(cr, S.m->ink, 0.16);
            cairo_fill(cr);
            rrect(cr, bx, cy - 2, MAX(4, bw * at / n->length), 4, 2);
            set_rgb(cr, S.m->accent, 1);
            cairo_fill(cr);
            back(cr, b);
        }
        y += INFO_BAR_H;
    }
    y += 4;
    I.buttons_y = y;
    for (i = 0; cr && i < 3; ++i) {
        const gdouble cx = INFO_W / 2.0 + ((gint)i - 1) * (BTN + 14);
        const gdouble cy = y + BTN / 2.0;
        cairo_arc(cr, cx, cy, BTN / 2.0, 0, 2 * G_PI);
        set_rgb(cr, S.m->ink, (i == 1 ? 0.18 : 0.09) +
                (I.hover == HIT_PREV - (gint)i ? 0.10 : 0));
        cairo_fill(cr);
        if (i == 0) glyph_prev(cr, cx, cy, S.m->ink);
        else if (i == 1) (media_playing() ? glyph_pause : glyph_play)
                             (cr, cx, cy, S.m->ink);
        else glyph_next(cr, cx, cy, S.m->ink);
    }
    y += BTN;
    I.tracks = CLAMP((max_h - y - 2 * INFO_GAP - INFO_FACT_H) / INFO_ROW_H, 0,
                     (gint)MIN(tracks, INFO_TRACKS));
    I.first = MIN(I.first, tracks - I.tracks);
    if (I.tracks) {
        if (cr) {
            info_rule(cr, y + 2);
            info_text(cr, n->shuffle ? _("Playlist") : _("Up next"), 12,
                      PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, INFO_PAD,
                      y + INFO_GAP + INFO_FACT_H / 2.0 + 2, INFO_IN, 0.62);
        }
        y += INFO_GAP + INFO_FACT_H + 2;
        I.tracks_y = y;
        for (i = 0; cr && (gint)i < I.tracks; ++i) {
            const MprisTrack *t = g_ptr_array_index(n->next, I.first + i);
            const gdouble ry = y + (gint)i * INFO_ROW_H;
            gdouble tw;
            if (I.hover == (gint)i) {
                rrect(cr, INFO_PAD - 8, ry, INFO_IN + 16, INFO_ROW_H, 7);
                set_rgb(cr, S.m->hover, S.m->hover_a);
                cairo_fill(cr);
            }
            tw = MIN(text_width(cr, t->title, 13, PANGO_WEIGHT_MEDIUM) + 1,
                     INFO_IN * (*t->artist ? 0.65 : 1));
            info_text(cr, t->title, 13, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT,
                      INFO_PAD, ry + INFO_ROW_H / 2.0, tw, 1);
            info_text(cr, t->artist, 12, PANGO_WEIGHT_NORMAL,
                      PANGO_ALIGN_LEFT, INFO_PAD + tw + 8,
                      ry + INFO_ROW_H / 2.0, INFO_IN - tw - 8, 0.55);
        }
        y += I.tracks * INFO_ROW_H;
        return y + INFO_PAD - 6;
    }
    return y + INFO_PAD;
}

/* The usage's card: the limits as bars, with the hour they start again */
static gint info_usage(cairo_t *cr)
{
    const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
    gint y = INFO_PAD, i;
    Gauge g[GAUGES];
    gint64 told;
    const gint n = gauges(g, &told);

    if (cr)
        info_text(cr, _("Claude usage"), 15, PANGO_WEIGHT_SEMIBOLD,
                  PANGO_ALIGN_LEFT, INFO_PAD, y + 10, INFO_IN, 1);
    y += 28;
    for (i = 0; i < n; ++i, y += INFO_LIMIT_H) {
        gchar *name, *used, *again;
        Back b;

        if (!cr) continue;
        name = g_strdup_printf(_("%s limit"), g[i].label);
        used = g_strdup_printf("%.0f%%", g[i].used);
        info_text(cr, name, 13, PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT,
                  INFO_PAD, y + 12, INFO_IN - 60, 1);
        info_text(cr, used, 13, PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_RIGHT,
                  INFO_PAD + INFO_IN - 56, y + 12, 56, 1);
        b = back_begin(cr, INFO_PAD, y + 24, INFO_IN, 6, S.m->ink);
        rrect(cr, INFO_PAD, y + 24, INFO_IN, 6, 3);
        set_rgb(cr, S.m->ink, 0.16);
        cairo_fill(cr);
        if (g[i].used > 0) {
            rrect(cr, INFO_PAD, y + 24, MAX(6, INFO_IN * g[i].used / 100), 6,
                  3);
            set_rgb(cr, gauge_colour(S.m, g[i].used), 1);
            cairo_fill(cr);
        }
        back(cr, b);
        if (g[i].again) {
            GDateTime *t = g_date_time_new_from_unix_local(g[i].again);
            gchar *at = t ? g_date_time_format(t, _("%a %-d %b, %H:%M")) :
                g_strdup("");

            again = g_strdup_printf(_("Starts again %s, in %s"), at,
                                    g[i].left);
            g_free(at);
            if (t) g_date_time_unref(t);
        } else
            again = g_strdup(_("It started again"));
        info_text(cr, again, 12, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_LEFT,
                  INFO_PAD, y + 41, INFO_IN, 0.62);
        g_free(name);
        g_free(used);
        g_free(again);
    }
    if (cr) {
        gchar *ago = told < 60 ? g_strdup(_("Told just now")) : NULL;

        if (!ago) {
            /* time_left() rounds up */
            gchar *t = time_left(told / 60 * 60);
            ago = told > now / 2 ? g_strdup("") :
                g_strdup_printf(_("Told %s ago"), t);
            g_free(t);
        }
        info_text(cr, ago, DATE_PX, PANGO_WEIGHT_NORMAL, PANGO_ALIGN_LEFT,
                  INFO_PAD, y + 6, INFO_IN, 0.5);
        g_free(ago);
    }
    gauges_free(g, n);
    return y + 14 + INFO_PAD - 4;
}

static void info_stop(guint *id)
{
    if (*id) g_source_remove(*id);
    *id = 0;
}

static void info_close(void)
{
    info_stop(&I.open_id);
    info_stop(&I.close_id);
    info_stop(&I.live_id);
    mpris_close();
    if (I.win) ob_backend->canvas_free(I.win);
    I.win = 0;
    I.kind = INFO_NONE;
    I.hover = -1;
    I.first = 0;
}

/* The island it is about: its middle and its width, both 0 without it */
static void info_island(InfoKind kind, gint *x, gint *w)
{
    *x = *w = 0;
    if (kind == INFO_WEATHER && S.weather_w) {
        *x = S.weather_x;
        *w = S.weather_w;
    } else if (kind == INFO_USAGE && S.usage_w) {
        *x = S.usage_x;
        *w = S.usage_w;
    } else if (kind == INFO_MUSIC && S.media_w) {
        *x = S.media_x;
        *w = S.media_w;
    }
}

/* The island at x, y of the shelf that has a card */
static InfoKind info_at(gint x, gint y)
{
    InfoKind k;

    if (y < S.island_y || y >= S.island_y + ISLAND_H) return INFO_NONE;
    for (k = INFO_WEATHER; k <= INFO_MUSIC; ++k) {
        gint ix, iw;
        info_island(k, &ix, &iw);
        if (iw && x >= ix && x < ix + iw) return k;
    }
    return INFO_NONE;
}

/* Draw it as it is now, over its island. FALSE when there is nothing to
   show. */
static gboolean info_show(void)
{
    const Rect *mon =
        screen_physical_area_monitor(screen_monitor_primary(FALSE));
    const gint bottom = S.wy + S.island_y - 8, max_h = bottom - mon->y - 8;
    WeatherDetails *w = NULL;
    gint ix, iw, ww, wh;
    cairo_surface_t *dst;
    cairo_t *cr;
    ObImage img;
    Rect r;

    info_island(I.kind, &ix, &iw);
    if (!S.ready || !S.shown || !iw) return FALSE;
    if (I.kind == INFO_WEATHER && !(w = weather_details(S.weather.out)))
        return FALSE;

    if (!I.win) {
        I.win = (ObWindowId)ob_backend->canvas_new(
            OB_CANVAS_POPUP, OB_SURFACE_NONE, OB_CANVAS_INPUT_PRESS |
            OB_CANVAS_INPUT_MOTION | OB_CANVAS_INPUT_CROSSING |
            OB_CANVAS_ALPHA);
        I.margin = ob_backend->canvas_has_alpha(I.win) ? CARD_SHADOW : 0;
    }
    I.area.width = INFO_W;
    I.area.height = w ? info_weather(NULL, w, max_h) :
        I.kind == INFO_USAGE ? info_usage(NULL) :
        info_music(NULL, max_h);
    I.area.x = CLAMP(S.wx + ix + iw / 2 - INFO_W / 2, mon->x + 8,
                     MAX(mon->x + 8, mon->x + mon->width - 8 - INFO_W));
    I.area.y = bottom - I.area.height;
    ww = I.area.width + 2 * I.margin;
    wh = I.area.height + 2 * I.margin;
    paint_place(I.win, I.area.x - I.margin, I.area.y - I.margin, ww, wh);
    RECT_SET(r, I.margin, I.margin, I.area.width, I.area.height);
    ob_backend->canvas_set_input(I.win, &r, 1);

    dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ww, wh);
    cr = cairo_create(dst);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    card_back(cr, I.win, I.margin, I.area.width, I.area.height);
    cairo_translate(cr, I.margin, I.margin);
    if (w) info_weather(cr, w, max_h);
    else if (I.kind == INFO_USAGE) info_usage(cr);
    else info_music(cr, max_h);
    cairo_destroy(cr);
    weather_details_free(w);
    cairo_surface_flush(dst);
    img.data = (const guint32*)cairo_image_surface_get_data(dst);
    img.width = ww;
    img.height = wh;
    img.stride = cairo_image_surface_get_stride(dst);
    ob_backend->canvas_present(I.win, &img, NULL);
    cairo_surface_destroy(dst);
    ob_backend->canvas_show(I.win, TRUE);
    ob_backend->flush(FALSE);
    return TRUE;
}

/* The player told something */
static void info_changed(void)
{
    if (!I.win || I.kind != INFO_MUSIC) return;
    /* it plays another already: the island does not wait to know */
    if (mpris_now() && !info_player()) refresh_feed(&S.media);
    if (!info_show()) info_close();
}

/* The card is of what the island says */
static void info_ask(void)
{
    /* without a bus, GLib would wait for one to start */
    if (I.kind == INFO_MUSIC && tray_have_bus()) {
        gchar *title = feed_line(&S.media, 1);
        mpris_open(title, info_changed);
        g_free(title);
    }
}

static gboolean info_live(gpointer data)
{
    gint x, y;

    (void)data;
    /* should the pointer have left unseen */
    if (!I.close_id && I.over != I.kind &&
        (!ob_backend->pointer_position(&x, &y) ||
         !RECT_CONTAINS(I.area, x, y)))
    {
        I.live_id = 0;
        info_close();
        return FALSE;
    }
    info_ask();
    if (info_show()) return TRUE;
    I.live_id = 0;
    info_close();
    return FALSE;
}

static gboolean info_open(gpointer data)
{
    (void)data;
    I.open_id = 0;
    I.hover = -1;
    I.first = 0;
    if (I.kind != INFO_MUSIC) mpris_close();
    if (!info_show()) { info_close(); return FALSE; }
    info_ask();
    if (!I.live_id) I.live_id = g_timeout_add(INFO_MS, info_live, NULL);
    return FALSE;
}

static gboolean info_leave(gpointer data)
{
    (void)data;
    I.close_id = 0;
    info_close();
    return FALSE;
}

/* The pointer is on this island of the shelf, or on none */
static void info_hover(InfoKind kind)
{
    /* one that closed by itself opens again */
    if (kind == I.over && (kind == INFO_NONE || I.win || I.open_id)) return;
    I.over = kind;
    info_stop(&I.open_id);
    if (!config_shelf_previews || kind == INFO_NONE) {
        if (I.win && !I.close_id)
            I.close_id = g_timeout_add(CLOSE_MS, info_leave, NULL);
        return;
    }
    info_stop(&I.close_id);
    if (I.win && I.kind == kind) return;
    I.kind = kind;
    /* at once from one to the other */
    if (I.win) info_open(NULL);
    else I.open_id = g_timeout_add(OPEN_MS, info_open, NULL);
}

static void info_input(const ObInputEvent *e)
{
    const gint x = e->x - I.margin, y = e->y - I.margin;
    gint i, n = -1;

    if (I.kind == INFO_MUSIC) {
        for (i = 0; i < 3; ++i) {
            const gint bx = INFO_W / 2 + (i - 1) * (BTN + 14) - BTN / 2;
            if (x >= bx && x < bx + BTN && y >= I.buttons_y &&
                y < I.buttons_y + BTN) n = HIT_PREV - i;
        }
        if (I.tracks && x >= INFO_PAD - 8 && x < INFO_W - INFO_PAD + 8 &&
            y >= I.tracks_y && y < I.tracks_y + I.tracks * INFO_ROW_H)
            n = (y - I.tracks_y) / INFO_ROW_H;
    }
    switch (e->type) {
    case OB_INPUT_LEAVE:
        n = -1;
        if (!I.close_id)
            I.close_id = g_timeout_add(CLOSE_MS, info_leave, NULL);
        break;
    case OB_INPUT_ENTER:
    case OB_INPUT_MOTION:
        info_stop(&I.close_id);
        break;
    case OB_INPUT_BUTTON_PRESS:
        if (e->button == 1 && n >= 0) mpris_play(I.first + n);
        else if (e->button == 1 && n <= HIT_PREV) media_button(n);
        else if (e->button == 4 && I.first) { --I.first; info_changed(); }
        else if (e->button == 5) { ++I.first; info_changed(); }
        return;
    default:
        break;
    }
    if (n != I.hover) { I.hover = n; info_changed(); }
}

static gint hit(gint x, gint y);

/* ---- the panels ----------------------------------------------------------- */

/* What opens over a glyph of the status island and stays while it is used.
   There is one window for all of them: one is open at a time. */
typedef struct {
    gboolean (*available)(void);
    gdouble  (*anchor)(void);        /* the middle of its glyph */
    void     (*opening)(void);
    void     (*layout)(gint max_h, gint *w, gint *h);
    gint     (*row_at)(gint y);      /* or -1 */
    void     (*draw)(cairo_t *cr, const Material *m);
    /* the wheel comes from anywhere, the buttons only from inside; row is -1
       when it is on none */
    void     (*wheel)(const ObInputEvent *e, gint row, gint dir);
    void     (*press)(const ObInputEvent *e, gint row);
    gboolean (*motion)(const ObInputEvent *e);      /* TRUE: it is held */
    void     (*release)(const ObInputEvent *e);
    gboolean (*key)(const ObInputEvent *e);         /* TRUE: it was for it */
    void     (*closed)(void);
} PanelKind;

static struct {
    const PanelKind *kind;
    ObWindowId win;        /* 0 when none is open */
    Rect       area;       /* on the screen, without the shadow */
    gint       margin;
    gint       hover;      /* a row, or -1 */
    guint      grab_id;
    cairo_surface_t *back; /* the empty panel */
} PN = { .hover = -1 };

static cairo_surface_t *panel_back(gint ww, gint wh)
{
    const gint s = PN.margin, w = PN.area.width, h = PN.area.height;
    cairo_t *cr;

    if (PN.back && cairo_image_surface_get_width(PN.back) == ww &&
        cairo_image_surface_get_height(PN.back) == wh) return PN.back;
    if (PN.back) cairo_surface_destroy(PN.back);
    PN.back = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ww, wh);
    cr = cairo_create(PN.back);
    card_back(cr, PN.win, s, w, h);
    cairo_destroy(cr);
    return PN.back;
}

static void panel_paint(void)
{
    const gint ww = PN.area.width + 2 * PN.margin;
    const gint wh = PN.area.height + 2 * PN.margin;
    cairo_surface_t *dst;
    cairo_t *cr;
    ObImage img;

    /* what was just set may have found the shelf under a fullscreen window,
       which closes it */
    if (!PN.win) return;
    dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ww, wh);
    cr = cairo_create(dst);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    cairo_set_source_surface(cr, panel_back(ww, wh), 0, 0);
    cairo_paint(cr);
    cairo_translate(cr, PN.margin, PN.margin);
    PN.kind->draw(cr, S.m);
    cairo_destroy(cr);
    cairo_surface_flush(dst);
    img.data = (const guint32*)cairo_image_surface_get_data(dst);
    img.width = ww;
    img.height = wh;
    img.stride = cairo_image_surface_get_stride(dst);
    ob_backend->canvas_present(PN.win, &img, NULL);
    cairo_surface_destroy(dst);
    ob_backend->flush(FALSE);
}

/* Lay it out for what there is now, over its glyph */
static void panel_place(void)
{
    const Rect *mon =
        screen_physical_area_monitor(screen_monitor_primary(FALSE));
    const gint bottom = S.wy + S.island_y - MENU_GAP;
    gint w;
    Rect r;

    PN.kind->layout(bottom - mon->y - 8, &w, &PN.area.height);
    PN.area.width = w;
    PN.area.x = CLAMP(S.wx + (gint)PN.kind->anchor() - w / 2, mon->x + 8,
                     MAX(mon->x + 8, mon->x + mon->width - 8 - w));
    PN.area.y = bottom - PN.area.height;
    paint_place(PN.win, PN.area.x - PN.margin, PN.area.y - PN.margin,
                PN.area.width + 2 * PN.margin, PN.area.height + 2 * PN.margin);
    RECT_SET(r, PN.margin, PN.margin, PN.area.width, PN.area.height);
    ob_backend->canvas_set_input(PN.win, &r, 1);
}

static void panel_close(void)
{
    const PanelKind *kind = PN.kind;
    gulong ignore;

    if (!PN.win) return;
    if (PN.grab_id) g_source_remove(PN.grab_id);
    PN.grab_id = 0;
    ungrab_pointer();
    if (grab_on_keyboard()) ungrab_keyboard();
    /* what was under it gets no focus for that */
    ignore = event_start_ignore_all_enters();
    ob_backend->canvas_free(PN.win);
    event_end_ignore_all_enters(ignore);
    if (PN.back) cairo_surface_destroy(PN.back);
    PN.back = NULL;
    PN.win = 0;
    PN.hover = -1;
    PN.kind = NULL;
    if (kind->closed) kind->closed();
}

static void panel_open(const PanelKind *kind)
{
    if (PN.win || !S.shown || !kind->available() || event_input_second())
        return;
    preview_close();
    info_close();
    menu_frame_hide_all();
    /* as the menus: every click comes here, and the ones outside close it */
    if (!grab_pointer(TRUE, FALSE, OB_CURSOR_POINTER)) return;
    if (!grab_keyboard()) { ungrab_pointer(); return; }

    PN.kind = kind;
    if (kind->opening) kind->opening();
    PN.win = (ObWindowId)ob_backend->canvas_new(
        OB_CANVAS_POPUP, OB_SURFACE_NONE, OB_CANVAS_INPUT_POINTER |
        OB_CANVAS_ALPHA);
    PN.margin = ob_backend->canvas_has_alpha(PN.win) ? CARD_SHADOW : 0;
    panel_place();
    panel_paint();
    ob_backend->canvas_show(PN.win, TRUE);
    ob_backend->flush(FALSE);
}

/* What this kind of panel shows is other than it was */
static void panel_update(const PanelKind *kind)
{
    if (!PN.win || PN.kind != kind) return;
    if (!kind->available()) { panel_close(); return; }
    panel_place();
    panel_paint();
}

/* The glyph it is over, or its monitor, may be elsewhere now */
static void panel_follow(void)
{
    const Rect was = PN.area;

    if (!PN.win) return;
    if (!PN.kind->available()) { panel_close(); return; }
    panel_place();
    if (!RECT_EQUAL(was, PN.area)) panel_paint();
}

/* The keys that leave the panel open: the volume's, the players' and the
   brightness's */
static gboolean sound_key(guint32 sym)
{
    switch (sym) {
    case XKB_KEY_XF86AudioRaiseVolume:
    case XKB_KEY_XF86AudioLowerVolume:
    case XKB_KEY_XF86AudioMute:
    case XKB_KEY_XF86AudioMicMute:
    case XKB_KEY_XF86AudioPlay:
    case XKB_KEY_XF86AudioPause:
    case XKB_KEY_XF86AudioStop:
    case XKB_KEY_XF86AudioNext:
    case XKB_KEY_XF86AudioPrev:
    case XKB_KEY_XF86MonBrightnessUp:
    case XKB_KEY_XF86MonBrightnessDown:
        return TRUE;
    default:
        return FALSE;
    }
}

/* The command of a key takes the keyboard from the panel */
static gboolean panel_grab_again(gpointer data)
{
    PN.grab_id = 0;
    if (!grab_on_keyboard() && !grab_keyboard()) panel_close();
    return FALSE;
}

/* FALSE when it is for others too */
static gboolean panel_input(const ObInputEvent *e)
{
    const gboolean inside = RECT_CONTAINS(PN.area, e->root_x, e->root_y);
    const gint row = inside ? PN.kind->row_at(e->root_y - PN.area.y) : -1;

    switch (e->type) {
    case OB_INPUT_MOTION:
        if (PN.kind->motion && PN.kind->motion(e)) return TRUE;
        if (row != PN.hover) { PN.hover = row; panel_paint(); }
        return TRUE;
    case OB_INPUT_BUTTON_PRESS:
        if (e->button == 4 || e->button == 5) {
            if (PN.kind->wheel) PN.kind->wheel(e, row, e->button == 4 ? 1 : -1);
        } else if (!inside)
            panel_close();
        else if (e->button == 1 && row >= 0)
            PN.kind->press(e, row);
        return TRUE;
    case OB_INPUT_BUTTON_RELEASE:
        if (e->button == 1 && PN.kind->release) PN.kind->release(e);
        return TRUE;
    case OB_INPUT_KEY_PRESS:
        if (PN.kind->key && PN.kind->key(e)) return TRUE;
        if (e->keysym == XKB_KEY_Escape) { panel_close(); return TRUE; }
        if (e->key_mod) return TRUE;
        /* any other may start what needs the pointer and the keyboard */
        if (!sound_key(e->keysym)) panel_close();
        else if (!PN.grab_id)
            PN.grab_id = g_idle_add(panel_grab_again, NULL);
        return FALSE;
    case OB_INPUT_LEAVE:
    case OB_INPUT_ENTER:
        return e->over == (guintptr)PN.win;
    default:
        return FALSE;
    }
}

/* ---- the volume's panel --------------------------------------------------- */

static struct {
    VolumeRow  rows[VOLUME_ROWS_MAX];
    gint       n;
    gint       drag;       /* the kind whose slider is held, or -1 */
    gchar     *drag_name;  /* and its device */
    gint       band;       /* the equalizer's that is held, or -1 */
    gint       clicked;    /* the last one that was clicked, where and when */
    gint       clicked_y;
    gint64     clicked_at;
    gboolean   settings;   /* there is a program for them */
    guint      graph_id;   /* while the graph is there */
    gint64     graph_at;
} V = { .drag = -1, .band = -1, .clicked = -1 };

static void panel_switch(cairo_t *cr, const Material *m, gdouble right,
                         gdouble cy, gboolean on);

/* One of several in a row */
static void equalizer_button(cairo_t *cr, const VolumeRow *r,
                             const Material *m, gint x, gint w,
                             const gchar *text, gboolean on)
{
    rrect(cr, x + 3, r->y + 4, w - 6, r->h - 8, 8);
    if (on) set_rgb(cr, m->accent, 1);
    else set_rgb(cr, m->ink, 0.1);
    cairo_fill(cr);
    menu_text(cr, text, ob_rr_theme->menu_font, RR_JUSTIFY_CENTER, x + 5, r->y,
              w - 10, r->h, on ? m->body : m->ink, 1);
}

static void equalizer_effects(cairo_t *cr, const VolumeRow *r,
                              const Material *m)
{
    const EqSettings *s = equalizer_settings();
    gint i;

    for (i = r->n * VOLUME_EFFECT_ROW;
         i < (r->n + 1) * VOLUME_EFFECT_ROW && i < VOLUME_EFFECTS; ++i) {
        gchar *t = NULL;
        const gchar *name = NULL;
        gboolean on = FALSE;

        switch ((VolumeEffect)i) {
        case VOLUME_EFFECT_HIGH:
            name = _("High pass");
            if ((on = s->high))
                name = t = g_strdup_printf(_("High %d"), s->high_hz);
            break;
        case VOLUME_EFFECT_LOW:
            name = _("Low pass");
            if ((on = s->low))
                name = t = g_strdup_printf(_("Low %dk"), s->low_hz / 1000);
            break;
        case VOLUME_EFFECT_WIDE:
            name = _("Stereo+");
            on = s->space == EQ_SPACE_WIDE;
            break;
        case VOLUME_EFFECT_MONO:
            name = _("Mono");
            on = s->space == EQ_SPACE_MONO;
            break;
        case VOLUME_EFFECT_PHONES:
            name = _("Headphones");
            on = s->space == EQ_SPACE_PHONES;
            break;
        case VOLUME_EFFECT_COMPARE:
            name = _("Compare");
            on = equalizer_comparing();
            break;
        case VOLUME_EFFECTS:
            break;
        }
        equalizer_button(cr, r, m, volume_effect_x(i), VOLUME_EFFECT_W, name,
                         on);
        g_free(t);
    }
}

#define GRAPH_DB 18.0   /* the curve's, up and down */

/* What comes in, what goes out, and the curve between them, over the sliders'
   columns */
static void equalizer_graph(cairo_t *cr, const VolumeRow *r, const Material *m)
{
    const gint band = volume_band_x(1) - volume_band_x(0);
    const gdouble col = (gdouble)band / SPECTRUM_PER_BAND;
    const gdouble x = volume_band_x(0) - band / 2.0, w = band * EQ_BANDS;
    const gdouble top = r->y + 4, h = r->h - 10, middle = top + h / 2;
    const gdouble *before = spectrum_before(), *after = spectrum_after();
    const EqSettings *s = equalizer_settings();
    const gdouble lowered = equalizer_lowered();
    gint i, k;

    cairo_save(cr);
    rrect(cr, x, top, w, h, 8);
    set_rgb(cr, m->ink, 0.06);
    cairo_fill_preserve(cr);
    cairo_clip(cr);
    for (k = 0; k < 2; ++k) {
        const gdouble *v = k ? after : before;
        for (i = 0; i < SPECTRUM_COLUMNS; ++i)
            if (v[i] > 0)
                cairo_rectangle(cr, x + i * col + 0.5, top + h * (1 - v[i]),
                                col - 1, h * v[i]);
        set_rgb(cr, k ? m->accent : m->ink, k ? 0.6 : 0.28);
        cairo_fill(cr);
    }
    cairo_rectangle(cr, x, floor(middle), w, 1);
    set_rgb(cr, m->divider, m->divider_a);
    cairo_fill(cr);
    cairo_new_path(cr);
    for (i = 0; i <= w / 2; ++i) {
        const gdouble db = equalizer_comparing() ? 0 :
            eq_response(s, spectrum_hz(2.0 * i / band)) - lowered;
        cairo_line_to(cr, x + 2 * i, middle - h / 2 *
                      CLAMP(db / GRAPH_DB, -1.1, 1.1));
    }
    cairo_set_line_width(cr, 1.5);
    set_rgb(cr, m->ink, 0.85);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void equalizer_presets(cairo_t *cr, const VolumeRow *r,
                              const Material *m)
{
    const gint chosen = eq_preset_of(equalizer_gains());
    gint i;

    for (i = 0; i < EQ_PRESETS; ++i)
        equalizer_button(cr, r, m, VOLUME_PANEL_PAD + i * VOLUME_PRESET_W,
                         VOLUME_PRESET_W, _(eq_presets[i].name), i == chosen);
}

static void equalizer_bands(cairo_t *cr, const VolumeRow *r, const Material *m)
{
    const gint *gains = equalizer_gains();
    const gint top = volume_band_y(r, EQ_MAX), zero = volume_band_y(r, 0);
    const gint end = volume_band_y(r, -EQ_MAX);
    const gint half = volume_band_x(0) - VOLUME_PANEL_PAD;
    gint i;

    cairo_rectangle(cr, volume_band_x(0), zero, volume_band_x(EQ_BANDS - 1) -
                    volume_band_x(0), 1);
    set_rgb(cr, m->divider, m->divider_a);
    cairo_fill(cr);
    for (i = 0; i < EQ_BANDS; ++i) {
        const gint x = volume_band_x(i), y = volume_band_y(r, gains[i]);
        gchar *t = g_strdup_printf(gains[i] > 0 ? "+%d" : "%d", gains[i]);

        rrect(cr, x - 2, top, 4, end - top, 2);
        set_rgb(cr, m->ink, 0.2);
        cairo_fill(cr);
        if (gains[i]) {
            cairo_rectangle(cr, x - 2, MIN(y, zero), 4, ABS(y - zero));
            set_rgb(cr, m->accent, 1);
            cairo_fill(cr);
        }
        cairo_new_path(cr);
        cairo_arc(cr, x, y, V.band == i ? 7.5 : 6.5, 0, 2 * G_PI);
        set_rgb(cr, m->accent, 1);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 2);
        set_rgb(cr, m->body, 1);
        cairo_stroke(cr);
        menu_text(cr, t, ob_rr_theme->menu_font, RR_JUSTIFY_CENTER, x - half,
                  r->y, 2 * half, 18, m->ink, gains[i] ? 1 : 0.45);
        menu_text(cr, eq_band_label(i), ob_rr_theme->menu_font,
                  RR_JUSTIFY_CENTER, x - half, end + 5, 2 * half,
                  r->y + r->h - end - 5, m->ink, 0.62);
        g_free(t);
    }
}

static void volume_slider(cairo_t *cr, const VolumeRow *r, const Material *m)
{
    const ObAudioDevice *d = audio_default(r->kind);
    const gdouble cy = r->y + r->h / 2.0;
    const gint level = d ? d->volume : 0;
    const gboolean muted = d && d->muted;
    const gdouble end = VOLUME_SLIDER_X +
        VOLUME_SLIDER_W * MIN(level, 100) / 100.0;
    gchar *t = d ? g_strdup_printf("%d%%", level) : g_strdup("-");
    Back b;

    if (r->kind == OB_AUDIO_OUTPUT)
        glyph_volume(cr, VOLUME_PANEL_PAD + 9, cy - GLYPH / 2.0, m->ink, level,
                     muted);
    else
        glyph_mic(cr, VOLUME_PANEL_PAD + 9, cy - GLYPH / 2.0, m->ink, muted);
    b = back_begin(cr, VOLUME_SLIDER_X - 9, cy - 9, VOLUME_SLIDER_W + 18, 18,
                   m->ink);
    rrect(cr, VOLUME_SLIDER_X, cy - 2.5, VOLUME_SLIDER_W, 5, 2.5);
    set_rgb(cr, m->ink, 0.2);
    cairo_fill(cr);
    if (end - VOLUME_SLIDER_X >= 5) {
        rrect(cr, VOLUME_SLIDER_X, cy - 2.5, end - VOLUME_SLIDER_X, 5, 2.5);
        set_rgb(cr, m->accent, muted ? 0.4 : 1);
        cairo_fill(cr);
    }
    if (d) {
        cairo_new_path(cr);
        cairo_arc(cr, end, cy, V.drag == r->kind ? 8 : 7, 0, 2 * G_PI);
        set_rgb(cr, muted ? m->body : m->accent, 1);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 2);
        set_rgb(cr, muted ? m->ink : m->body, muted ? 0.5 : 1);
        cairo_stroke(cr);
    }
    back(cr, b);
    menu_text(cr, t, ob_rr_theme->menu_font, RR_JUSTIFY_RIGHT,
              VOLUME_SLIDER_X + VOLUME_SLIDER_W + 10, r->y,
              VOLUME_PANEL_W - VOLUME_PANEL_PAD - 8 - VOLUME_SLIDER_X -
              VOLUME_SLIDER_W - 10, r->h, m->ink, muted ? 0.5 : 1);
    g_free(t);
}

static void volume_draw(cairo_t *cr, const Material *m)
{
    const gint x = VOLUME_PANEL_PAD, w = VOLUME_PANEL_W - 2 * VOLUME_PANEL_PAD;
    const RrFont *font = ob_rr_theme->menu_font;
    gint i;

    for (i = 0; i < V.n; ++i) {
        const VolumeRow *r = &V.rows[i];
        const gdouble cy = r->y + r->h / 2.0;

        if (PN.hover == i && V.drag < 0 && (r->type == VOLUME_ROW_DEVICE ||
                                           r->type == VOLUME_ROW_SETTINGS)) {
            rrect(cr, x, r->y, w, r->h, 8);
            set_rgb(cr, m->hover, m->hover_a);
            cairo_fill(cr);
        }
        switch (r->type) {
        case VOLUME_ROW_TITLE:
            menu_text(cr, r->kind == OB_AUDIO_OUTPUT ? _("Output") :
                      _("Microphone"), font, RR_JUSTIFY_LEFT, x + 8, r->y,
                      w - 16, r->h, m->ink, 0.62);
            break;
        case VOLUME_ROW_SLIDER:
            volume_slider(cr, r, m);
            break;
        case VOLUME_ROW_DEVICE: {
            const ObAudioDevice *d = audio_nth(r->kind, r->n);
            const gboolean chosen = audio_chosen(r->kind) == r->n;
            if (!d) break;
            cairo_new_path(cr);
            cairo_arc(cr, x + 16, cy, 5.5, 0, 2 * G_PI);
            cairo_set_line_width(cr, 1.5);
            set_rgb(cr, chosen ? m->accent : m->ink, chosen ? 1 : 0.45);
            cairo_stroke(cr);
            if (chosen) {
                cairo_arc(cr, x + 16, cy, 3, 0, 2 * G_PI);
                cairo_fill(cr);
            }
            menu_text(cr, d->label, font, RR_JUSTIFY_LEFT, x + 32, r->y,
                      w - 40, r->h, m->ink, 1);
            break;
        }
        case VOLUME_ROW_NONE:
            menu_text(cr, r->kind == OB_AUDIO_OUTPUT ? _("No outputs") :
                      _("No microphones"), font, RR_JUSTIFY_LEFT, x + 8, r->y,
                      w - 16, r->h, m->ink, 0.62);
            break;
        case VOLUME_ROW_RULE:
            cairo_rectangle(cr, x + 8, floor(cy), w - 16, 1);
            set_rgb(cr, m->divider, m->divider_a);
            cairo_fill(cr);
            break;
        case VOLUME_ROW_SETTINGS:
            menu_text(cr, _("Sound settings..."), font, RR_JUSTIFY_LEFT, x + 8,
                      r->y, w - 16, r->h, m->ink, 1);
            break;
        case VOLUME_ROW_EQ:
            menu_text(cr, _("Equalizer"), font, RR_JUSTIFY_LEFT, x + 8, r->y,
                      w - 60, r->h, m->ink, 1);
            panel_switch(cr, m, x + w - 8, cy, equalizer_on());
            break;
        case VOLUME_ROW_PRESETS:
            equalizer_presets(cr, r, m);
            break;
        case VOLUME_ROW_BANDS:
            equalizer_bands(cr, r, m);
            break;
        case VOLUME_ROW_GRAPH:
            equalizer_graph(cr, r, m);
            break;
        case VOLUME_ROW_EFFECTS:
            equalizer_effects(cr, r, m);
            break;
        }
    }
}

static void volume_opening(void)
{
    gchar *settings = g_find_program_in_path("lumen-settings");

    V.settings = !!settings;
    g_free(settings);
}

#define GRAPH_MS 33

static gboolean graph_tick(gpointer data)
{
    const gint64 now = g_get_monotonic_time();
    const gboolean same = equalizer_comparing();
    EqSettings none;

    (void)data;
    eq_defaults(&none);
    /* compared, what goes out is what comes in */
    if (spectrum_update(same ? &none : equalizer_settings(),
                        same ? 0 : equalizer_lowered(),
                        (now - V.graph_at) / 1e6))
        panel_paint();
    V.graph_at = now;
    return TRUE;
}

/* The sound is listened to while the graph is there, and not more */
static void graph_show(gboolean show)
{
    if (show == !!V.graph_id) return;
    if (show) {
        spectrum_reset();
        V.graph_at = g_get_monotonic_time();
        V.graph_id = g_timeout_add(GRAPH_MS, graph_tick, NULL);
    } else {
        g_source_remove(V.graph_id);
        V.graph_id = 0;
    }
    audio_listen(show ? spectrum_feed : NULL);
}

static void volume_layout(gint max_h, gint *w, gint *h)
{
    const guint count[2] = { audio_count(OB_AUDIO_OUTPUT),
                             audio_count(OB_AUDIO_INPUT) };
    const gint chosen[2] = { audio_chosen(OB_AUDIO_OUTPUT),
                             audio_chosen(OB_AUDIO_INPUT) };
    gboolean graph = FALSE;
    gint i;

    V.n = volume_rows(V.rows, count, chosen, !equalizer_available() ?
                      VOLUME_EQ_NONE : equalizer_on() ? VOLUME_EQ_ON :
                      VOLUME_EQ_OFF, V.settings, max_h, h);
    *w = VOLUME_PANEL_W;
    if (PN.hover >= V.n) PN.hover = -1;
    for (i = 0; i < V.n; ++i) graph |= V.rows[i].type == VOLUME_ROW_GRAPH;
    graph_show(graph);
}

static gint volume_at(gint y)
{
    const VolumeRow *r = volume_row_at(V.rows, V.n, y);

    return r ? r - V.rows : -1;
}

static gdouble volume_anchor(void)
{
    return S.volume_x;
}

static void step_volume(ObAudioKind kind, gint by)
{
    const ObAudioDevice *d = audio_default(kind);
    gint to;

    if (d && (to = volume_step(d->volume, by)) != d->volume)
        audio_set_volume(kind, to);
}

static void slide_volume(gint root_x)
{
    const ObAudioDevice *d = audio_default(V.drag);
    const gint to = volume_slider_value(root_x - PN.area.x);

    /* the device went away: another one is not to jump to this level */
    if (!d || g_strcmp0(d->name, V.drag_name)) V.drag = -1;
    else if (to != d->volume) audio_set_volume(V.drag, to);
}

static void hold_output(void)
{
    g_free(V.drag_name);
    V.drag_name = g_strdup(audio_default(OB_AUDIO_OUTPUT)->name);
}

static void set_band(gint band, gint db)
{
    if (equalizer_gains()[band] == CLAMP(db, -EQ_MAX, EQ_MAX)) return;
    equalizer_set_gain(band, db);
    panel_paint();
}

static void slide_band(gint root_y)
{
    const ObAudioDevice *d = audio_default(OB_AUDIO_OUTPUT);
    gint i;

    /* as with the volume's: these are another output's now */
    if (d && equalizer_on() && !g_strcmp0(d->name, V.drag_name))
        for (i = 0; i < V.n; ++i)
            if (V.rows[i].type == VOLUME_ROW_BANDS) {
                set_band(V.band, volume_band_value(&V.rows[i],
                                                   root_y - PN.area.y));
                return;
            }
    V.band = -1;
}

#define DCLICK_NEAR 8      /* pixels, as for the windows (mouse.c) */

static void press_band(const ObInputEvent *e, const VolumeRow *r)
{
    const gint band = volume_band_at(e->root_x - PN.area.x);
    const gint y = e->root_y - PN.area.y;
    const gint64 now = g_get_monotonic_time();
    const gboolean twice = band == V.clicked &&
        ABS(e->root_y - V.clicked_y) < DCLICK_NEAR &&
        now - V.clicked_at < config_mouse_dclicktime * (gint64)1000;

    /* not on what is written over and under it */
    if (band < 0 || y < volume_band_y(r, EQ_MAX) - 6 ||
        y > volume_band_y(r, -EQ_MAX) + 6) return;
    V.clicked = twice ? -1 : band;
    V.clicked_y = e->root_y;
    V.clicked_at = now;
    if (twice) {
        set_band(band, 0);
        return;
    }
    V.band = band;
    hold_output();
    slide_band(e->root_y);
    panel_paint();
}

static void step_effect(VolumeEffect effect, gint dir)
{
    EqSettings s = *equalizer_settings();

    /* one that is off has no number to see */
    if (effect == VOLUME_EFFECT_HIGH && s.high)
        s.high_hz = eq_pass_step(TRUE, s.high_hz, dir);
    else if (effect == VOLUME_EFFECT_LOW && s.low)
        s.low_hz = eq_pass_step(FALSE, s.low_hz, dir);
    else return;
    equalizer_set(&s);
    panel_paint();
}

static void press_effect(VolumeEffect effect)
{
    static const EqSpace spaces[VOLUME_EFFECTS] = {
        [VOLUME_EFFECT_WIDE] = EQ_SPACE_WIDE,
        [VOLUME_EFFECT_MONO] = EQ_SPACE_MONO,
        [VOLUME_EFFECT_PHONES] = EQ_SPACE_PHONES
    };
    EqSettings s = *equalizer_settings();

    if (effect == VOLUME_EFFECT_COMPARE) {
        equalizer_compare(TRUE);
    } else {
        if (effect == VOLUME_EFFECT_HIGH) s.high = !s.high;
        else if (effect == VOLUME_EFFECT_LOW) s.low = !s.low;
        else s.space = s.space == spaces[effect] ? EQ_SPACE_NONE :
            spaces[effect];
        equalizer_set(&s);
    }
    panel_paint();
}

static void volume_wheel(const ObInputEvent *e, gint row, gint dir)
{
    if (row >= 0 && V.rows[row].type == VOLUME_ROW_BANDS) {
        const gint band = volume_band_at(e->root_x - PN.area.x);
        if (band >= 0) set_band(band, equalizer_gains()[band] + dir);
    } else if (row >= 0 && V.rows[row].type == VOLUME_ROW_EFFECTS) {
        const gint effect = volume_effect_at(&V.rows[row],
                                             e->root_x - PN.area.x);
        if (effect >= 0) step_effect(effect, dir);
    } else if (row >= 0 && V.rows[row].type <= VOLUME_ROW_DEVICE)
        step_volume(V.rows[row].kind, 5 * dir);
    else if (e->over == (guintptr)S.win && hit(e->x, e->y) == HIT_VOL)
        step_volume(OB_AUDIO_OUTPUT, 5 * dir);
}

static void volume_press(const ObInputEvent *e, gint row)
{
    const VolumeRow *r = &V.rows[row];

    if (r->type == VOLUME_ROW_SLIDER) {
        if (e->root_x - PN.area.x < VOLUME_SLIDER_X - 10) {
            audio_toggle_mute(r->kind);
        } else if (audio_default(r->kind)) {
            V.drag = r->kind;
            g_free(V.drag_name);
            V.drag_name = g_strdup(audio_default(r->kind)->name);
            slide_volume(e->root_x);
            panel_paint();
        }
    } else if (r->type == VOLUME_ROW_DEVICE) {
        audio_set_default(r->kind, r->n);
    } else if (r->type == VOLUME_ROW_SETTINGS) {
        panel_close();
        start_command("lumen-settings sound", run("lumen-settings sound"), TRUE);
    } else if (r->type == VOLUME_ROW_EQ) {
        equalizer_set_on(!equalizer_on());
        volume_panel_update();
    } else if (r->type == VOLUME_ROW_PRESETS) {
        const gint preset = volume_preset_at(e->root_x - PN.area.x);
        if (preset >= 0) equalizer_set_gains(eq_presets[preset].gains);
        panel_paint();
    } else if (r->type == VOLUME_ROW_BANDS) {
        press_band(e, r);
    } else if (r->type == VOLUME_ROW_EFFECTS) {
        const gint effect = volume_effect_at(r, e->root_x - PN.area.x);
        if (effect >= 0) press_effect(effect);
    }
}

static gboolean volume_motion(const ObInputEvent *e)
{
    if (V.band >= 0) {
        /* a drag is not the first half of a double click */
        if (ABS(e->root_y - V.clicked_y) >= DCLICK_NEAR) V.clicked = -1;
        slide_band(e->root_y);
        return TRUE;
    }
    if (V.drag < 0) return FALSE;
    slide_volume(e->root_x);
    return TRUE;
}

static void volume_release(const ObInputEvent *e)
{
    if (V.drag < 0 && V.band < 0 && !equalizer_comparing()) return;
    V.drag = V.band = -1;
    equalizer_compare(FALSE);
    panel_paint();
}

static void volume_closed(void)
{
    g_free(V.drag_name);
    V.drag_name = NULL;
    V.drag = V.band = V.clicked = -1;
    equalizer_compare(FALSE);
    graph_show(FALSE);
}

static const PanelKind volume_panel = {
    own_volume, volume_anchor, volume_opening, volume_layout, volume_at,
    volume_draw, volume_wheel, volume_press, volume_motion, volume_release,
    NULL, volume_closed
};

/* ---- what the panels of devices and networks draw -------------------------- */

#define SWITCH_W    36
#define SWITCH_H    20

/* A switch that ends at right */
static void panel_switch(cairo_t *cr, const Material *m, gdouble right,
                         gdouble cy, gboolean on)
{
    const gdouble x = right - SWITCH_W, r = SWITCH_H / 2.0;
    const Back b = back_begin(cr, x, cy - r, SWITCH_W, SWITCH_H, m->ink);

    rrect(cr, x, cy - r, SWITCH_W, SWITCH_H, r);
    set_rgb(cr, on ? m->accent : m->ink, on ? 1 : 0.25);
    cairo_fill(cr);
    cairo_new_path(cr);
    cairo_arc(cr, on ? x + SWITCH_W - r : x + r, cy, r - 3, 0, 2 * G_PI);
    set_rgb(cr, m->body, 1);
    cairo_fill(cr);
    back(cr, b);
}

/* A smaller line of text, that says why something failed */
static void panel_small(cairo_t *cr, const gchar *str, const Material *m,
                        gdouble x, gdouble cy, gdouble w)
{
    PangoLayout *l = text(cr, str, 11, PANGO_WEIGHT_NORMAL);
    PangoRectangle r;

    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_width(l, (gint)(w * PANGO_SCALE));
    pango_layout_get_pixel_extents(l, NULL, &r);
    set_rgb(cr, m->ink, 0.62);
    cairo_move_to(cr, x, cy - r.height / 2.0);
    shelf_show_text(cr, l);
    g_object_unref(l);
}

/* The one that says yes stands out, once it can be said */
static void panel_button(cairo_t *cr, const Material *m, const gchar *label,
                         gdouble x, gdouble y, gdouble w, gdouble h,
                         gboolean yes, gboolean ready, gboolean hover)
{
    rrect(cr, x, y, w, h, 8);
    if (yes) set_rgb(cr, m->accent, ready ? 1 : 0.35);
    else set_rgb(cr, m->ink, 0.12);
    cairo_fill_preserve(cr);
    if (hover) {
        set_rgb(cr, m->hover, m->hover_a);
        cairo_fill_preserve(cr);
    }
    cairo_new_path(cr);
    menu_text(cr, label, ob_rr_theme->menu_font, RR_JUSTIFY_CENTER, x, y, w, h,
              yes ? m->body : m->ink, 1);
}

static void panel_rule(cairo_t *cr, const Material *m, gdouble x, gdouble cy,
                       gdouble w)
{
    cairo_rectangle(cr, x, floor(cy), w, 1);
    set_rgb(cr, m->divider, m->divider_a);
    cairo_fill(cr);
}

/* Which of all are the ones that show, beside them */
static void panel_bar(cairo_t *cr, const Material *m, gdouble x, gdouble y,
                      gdouble room, guint first, guint shown, guint all)
{
    gdouble h;

    if (shown >= all) return;
    room -= 8;
    h = MAX(12, room * shown / all);
    rrect(cr, x, y + 4 + (room - h) * first / (all - shown), 3, h, 1.5);
    set_rgb(cr, m->ink, 0.35);
    cairo_fill(cr);
}

/* What a key types, with the dead ones before it; nothing for a shortcut */
static guint panel_text(const ObInputEvent *e, gunichar *typed, guint max)
{
    const guint combined = OB_MOD_CONTROL |
        ob_backend->modkey_mask(OB_MODKEY_SUPER) |
        ob_backend->modkey_mask(OB_MODKEY_ALT);
    const gchar *made;
    guint n = 0;

    if (e->mods & combined) return 0;
    if (!(made = compose_feed(e->typed))) {
        typed[0] = e->text;
        return !!e->text;
    }
    for (; *made && n < max; made = g_utf8_next_char(made))
        typed[n++] = g_utf8_get_char(made);
    return n;
}

/* ---- the Bluetooth panel -------------------------------------------------- */

static struct {
    BtRow      rows[BT_ROWS_MAX];
    gint       n;
    gboolean   settings;    /* there is a program for them */
    gint       button;      /* the answer under the pointer: 0, 1 or -1 */
    GString   *typed;
    guint      serial;      /* the question that shows, or 0 */
    PanelSpot  spots[BT_ROWS_MAX];
} T = { .button = -1 };

/* What a click on a row is for: NULL for no more than the row's type */
static gchar *bt_spot_name(const BtRow *r)
{
    const ObBtDevice *d;

    if (r->type == BT_ROW_DEVICE && (d = bluetooth_nth(r->n)))
        return g_strdup(d->path);
    if (r->type == BT_ROW_BUTTONS) return g_strdup_printf("%u", T.serial);
    return NULL;
}

static void bt_mark_spots(gint old_n, gint height)
{
    PanelSpot now[BT_ROWS_MAX];
    gint i;

    for (i = 0; i < T.n; ++i) {
        now[i].type = T.rows[i].type;
        now[i].y = T.rows[i].y - height;
        now[i].name = bt_spot_name(&T.rows[i]);
    }
    panel_spots(T.spots, old_n, now, T.n);
}

static gboolean bt_types(const ObBtQuestion *q)
{
    return q && (q->kind == OB_BT_ASK_DIGITS || q->kind == OB_BT_ASK_PIN);
}

/* Which of the answers is at x */
static gint bt_button_at(gint x)
{
    return bluetooth_question()->kind == OB_BT_ASK_SHOW ? 0 :
        x >= BT_PANEL_W / 2;
}

static void bt_draw_device(cairo_t *cr, const BtRow *r, gboolean hover,
                           const Material *m)
{
    const ObBtDevice *d = bluetooth_nth(r->n);
    const RrFont *font = ob_rr_theme->menu_font;
    const gint x = BT_PANEL_PAD + 8, right = BT_PANEL_W - BT_PANEL_PAD - 8;
    const gint state_w = 104, level_w = 44;
    gdouble name_h = r->h;
    const gchar *state;
    gint w = right - x - state_w - 8;

    if (!d) return;
    state = d->busy == OB_BT_CONNECTING ? _("Connecting...") :
        d->busy == OB_BT_DISCONNECTING ? _("Disconnecting...") :
        d->busy == OB_BT_PAIRING ? _("Pairing...") :
        d->connected ? hover ? _("Disconnect") : _("Connected") :
        d->paired ? _("Connect") : _("Pair");
    menu_text(cr, state, font, RR_JUSTIFY_RIGHT, right - state_w, r->y,
              state_w, r->h, d->connected && !d->busy ? m->accent : m->ink,
              d->connected || hover ? 1 : 0.62);
    if (d->battery >= 0) {
        gchar *t = g_strdup_printf("%d%%", d->battery);
        w -= level_w;
        menu_text(cr, t, font, RR_JUSTIFY_RIGHT, x + w, r->y, level_w, r->h,
                  m->ink, 0.62);
        g_free(t);
    }
    if (d->error) {
        name_h = 20;
        panel_small(cr, _(d->error), m, x, r->y + 25, right - x - state_w);
    }
    menu_text(cr, d->label, font, RR_JUSTIFY_LEFT, x, r->y, w, name_h, m->ink,
              1);
}

static void bt_draw_code(cairo_t *cr, const BtRow *r, const ObBtQuestion *q,
                         const Material *m)
{
    const gdouble cx = BT_PANEL_W / 2.0, cy = r->y + r->h / 2.0;
    const gboolean types = bt_types(q);
    const gchar *code = types ? T.typed->str : q->code;
    PangoLayout *l = text(cr, *code ? code : " ", 26, PANGO_WEIGHT_SEMIBOLD);
    PangoRectangle p;

    pango_layout_get_pixel_extents(l, NULL, &p);
    if (types) {
        rrect(cr, BT_PANEL_PAD + 20.5, r->y + 4.5,
              BT_PANEL_W - 2 * BT_PANEL_PAD - 41, r->h - 9, 8);
        cairo_set_line_width(cr, 1);
        set_rgb(cr, m->accent, 1);
        cairo_stroke(cr);
        cairo_rectangle(cr, *code ? floor(cx + p.width / 2.0) + 2 : floor(cx),
                        cy - 13, 1.5, 26);
        set_rgb(cr, m->ink, 1);
        cairo_fill(cr);
        if (!*code) { g_object_unref(l); return; }
    }
    set_rgb(cr, m->ink, 1);
    cairo_move_to(cr, cx - p.width / 2.0, cy - p.height / 2.0);
    shelf_show_text(cr, l);
    /* what was typed on the device already */
    if (q->entered && q->entered <= strlen(code)) {
        PangoRectangle upto;
        pango_layout_index_to_pos(l, q->entered, &upto);
        cairo_rectangle(cr, cx - p.width / 2.0, cy + p.height / 2.0 - 2,
                        q->entered == strlen(code) ? p.width :
                        upto.x / (gdouble)PANGO_SCALE, 2);
        set_rgb(cr, m->accent, 1);
        cairo_fill(cr);
    }
    g_object_unref(l);
}

static void bt_draw_buttons(cairo_t *cr, const BtRow *r,
                            const ObBtQuestion *q, const Material *m)
{
    const gdouble gap = 8, w = BT_PANEL_W - 2 * BT_PANEL_PAD - 16;
    const gint n = q->kind == OB_BT_ASK_SHOW ? 1 : 2;
    const gdouble bw = (w - gap * (n - 1)) / n;
    gint i;

    for (i = 0; i < n; ++i) {
        const gdouble x = BT_PANEL_PAD + 8 + i * (bw + gap);
        const gboolean ready = !i || !bt_types(q) ||
            bt_code_ready(T.typed, q->kind == OB_BT_ASK_DIGITS);
        panel_button(cr, m, !i ? _("Cancel") :
                     q->kind == OB_BT_ASK_SERVICE ? _("Allow") : _("Pair"), x,
                     r->y + 6, bw, r->h - 12, i, ready, T.button == i);
    }
}

static void bt_draw(cairo_t *cr, const Material *m)
{
    const gint x = BT_PANEL_PAD, w = BT_PANEL_W - 2 * BT_PANEL_PAD;
    const RrFont *font = ob_rr_theme->menu_font;
    const ObBtQuestion *q = bluetooth_question();
    gint i;

    for (i = 0; i < T.n; ++i) {
        const BtRow *r = &T.rows[i];
        const gboolean hover = PN.hover == i;

        if (hover && (r->type == BT_ROW_DEVICE || r->type == BT_ROW_SETTINGS ||
                      (r->type == BT_ROW_SEARCH && !bluetooth_searching()))) {
            rrect(cr, x, r->y, w, r->h, 8);
            set_rgb(cr, m->hover, m->hover_a);
            cairo_fill(cr);
        }
        switch (r->type) {
        case BT_ROW_POWER:
            menu_text(cr, "Bluetooth", font, RR_JUSTIFY_LEFT, x + 8, r->y,
                      90, r->h, m->ink, 1);
            if (bluetooth_error())
                panel_small(cr, _(bluetooth_error()), m, x + 98,
                              r->y + r->h / 2.0, w - 106 - SWITCH_W - 8);
            panel_switch(cr, m, BT_PANEL_W - BT_PANEL_PAD - 8,
                         r->y + r->h / 2.0,
                         bluetooth_powered() != bluetooth_switching());
            break;
        case BT_ROW_DEVICE:
            bt_draw_device(cr, r, hover, m);
            break;
        case BT_ROW_NONE:
            menu_text(cr, _("No devices"), font, RR_JUSTIFY_LEFT, x + 8, r->y,
                      w - 16, r->h, m->ink, 0.62);
            break;
        case BT_ROW_RULE:
            panel_rule(cr, m, x + 8, r->y + r->h / 2.0, w - 16);
            break;
        case BT_ROW_SEARCH:
            menu_text(cr, bluetooth_searching() ? _("Looking for devices...") :
                      _("Look for devices"), font, RR_JUSTIFY_LEFT, x + 8,
                      r->y, w - 16, r->h, m->ink,
                      bluetooth_searching() ? 0.62 : 1);
            break;
        case BT_ROW_SETTINGS:
            menu_text(cr, _("Bluetooth settings..."), font, RR_JUSTIFY_LEFT,
                      x + 8, r->y, w - 16, r->h, m->ink, 1);
            break;
        case BT_ROW_NAME:
            if (q) menu_text(cr, q->label, font, RR_JUSTIFY_CENTER, x + 8,
                             r->y, w - 16, r->h, m->ink, 1);
            break;
        case BT_ROW_ASK:
            if (q) menu_text(cr,
                             q->kind == OB_BT_ASK_CONFIRM ?
                             _("Does it show this code?") :
                             q->kind == OB_BT_ASK_ALLOW ?
                             _("It wants to pair with this computer") :
                             q->kind == OB_BT_ASK_SERVICE ?
                             _("It wants to use this computer") :
                             q->kind == OB_BT_ASK_DIGITS ?
                             _("Type the number it shows") :
                             q->kind == OB_BT_ASK_PIN ?
                             _("Type its code, often 0000") :
                             _("Type this on it, then Enter"), font,
                             RR_JUSTIFY_CENTER, x + 4, r->y, w - 8, r->h,
                             m->ink, 0.62);
            break;
        case BT_ROW_CODE:
            if (q) bt_draw_code(cr, r, q, m);
            break;
        case BT_ROW_BUTTONS:
            if (q) bt_draw_buttons(cr, r, q, m);
            break;
        }
    }
}

static gboolean bt_available(void)
{
    return config_shelf_bluetooth && bluetooth_present();
}

static gdouble bt_anchor(void)
{
    return S.bt_x;
}

static void bt_opening(void)
{
    gchar *settings = g_find_program_in_path("lumen-settings");

    T.settings = !!settings;
    g_free(settings);
    T.typed = g_string_new(NULL);
    T.serial = 0;
    T.n = 0;
    T.button = -1;
}

static void bt_layout(gint max_h, gint *w, gint *h)
{
    const ObBtQuestion *q = bluetooth_question();
    const BtView v = { bluetooth_powered(), T.settings, !!q,
                       q && q->kind != OB_BT_ASK_ALLOW &&
                       q->kind != OB_BT_ASK_SERVICE, TRUE,
                       bluetooth_count() };
    const gint old_n = T.n;

    if ((q ? q->serial : 0) != T.serial) {
        T.serial = q ? q->serial : 0;
        g_string_truncate(T.typed, 0);
        T.button = -1;
    }
    T.n = bt_rows(T.rows, &v, max_h, h);
    bt_mark_spots(old_n, *h);
    *w = BT_PANEL_W;
    if (PN.hover >= T.n) PN.hover = -1;
}

static gint bt_at(gint y)
{
    const BtRow *r = bt_row_at(T.rows, T.n, y);

    return r ? r - T.rows : -1;
}

/* The one that shows: it may be gone, with another in its place, before that is
   painted */
static const ObBtQuestion *bt_question(void)
{
    const ObBtQuestion *q = bluetooth_question();

    return q && q->serial == T.serial ? q : NULL;
}

static void bt_yes(void)
{
    const ObBtQuestion *q = bt_question();

    if (!q) return;
    if (!bt_types(q)) bluetooth_answer("");
    else if (bt_code_ready(T.typed, q->kind == OB_BT_ASK_DIGITS))
        bluetooth_answer(T.typed->str);
}

static void bt_press(const ObInputEvent *e, gint row)
{
    const BtRow *r = &T.rows[row];

    /* it came up under a click that was for something else */
    if (!panel_settled(&T.spots[row])) return;
    switch (r->type) {
    case BT_ROW_POWER:
        if (e->root_x - PN.area.x >= BT_PANEL_W - BT_PANEL_PAD - 16 - SWITCH_W)
            bluetooth_set_powered(!bluetooth_powered());
        break;
    case BT_ROW_DEVICE:
        /* not by its place: the list may be another one already */
        if (T.spots[row].name) bluetooth_use(T.spots[row].name);
        /* the second of a double click doesn't undo it */
        T.spots[row].since = g_get_monotonic_time();
        break;
    case BT_ROW_SEARCH:
        bluetooth_search();
        break;
    case BT_ROW_SETTINGS:
        panel_close();
        start_command("lumen-settings bluetooth", run("lumen-settings bluetooth"), TRUE);
        break;
    case BT_ROW_BUTTONS:
        if (!bt_question()) break;
        if (bt_button_at(e->root_x - PN.area.x)) bt_yes();
        else bluetooth_answer(NULL);
        break;
    default:
        break;
    }
}

static gboolean bt_motion(const ObInputEvent *e)
{
    const gint row = RECT_CONTAINS(PN.area, e->root_x, e->root_y) ?
        bt_at(e->root_y - PN.area.y) : -1;
    const gint button = bluetooth_question() && row >= 0 &&
        T.rows[row].type == BT_ROW_BUTTONS ?
        bt_button_at(e->root_x - PN.area.x) : -1;

    if (button == T.button) return FALSE;
    T.button = button;
    PN.hover = row;
    panel_paint();
    return TRUE;
}

static gboolean bt_key(const ObInputEvent *e)
{
    const ObBtQuestion *q = bt_question();

    if (!q || e->keysym == XKB_KEY_Escape || sound_key(e->keysym))
        return FALSE;
    if (e->keysym == XKB_KEY_Return || e->keysym == XKB_KEY_KP_Enter) {
        /* who asks on its own is let in by a click only: the key may have been
           for a window */
        if (q->ours && q->kind != OB_BT_ASK_SHOW) bt_yes();
    } else if (bt_types(q) &&
               bt_code_key(T.typed, q->kind == OB_BT_ASK_DIGITS, e->text,
                           e->keysym == XKB_KEY_BackSpace))
        panel_paint();
    return TRUE;    /* a key by mistake doesn't end the pairing */
}

static void bt_closed(void)
{
    panel_spots_clear(T.spots, T.n);
    T.n = 0;
    if (bluetooth_question()) bluetooth_answer(NULL);
    bluetooth_search_end();
    if (T.typed) g_string_free(T.typed, TRUE);
    T.typed = NULL;
}

static const PanelKind bt_panel = {
    bt_available, bt_anchor, bt_opening, bt_layout, bt_at, bt_draw, NULL,
    bt_press, bt_motion, NULL, bt_key, bt_closed
};

static void bt_panel_update(void)
{
    panel_update(&bt_panel);
}

/* A question that waits for the panel to be opened */
static gboolean bt_waits(void)
{
    return bluetooth_question() && !(PN.win && PN.kind == &bt_panel);
}

/* ---- the network's panel --------------------------------------------------- */

/* An interface that is connected */
typedef struct {
    gchar    *name;
    gboolean  wireless;
    guint64   mbit;         /* 0 when it doesn't say */
    gchar    *address;      /* or NULL */
} Link;

static struct {
    NetRow     rows[NET_ROWS_MAX];
    gint       n;
    guint      first;       /* the network at the top of those that show */
    gboolean   from_lan;    /* the cable's glyph opened it */
    gboolean   settings;    /* there is a program for them */
    Link       links[NET_LINKS_MAX];
    gint       links_n;
    PanelSpot  spots[NET_ROWS_MAX];
    /* the password */
    gchar     *asking;      /* the network's key, or NULL */
    gchar     *label;
    GString   *typed;
    gboolean   shows;       /* as it is, not as dots */
    gboolean   lost;        /* the network went meanwhile */
    gint       button;      /* the answer under the pointer: 0, 1 or -1 */
} E = { .button = -1 };

static gint link_compare(gconstpointer a, gconstpointer b)
{
    const Link *x = a, *y = b;

    if (x->wireless != y->wireless) return x->wireless ? 1 : -1;
    return strcmp(x->name, y->name);
}

static void links_clear(void)
{
    gint i;

    for (i = 0; i < E.links_n; ++i) {
        g_free(E.links[i].name);
        g_free(E.links[i].address);
    }
    E.links_n = 0;
}

/* An address of the interface: the IPv4 one, else one of IPv6 that is good
   outside of its cable */
static gchar *link_address(const struct ifaddrs *all, const gchar *name)
{
    const struct ifaddrs *it;
    gchar ip[INET6_ADDRSTRLEN], *six = NULL;

    for (it = all; it; it = it->ifa_next) {
        if (!it->ifa_addr || strcmp(it->ifa_name, name)) continue;
        if (it->ifa_addr->sa_family == AF_INET &&
            inet_ntop(AF_INET, &((struct sockaddr_in*)it->ifa_addr)->sin_addr,
                      ip, sizeof ip)) {
            g_free(six);
            return g_strdup(ip);
        }
        if (it->ifa_addr->sa_family == AF_INET6 && !six) {
            const struct in6_addr *a =
                &((struct sockaddr_in6*)it->ifa_addr)->sin6_addr;
            if (!IN6_IS_ADDR_LINKLOCAL(a) &&
                inet_ntop(AF_INET6, a, ip, sizeof ip)) six = g_strdup(ip);
        }
    }
    return six;
}

/* The cards that are connected; not what is only software: bridges, VPN */
static void links_read(void)
{
    GDir *dir = g_dir_open(lan_root(), 0, NULL);
    struct ifaddrs *all = NULL;
    const gchar *name;
    gint i;

    links_clear();
    while (dir && E.links_n < NET_LINKS_MAX && (name = g_dir_read_name(dir))) {
        Link *l = &E.links[E.links_n];
        const gboolean wireless = lan_has(name, "wireless");
        gchar *state = wireless ? lan_read(name, "operstate") : NULL;
        const gboolean on = wireless ? !g_strcmp0(state, "up") &&
            lan_has(name, "device") : lan_connected(name);
        g_free(state);
        if (!on) continue;
        l->name = g_strdup(name);
        l->wireless = wireless;
        l->mbit = wireless ? 0 : lan_count(name, "speed");
        if (l->mbit >= 10000000) l->mbit = 0;   /* it says -1 */
        l->address = NULL;
        ++E.links_n;
    }
    if (dir) g_dir_close(dir);
    if (!getifaddrs(&all)) {
        for (i = 0; i < E.links_n; ++i)
            E.links[i].address = link_address(all, E.links[i].name);
        freeifaddrs(all);
    }
    qsort(E.links, E.links_n, sizeof *E.links, link_compare);
}

/* What a click on a row is for: NULL for no more than the row's type */
static gchar *net_spot_name(const NetRow *r)
{
    const ObNetwork *n;

    if (r->type == NET_ROW_NETWORK && (n = network_nth(r->n)))
        return g_strdup(n->key);
    return NULL;
}

static void net_ask_end(void)
{
    if (E.typed) {
        net_password_wipe(E.typed->str, E.typed->allocated_len);
        g_string_free(E.typed, TRUE);
    }
    E.typed = NULL;
    g_clear_pointer(&E.asking, g_free);
    g_clear_pointer(&E.label, g_free);
    E.shows = E.lost = FALSE;
    E.button = -1;
    compose_reset();
}

static void net_ask(const ObNetwork *n)
{
    net_ask_end();
    E.asking = g_strdup(n->key);
    E.label = g_strdup(n->label);
    /* never moved to a larger piece of memory, with a copy left behind */
    E.typed = g_string_sized_new(80);
}

/* What the network that asks wants, also when it isn't there any more */
static NetSecurity net_ask_kind(void)
{
    return g_str_has_suffix(E.asking, ":1") ? NET_WEP : NET_PASSWORD;
}

/* What is there can be sent: nothing at all tries the saved one again */
static gboolean net_ask_ready(void)
{
    const ObNetwork *n = network_find(E.asking);

    return net_password_ready(E.typed, net_ask_kind()) ||
        (!E.typed->len && n && n->saved);
}

static void net_draw_lock(cairo_t *cr, gdouble right, gdouble cy,
                          const Material *m)
{
    const gdouble x = right - 9;
    const Back b = back_begin(cr, right - 9, cy - 6, 9, 12, m->ink);

    cairo_new_path(cr);
    rrect(cr, x, cy - 1, 9, 6.5, 1.5);
    set_rgb(cr, m->ink, 0.62);
    cairo_fill(cr);
    cairo_new_path(cr);
    cairo_arc(cr, x + 4.5, cy - 1.5, 2.8, G_PI, 2 * G_PI);
    cairo_set_line_width(cr, 1.4);
    cairo_stroke(cr);
    back(cr, b);
}

static void net_draw_network(cairo_t *cr, const NetRow *r, gboolean hover,
                             const Material *m)
{
    const ObNetwork *n = network_nth(r->n);
    const RrFont *font = ob_rr_theme->menu_font;
    const gint left = NET_PANEL_PAD + 8, x = left + GLYPH + 10;
    const gint right = NET_PANEL_W - NET_PANEL_PAD - 8, state_w = 104;
    const gdouble cy = r->y + r->h / 2.0;
    const gchar *state;
    gdouble name_h = r->h;
    gint w = right - x;

    if (!n) return;
    state = n->busy == OB_NET_CONNECTING ? hover ? _("Cancel") :
            _("Connecting...") :
        n->busy == OB_NET_DISCONNECTING ? _("Disconnecting...") :
        n->connected ? hover ? _("Disconnect") : _("Connected") :
        !hover ? NULL :
        n->security == NET_SETUP && !n->saved ?
        E.settings ? _("Set up...") : _("Not from here") : _("Connect");
    glyph_wifi(cr, left, cy - GLYPH / 2.0, m->ink, net_waves(n->strength));
    if (state) {
        menu_text(cr, state, font, RR_JUSTIFY_RIGHT, right - state_w, r->y,
                  state_w, r->h, n->connected && !n->busy ? m->accent : m->ink,
                  n->connected || hover ? 1 : 0.62);
        w -= state_w + 8;
    } else if (n->security != NET_OPEN) {
        net_draw_lock(cr, right, cy, m);
        w -= 17;
    }
    if (n->error) {
        name_h = 20;
        panel_small(cr, _(n->error), m, x, r->y + 25, w);
    }
    menu_text(cr, n->label, font, RR_JUSTIFY_LEFT, x, r->y, w, name_h, m->ink,
              1);
}

static void net_draw_bar(cairo_t *cr, const Material *m)
{
    const NetRow *top = NULL, *end = NULL;
    gint i;

    for (i = 0; i < E.n; ++i)
        if (E.rows[i].type == NET_ROW_NETWORK) {
            if (!top) top = &E.rows[i];
            end = &E.rows[i];
        }
    if (top)
        panel_bar(cr, m, NET_PANEL_W - NET_PANEL_PAD + 2, top->y,
                  end->y + end->h - top->y, top->n, end - top + 1,
                  network_count());
}

/* The password: what doesn't fit goes out at the left */
static void net_draw_code(cairo_t *cr, const NetRow *r, const Material *m)
{
    const gint x = NET_PANEL_PAD + 8, w = NET_PANEL_W - 2 * x;
    const gint show_w = 58, in = x + 10, in_w = w - 20 - show_w;
    const gdouble cy = r->y + r->h / 2.0;
    GString *dots = g_string_new(NULL);
    PangoLayout *l;
    PangoRectangle p;
    gdouble at;
    glong i;

    if (!E.shows)
        for (i = g_utf8_strlen(E.typed->str, -1); i > 0; --i)
            g_string_append(dots, "\342\200\242");
    rrect(cr, x + 0.5, r->y + 6.5, w - 1, r->h - 13, 8);
    cairo_set_line_width(cr, 1);
    set_rgb(cr, m->accent, 1);
    cairo_stroke(cr);

    l = text(cr, E.shows ? E.typed->str : dots->str, 15, PANGO_WEIGHT_MEDIUM);
    pango_layout_set_single_paragraph_mode(l, TRUE);
    pango_layout_get_pixel_extents(l, NULL, &p);
    at = in + MIN(0, in_w - p.width);
    cairo_save(cr);
    cairo_rectangle(cr, in, r->y + 7, in_w + 2, r->h - 14);
    cairo_clip(cr);
    set_rgb(cr, m->ink, 1);
    cairo_move_to(cr, at, cy - p.height / 2.0);
    shelf_show_text(cr, l);
    cairo_rectangle(cr, floor(at + p.width) + 0.5, cy - 9, 1.5, 18);
    cairo_fill(cr);
    cairo_restore(cr);
    g_object_unref(l);
    g_string_free(dots, TRUE);
    if (!E.typed->len && net_ask_ready())
        menu_text(cr, _("The saved one"), ob_rr_theme->menu_font,
                  RR_JUSTIFY_LEFT, in + 6, r->y, in_w - 6, r->h, m->ink, 0.45);
    menu_text(cr, E.shows ? _("Hide") : _("Show"), ob_rr_theme->menu_font,
              RR_JUSTIFY_RIGHT, x + w - 8 - show_w, r->y, show_w, r->h, m->ink,
              0.62);
}

static void net_draw_buttons(cairo_t *cr, const NetRow *r, const Material *m)
{
    const gdouble gap = 8, w = NET_PANEL_W - 2 * NET_PANEL_PAD - 16;
    const gdouble bw = (w - gap) / 2, x = NET_PANEL_PAD + 8;

    panel_button(cr, m, _("Cancel"), x, r->y + 6, bw, r->h - 12, FALSE, TRUE,
                 E.button == 0);
    panel_button(cr, m, _("Connect"), x + bw + gap, r->y + 6, bw, r->h - 12,
                 TRUE, net_ask_ready(),
                 E.button == 1);
}

static void net_draw(cairo_t *cr, const Material *m)
{
    const gint x = NET_PANEL_PAD, w = NET_PANEL_W - 2 * NET_PANEL_PAD;
    const RrFont *font = ob_rr_theme->menu_font;
    const ObNetwork *n;
    gint i;

    for (i = 0; i < E.n; ++i) {
        const NetRow *r = &E.rows[i];
        const gboolean hover = PN.hover == i;
        const Link *l = r->type == NET_ROW_LINK || r->type == NET_ROW_ADDRESS ?
            &E.links[r->n] : NULL;

        if (hover && (r->type == NET_ROW_NETWORK ||
                      r->type == NET_ROW_SETTINGS)) {
            rrect(cr, x, r->y, w, r->h, 8);
            set_rgb(cr, m->hover, m->hover_a);
            cairo_fill(cr);
        }
        switch (r->type) {
        case NET_ROW_WIFI:
            menu_text(cr, "Wi-Fi", font, RR_JUSTIFY_LEFT, x + 8, r->y, 60,
                      r->h, m->ink, 1);
            if (network_error())
                panel_small(cr, _(network_error()), m, x + 60,
                            r->y + r->h / 2.0, w - 68 - SWITCH_W - 8);
            panel_switch(cr, m, x + w - 8, r->y + r->h / 2.0,
                         network_powered() != network_switching());
            break;
        case NET_ROW_NETWORK:
            net_draw_network(cr, r, hover, m);
            break;
        case NET_ROW_NONE:
            menu_text(cr, network_searching() ? _("Looking for networks...") :
                      _("No networks"), font, RR_JUSTIFY_LEFT, x + 8, r->y,
                      w - 16, r->h, m->ink, 0.62);
            break;
        case NET_ROW_RULE:
            panel_rule(cr, m, x + 8, r->y + r->h / 2.0, w - 16);
            break;
        case NET_ROW_LINK: {
            gchar *t = g_strdup_printf(l->wireless ? "Wi-Fi (%s)" :
                                       _("Cable (%s)"), l->name);
            gchar *v = l->mbit ?
                g_strdup_printf("%" G_GUINT64_FORMAT " Mb/s", l->mbit) :
                g_strdup(_("Connected"));
            menu_text(cr, t, font, RR_JUSTIFY_LEFT, x + 8, r->y, w - 116,
                      r->h, m->ink, 1);
            menu_text(cr, v, font, RR_JUSTIFY_RIGHT, x + w - 108, r->y, 100,
                      r->h, m->ink, 0.62);
            g_free(t);
            g_free(v);
            break;
        }
        case NET_ROW_ADDRESS:
            menu_text(cr, _("Address"), font, RR_JUSTIFY_LEFT, x + 8, r->y,
                      70, r->h, m->ink, 0.62);
            menu_text(cr, l->address ? l->address : _("None yet"), font,
                      RR_JUSTIFY_RIGHT, x + 78, r->y, w - 86, r->h, m->ink,
                      l->address ? 1 : 0.62);
            break;
        case NET_ROW_OFFLINE:
            menu_text(cr, _("Not connected"), font, RR_JUSTIFY_LEFT, x + 8,
                      r->y, w - 16, r->h, m->ink, 0.62);
            break;
        case NET_ROW_SETTINGS:
            menu_text(cr, _("Network settings..."), font, RR_JUSTIFY_LEFT,
                      x + 8, r->y, w - 16, r->h, m->ink, 1);
            break;
        case NET_ROW_NAME:
            menu_text(cr, E.label, font, RR_JUSTIFY_CENTER, x + 8, r->y,
                      w - 16, r->h, m->ink, 1);
            break;
        case NET_ROW_ASK:
            n = network_find(E.asking);
            menu_text(cr, E.lost ? _("It is out of reach") :
                      n && n->error ? _(n->error) : _("Type its password"),
                      font, RR_JUSTIFY_CENTER, x + 4, r->y, w - 8, r->h,
                      m->ink, 0.62);
            break;
        case NET_ROW_CODE:
            net_draw_code(cr, r, m);
            break;
        case NET_ROW_BUTTONS:
            net_draw_buttons(cr, r, m);
            break;
        }
    }
    net_draw_bar(cr, m);
}

static gboolean net_available(void)
{
    return S.lan || (S.show_net && own_network());
}

static gdouble net_anchor(void)
{
    return S.lan && (E.from_lan || !S.show_net || !own_network()) ? S.lan_x :
        S.net_x;
}

static void net_opening(void)
{
    gchar *settings = network_here() ?
        g_find_program_in_path("nm-connection-editor") : NULL;

    E.settings = !!settings;
    g_free(settings);
    E.first = 0;
    E.n = 0;
    if (own_network()) network_search(TRUE);
}

static void net_layout(gint max_h, gint *w, gint *h)
{
    PanelSpot now[NET_ROWS_MAX];
    const gint old_n = E.n;
    NetView v = { own_network() && network_present(), network_powered(),
                  E.settings, !!E.asking, network_count(), E.first, 0 };
    gint i;

    links_read();
    v.links = E.links_n;
    E.n = net_rows(E.rows, &v, max_h, h);
    for (i = 0; i < E.n; ++i) {
        if (E.rows[i].type == NET_ROW_NETWORK &&
            (!i || E.rows[i - 1].type != NET_ROW_NETWORK))
            E.first = E.rows[i].n;
        now[i].type = E.rows[i].type;
        now[i].y = E.rows[i].y - *h;
        now[i].name = net_spot_name(&E.rows[i]);
    }
    panel_spots(E.spots, old_n, now, E.n);
    *w = NET_PANEL_W;
    if (PN.hover >= E.n) PN.hover = -1;
}

static gint net_at(gint y)
{
    const NetRow *r = net_row_at(E.rows, E.n, y);

    return r ? r - E.rows : -1;
}

static void net_wheel(const ObInputEvent *e, gint row, gint dir)
{
    const guint was = E.first;
    gint i;

    if (E.asking || row < 0 || (dir > 0 && !E.first)) return;
    E.first -= dir;
    panel_place();
    if (E.first == was) return;
    /* they moved because it was wanted: a click is for what is there now */
    for (i = 0; i < E.n; ++i) E.spots[i].since = 0;
    panel_paint();
}

static void net_yes(void)
{
    if (!net_ask_ready()) return;
    if (network_use(E.asking, E.typed->str)) net_ask_end();
    else E.lost = TRUE;
    panel_place();
    panel_paint();
}

static void net_no(void)
{
    net_ask_end();
    panel_place();
    panel_paint();
}

static void net_settings(void)
{
    if (!E.settings) return;
    panel_close();
    start_command("nm-connection-editor", run("nm-connection-editor"), TRUE);
}

static void net_press(const ObInputEvent *e, gint row)
{
    const NetRow *r = &E.rows[row];
    const ObNetwork *n;

    /* it came up under a click that was for something else */
    if (!panel_settled(&E.spots[row])) return;
    switch (r->type) {
    case NET_ROW_WIFI:
        if (e->root_x - PN.area.x >=
            NET_PANEL_W - NET_PANEL_PAD - 16 - SWITCH_W)
            network_set_powered(!network_powered());
        break;
    case NET_ROW_NETWORK:
        /* not by its place: the list may be another one already */
        n = E.spots[row].name ? network_find(E.spots[row].name) : NULL;
        if (!n) break;
        if (n->busy == OB_NET_IDLE && !n->connected) {
            if (n->security == NET_SETUP && !n->saved) {
                net_settings();
                break;
            }
            if (n->asks) {
                net_ask(n);
                panel_place();
                panel_paint();
                break;
            }
        }
        network_use(n->key, NULL);
        /* the second of a double click doesn't undo it */
        E.spots[row].since = g_get_monotonic_time();
        break;
    case NET_ROW_SETTINGS:
        net_settings();
        break;
    case NET_ROW_CODE:
        E.shows = !E.shows;
        panel_paint();
        break;
    case NET_ROW_BUTTONS:
        if (e->root_x - PN.area.x >= NET_PANEL_W / 2) net_yes();
        else net_no();
        break;
    default:
        break;
    }
}

static gboolean net_motion(const ObInputEvent *e)
{
    const gint row = RECT_CONTAINS(PN.area, e->root_x, e->root_y) ?
        net_at(e->root_y - PN.area.y) : -1;
    const gint button = row >= 0 && E.rows[row].type == NET_ROW_BUTTONS ?
        e->root_x - PN.area.x >= NET_PANEL_W / 2 : -1;

    if (button == E.button) return FALSE;
    E.button = button;
    PN.hover = row;
    panel_paint();
    return TRUE;
}

/* FALSE when what was typed is the same */
static gboolean net_type(const ObInputEvent *e)
{
    gunichar typed[8];
    gboolean any = FALSE;
    guint i, n;

    if (e->keysym == XKB_KEY_BackSpace) {
        compose_reset();
        return net_key(E.typed, 0, TRUE);
    }
    n = panel_text(e, typed, G_N_ELEMENTS(typed));
    for (i = 0; i < n; ++i) any |= net_key(E.typed, typed[i], FALSE);
    return any;
}

static gboolean net_key_pressed(const ObInputEvent *e)
{
    if (!E.asking || sound_key(e->keysym)) return FALSE;
    if (e->keysym == XKB_KEY_Escape) net_no();
    else if (e->keysym == XKB_KEY_Return || e->keysym == XKB_KEY_KP_Enter)
        net_yes();
    else if (net_type(e)) {
        E.lost = FALSE;
        panel_paint();
    }
    return TRUE;
}

static void net_closed(void)
{
    net_ask_end();
    panel_spots_clear(E.spots, E.n);
    E.n = 0;
    links_clear();
    if (own_network()) network_search(FALSE);
}

static const PanelKind net_panel = {
    net_available, net_anchor, net_opening, net_layout, net_at, net_draw,
    net_wheel, net_press, net_motion, NULL, net_key_pressed, net_closed
};

static void net_panel_update(void)
{
    panel_update(&net_panel);
}

/* ---- the clock's panel ---------------------------------------------------- */

static struct {
    CalRow     rows[CAL_ROWS_MAX];
    gint       n;
    PanelSpot  spots[CAL_ROWS_MAX];
    gint       year, month;
    guint32    today;
    guint32    chosen;      /* a day, or 0 */
    gint       week_start;
    guint      first;       /* the alarm at the top */
    gint       cell;        /* what of the row is under the pointer, or -1 */
    gboolean   editing;
    CalEdit    edit;
    guint32    edit_day;    /* the one that shows */
    guint      first_event; /* the one at the top */
    gboolean   planning;    /* an event is edited */
    AgendaEdit plan;
    gint       day_row, day_cell;   /* the day that was clicked last */
    gint64     day_at;
} C = { .cell = -1 };

/* The first day of the week here, from Monday */
static gint week_start(void)
{
#ifdef __GLIBC__
    union { const gchar *s; guint word; } base;
    const gint first = nl_langinfo(_NL_TIME_FIRST_WEEKDAY)[0];

    /* it counts from this day, which is a Sunday or a Monday */
    base.s = nl_langinfo(_NL_TIME_WEEK_1STDAY);
    return (first - 1 + (base.word == 19971130 ? 6 : 0)) % 7;
#else
    return 0;
#endif
}

static gboolean cal_available(void)
{
    return TRUE;
}

static gdouble cal_anchor(void)
{
    return S.status_x + PAD + S.clock_w / 2.0;
}

static void cal_go(guint32 day)
{
    GDate d;

    g_date_clear(&d, 1);
    g_date_set_julian(&d, day);
    C.year = g_date_get_year(&d);
    C.month = g_date_get_month(&d);
}

/* The one whose events show */
static guint32 cal_shown(void)
{
    return C.chosen ? C.chosen : C.today;
}

static void cal_opening(void)
{
    C.today = alarm_day(alarms_now());
    cal_go(C.today);
    C.week_start = week_start();
    C.chosen = 0;
    C.first = C.first_event = 0;
    C.day_at = 0;
    C.n = 0;
    C.cell = -1;
}

static void cal_layout(gint max_h, gint *w, gint *h)
{
    PanelSpot now[CAL_ROWS_MAX];
    const gint old_n = C.n;
    CalView v = { C.editing, alarms_count(), 0, C.first,
                  alarms_count() >= ALARMS_MAX };
    gint i;
    guint32 shown;

    while (v.ringing < v.alarms && alarms_nth(v.ringing)->ringing) ++v.ringing;
    C.today = alarm_day(alarms_now());
    shown = cal_shown();
    v.planning = C.planning;
    v.events = agenda_count(shown);
    v.first_event = C.first_event;
    C.first_event = 0;
    C.n = cal_rows(C.rows, &v, max_h, h);
    for (i = 0; i < C.n; ++i) {
        const CalRow *r = &C.rows[i];
        const gboolean one = r->type == CAL_ROW_ALARM ||
            r->type == CAL_ROW_RING;
        if (r->type == CAL_ROW_ALARM &&
            C.rows[i - 1].type == CAL_ROW_HEAD) C.first = r->n;
        if (r->type == CAL_ROW_EVENT &&
            C.rows[i - 1].type == CAL_ROW_DAY) C.first_event = r->n;
        now[i].type = r->type;
        now[i].y = r->y - *h;
        now[i].name = one ? g_strdup_printf("%u", alarms_nth(r->n)->id) :
            r->type == CAL_ROW_EVENT ?
            g_strdup_printf("%u", agenda_nth(shown, r->n)->id) : NULL;
    }
    panel_spots(C.spots, old_n, now, C.n);
    *w = CAL_PANEL_W;
    if (PN.hover >= C.n) PN.hover = -1;
}

static gint cal_at(gint y)
{
    const CalRow *r = cal_row_at(C.rows, C.n, y);

    return r ? r - C.rows : -1;
}

#define CAL_X       CAL_PANEL_PAD
#define CAL_W       (CAL_PANEL_W - 2 * CAL_PANEL_PAD)
#define CAL_COL     (CAL_W / 7.0)
#define TIME_DX     46          /* from the middle to each number's */
#define TIME_BOX_W  66
#define TIME_BOX_H  46
#define PLAN_BOX_W  52          /* of an event's times */

/* From the middle to that of each number of an event's times */
static const gint plan_dx[] = { -103, -39, 39, 103 };

static gint cal_buttons(void)
{
    return (C.planning ? C.plan.id : C.edit.id) ? 3 : 2;
}

/* What of a row is at a place of the panel, or -1 */
static gint cal_cell(gint row, gint x, gint y)
{
    const CalRow *r = row < 0 ? NULL : &C.rows[row];

    x -= CAL_X;
    if (!r || x < 0 || x >= CAL_W) return -1;
    switch (r->type) {
    case CAL_ROW_TITLE:
    case CAL_ROW_DATE:
    case CAL_ROW_EV_DATE:
    case CAL_ROW_EV_REPEAT:
    case CAL_ROW_EV_REMIND:
        return x < 44 ? 0 : x >= CAL_W - 44 ? 2 : 1;
    case CAL_ROW_DAY:
    case CAL_ROW_EVENT:
    case CAL_ROW_EV_NAME:
    case CAL_ROW_EV_WHOLE:
        return 0;
    case CAL_ROW_EV_TIME:
        x -= CAL_W / 2;
        y -= r->y + r->h / 2;
        return 3 * (x < -71 ? 0 : x < 0 ? 1 : x < 71 ? 2 : 3) +
            (y < -TIME_BOX_H / 2 ? 0 : y >= TIME_BOX_H / 2 ? 2 : 1);
    case CAL_ROW_WEEK:
    case CAL_ROW_DAYS:
        return MIN(6, (gint)(x / CAL_COL));
    case CAL_ROW_ALARM:
        return x >= CAL_W - 16 - SWITCH_W;
    case CAL_ROW_RING:
        return x >= CAL_W / 2;
    case CAL_ROW_TIME:
        y -= r->y + r->h / 2;
        return (x >= CAL_W / 2 ? 3 : 0) +
            (y < -TIME_BOX_H / 2 ? 0 : y >= TIME_BOX_H / 2 ? 2 : 1);
    case CAL_ROW_BUTTONS:
    case CAL_ROW_EV_BUTTONS:
        return MIN(cal_buttons() - 1, x * cal_buttons() / CAL_W);
    default:
        return -1;
    }
}

/* dx, dy: where it points to */
static void chevron(cairo_t *cr, gdouble cx, gdouble cy, gint dx, gint dy,
                    Rgb c, gdouble alpha)
{
    const gdouble a = 4.5, b = 2.5;
    const Back under = back_begin(cr, cx - a, cy - a, 2 * a, 2 * a, c);

    cairo_new_path(cr);
    cairo_move_to(cr, cx - dx * b - dy * a, cy - dy * b - dx * a);
    cairo_line_to(cr, cx + dx * b, cy + dy * b);
    cairo_line_to(cr, cx - dx * b + dy * a, cy - dy * b + dx * a);
    cairo_set_line_width(cr, 1.8);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    set_rgb(cr, c, alpha);
    cairo_stroke(cr);
    back(cr, under);
}

/* The arrows at both ends of a row, around what they change */
static void cal_draw_ends(cairo_t *cr, const CalRow *r, gint cell,
                          const gchar *label, const Material *m)
{
    const gdouble cy = r->y + r->h / 2.0;

    menu_text(cr, label, ob_rr_theme->menu_font, RR_JUSTIFY_CENTER, CAL_X + 44,
              r->y, CAL_W - 88, r->h, m->ink, 1);
    chevron(cr, CAL_X + CAL_COL / 2, cy, -1, 0, m->ink, cell == 0 ? 1 : 0.62);
    chevron(cr, CAL_X + CAL_W - CAL_COL / 2, cy, 1, 0, m->ink,
            cell == 2 ? 1 : 0.62);
}

/* What stands for an event: the accent is that of the alarms */
static Rgb cal_event_colour(const Material *m)
{
    static const Rgb on_dark = RGB(0xf5, 0x9e, 0x4b);
    static const Rgb on_light = RGB(0xb4, 0x53, 0x09);

    return luminance(m->body) < 0.18 ? on_dark : on_light;
}

static void cal_draw_event(cairo_t *cr, const CalRow *r, gboolean hover,
                           const Material *m)
{
    const AgendaEvent *e = agenda_nth(cal_shown(), r->n);
    const gint x = CAL_X + 100;
    gchar *hours;

    /* another window manager may have taken it from the file just now */
    if (!e) return;
    if (hover) {
        rrect(cr, CAL_X, r->y + 1, CAL_W, r->h - 2, 8);
        set_rgb(cr, m->hover, m->hover_a);
        cairo_fill(cr);
    }
    rrect(cr, CAL_X + 8, r->y + 6, 3, r->h - 12, 1.5);
    set_rgb(cr, cal_event_colour(m), 1);
    cairo_fill(cr);
    hours = agenda_hours(e);
    panel_small(cr, hours, m, CAL_X + 18, r->y + r->h / 2.0, 78);
    g_free(hours);
    menu_text(cr, e->name ? e->name : _("Event"), ob_rr_theme->menu_font,
              RR_JUSTIFY_LEFT, x, r->y, CAL_W - 100 - 8, r->h, m->ink, 1);
}

static void cal_draw_week(cairo_t *cr, const CalRow *r, gint cell,
                          const Material *m)
{
    const guint32 first = cal_first(C.year, C.month, C.week_start) + 7 * r->n;
    const gdouble cy = r->y + r->h / 2.0, radius = 14;
    gint i;

    for (i = 0; i < 7; ++i) {
        const guint32 day = first + i;
        const gdouble cx = CAL_X + (i + 0.5) * CAL_COL;
        const gboolean today = day == C.today;
        gchar s[4];
        gint mark = 0, dx = 0;
        gdouble alpha;
        guint k;
        GDate d;

        g_date_clear(&d, 1);
        g_date_set_julian(&d, day);
        alpha = (gint)g_date_get_month(&d) == C.month ? 1 : 0.35;
        g_snprintf(s, sizeof s, "%u", g_date_get_day(&d));
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, radius, 0, 2 * G_PI);
        if (today) {
            set_rgb(cr, m->accent, alpha);
            cairo_fill_preserve(cr);
        }
        if (cell == i) {
            set_rgb(cr, m->hover, m->hover_a);
            cairo_fill_preserve(cr);
        }
        cairo_new_path(cr);
        if (day == C.chosen) {
            cairo_arc(cr, cx, cy, radius + (today ? 2 : -0.75), 0, 2 * G_PI);
            cairo_set_line_width(cr, 1.5);
            set_rgb(cr, m->accent, 1);
            cairo_stroke(cr);
        }
        centred_text(cr, s, 13, today ? PANGO_WEIGHT_SEMIBOLD :
                     PANGO_WEIGHT_NORMAL, cx, cy, today ? m->body : m->ink,
                     today ? 1 : alpha);
        for (k = 0; k < alarms_count(); ++k)
            mark = MAX(mark, cal_mark(alarms_nth(k), day, C.today));
        if (agenda_count(day)) {
            cairo_new_path(cr);
            cairo_arc(cr, cx + (mark ? 3 : 0), cy + 10, 2, 0, 2 * G_PI);
            set_rgb(cr, today ? m->body : cal_event_colour(m), alpha);
            cairo_fill(cr);
            dx = -3;
        }
        if (mark) {
            cairo_new_path(cr);
            cairo_arc(cr, cx + dx, cy + 10, mark == 2 ? 2 : 1.5, 0,
                      2 * G_PI);
            set_rgb(cr, today ? m->body : mark == 2 ? m->accent : m->ink,
                    mark == 2 ? 1 : 0.4);
            cairo_fill(cr);
        }
    }
}

static void cal_draw_alarm(cairo_t *cr, const CalRow *r, gboolean hover,
                           const Material *m)
{
    const ObAlarm *a = alarms_nth(r->n);
    const gboolean armed = a && alarm_armed(a);
    const gdouble cy = r->y + r->h / 2.0, alpha = armed ? 1 : 0.5;
    const gint x = CAL_X + 78, w = CAL_W - 78 - 16 - SWITCH_W;
    gchar *when, s[8];

    /* another window manager may have taken it from the file just now */
    if (!a) return;
    if (hover) {
        rrect(cr, CAL_X, r->y + 1, CAL_W, r->h - 2, 8);
        set_rgb(cr, m->hover, m->hover_a);
        cairo_fill(cr);
    }
    g_snprintf(s, sizeof s, "%02d:%02d", a->hour, a->minute);
    set_rgb(cr, m->ink, alpha);
    steady_text(cr, s, 18, PANGO_WEIGHT_MEDIUM, CAL_X + 8, cy, TRUE);
    if (a->ringing) when = g_strdup(_("Ringing"));
    else if (a->snooze) {
        const time_t t = a->snooze;
        struct tm tm;
        localtime_r(&t, &tm);
        when = g_strdup_printf(_("Snoozed until %02d:%02d"), tm.tm_hour,
                               tm.tm_min);
    } else when = alarm_when(a, C.today);
    if (a->name) {
        menu_text(cr, a->name, ob_rr_theme->menu_font, RR_JUSTIFY_LEFT, x,
                  r->y + 4, w, 20, m->ink, alpha);
        panel_small(cr, when, m, x, r->y + 31, w);
    } else
        menu_text(cr, when, ob_rr_theme->menu_font, RR_JUSTIFY_LEFT, x, r->y,
                  w, r->h, m->ink, armed ? 0.8 : 0.5);
    g_free(when);
    panel_switch(cr, m, CAL_X + CAL_W - 8, cy, armed);
}

/* One of a time's, between its arrows; cell is what of it is under the
   pointer, from the top */
static void cal_draw_number(cairo_t *cr, gdouble cx, gdouble cy, gint w,
                            gint size, gint value, gboolean here, gint cell,
                            gdouble alpha, const Material *m)
{
    gchar s[8];

    rrect(cr, cx - w / 2.0 + 0.5, cy - TIME_BOX_H / 2.0 + 0.5, w - 1,
          TIME_BOX_H - 1, 8);
    set_rgb(cr, m->ink, cell == 1 ? 0.12 : 0.06);
    cairo_fill_preserve(cr);
    if (here) {
        cairo_set_line_width(cr, 1.5);
        set_rgb(cr, m->accent, 1);
        cairo_stroke(cr);
    }
    cairo_new_path(cr);
    g_snprintf(s, sizeof s, "%02d", value);
    centred_text(cr, s, size, PANGO_WEIGHT_MEDIUM, cx, cy, m->ink, alpha);
    chevron(cr, cx, cy - TIME_BOX_H / 2.0 - 11, 0, -1, m->ink,
            cell == 0 ? alpha : alpha / 2);
    chevron(cr, cx, cy + TIME_BOX_H / 2.0 + 11, 0, 1, m->ink,
            cell == 2 ? alpha : alpha / 2);
}

/* An event's: from, to */
static void cal_draw_times(cairo_t *cr, const CalRow *r, gint cell,
                           const Material *m)
{
    const gdouble cy = r->y + r->h / 2.0, mid = CAL_PANEL_W / 2.0;
    const gdouble alpha = C.plan.all_day ? 0.3 : 1;
    gint i;

    for (i = 0; i < 4; ++i)
        cal_draw_number(cr, mid + plan_dx[i], cy, PLAN_BOX_W, 26,
                        agenda_edit_value(&C.plan, AGENDA_HOUR + i),
                        C.plan.field == (AgendaField)(AGENDA_HOUR + i),
                        cell < 0 ? -1 : cell - 3 * i, alpha, m);
    for (i = 0; i < 2; ++i)
        centred_text(cr, ":", 24, PANGO_WEIGHT_MEDIUM,
                     mid + (plan_dx[2 * i] + plan_dx[2 * i + 1]) / 2.0,
                     cy - 2, m->ink, 0.62 * alpha);
    centred_text(cr, "\xe2\x80\x93", 20, PANGO_WEIGHT_MEDIUM, mid, cy, m->ink,
                 0.62 * alpha);
}

static void cal_draw_time(cairo_t *cr, const CalRow *r, gint cell,
                          const Material *m)
{
    const gdouble cy = r->y + r->h / 2.0;
    gint i;

    for (i = 0; i < 2; ++i)
        cal_draw_number(cr, CAL_PANEL_W / 2.0 + (i ? TIME_DX : -TIME_DX), cy,
                        TIME_BOX_W, 30, i ? C.edit.minute : C.edit.hour,
                        C.edit.field == (i ? CAL_MINUTE : CAL_HOUR),
                        cell < 0 ? -1 : cell - 3 * i, 1, m);
    centred_text(cr, ":", 28, PANGO_WEIGHT_MEDIUM, CAL_PANEL_W / 2.0, cy - 2,
                 m->ink, 0.62);
}

static void cal_draw_days(cairo_t *cr, const CalRow *r, gint cell,
                          const Material *m)
{
    const gdouble cy = r->y + r->h / 2.0;
    gint i;

    for (i = 0; i < 7; ++i) {
        const gint day = (C.week_start + i) % 7;
        const gboolean on = C.edit.days & 1 << day;
        gchar *s = cal_day_name(day);

        cairo_new_path(cr);
        cairo_arc(cr, CAL_X + (i + 0.5) * CAL_COL, cy, 16, 0, 2 * G_PI);
        set_rgb(cr, on ? m->accent : m->ink, on ? 1 : 0.08);
        cairo_fill_preserve(cr);
        if (cell == i) {
            set_rgb(cr, m->hover, m->hover_a);
            cairo_fill_preserve(cr);
        }
        cairo_new_path(cr);
        centred_text(cr, s, 12, PANGO_WEIGHT_MEDIUM,
                     CAL_X + (i + 0.5) * CAL_COL, cy, on ? m->body : m->ink,
                     on ? 1 : 0.8);
        g_free(s);
    }
}

static void cal_draw_label(cairo_t *cr, const CalRow *r, const GString *name,
                           gboolean here, const gchar *hint, const Material *m)
{
    const gint x = CAL_X + 4, w = CAL_W - 8, in = x + 10, in_w = w - 20;
    const gdouble cy = r->y + r->h / 2.0;
    PangoLayout *l;
    PangoRectangle p;
    gdouble at;

    rrect(cr, x + 0.5, r->y + 6.5, w - 1, r->h - 13, 8);
    cairo_set_line_width(cr, 1);
    set_rgb(cr, here ? m->accent : m->ink, here ? 1 : 0.2);
    cairo_stroke(cr);

    l = text(cr, name->str, 14, PANGO_WEIGHT_NORMAL);
    pango_layout_set_single_paragraph_mode(l, TRUE);
    pango_layout_get_pixel_extents(l, NULL, &p);
    at = in + MIN(0, in_w - p.width);
    cairo_save(cr);
    cairo_rectangle(cr, in, r->y + 7, in_w + 2, r->h - 14);
    cairo_clip(cr);
    set_rgb(cr, m->ink, 1);
    cairo_move_to(cr, at, cy - p.height / 2.0);
    shelf_show_text(cr, l);
    if (here) {
        cairo_rectangle(cr, floor(at + p.width) + 0.5, cy - 9, 1.5, 18);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    g_object_unref(l);
    if (!name->len)
        menu_text(cr, hint, ob_rr_theme->menu_font,
                  RR_JUSTIFY_LEFT, in + 6, r->y, in_w - 6, r->h, m->ink, 0.45);
}

static void cal_draw_buttons(cairo_t *cr, const CalRow *r, gint cell, gint n,
                             const gchar *const *labels, const Material *m)
{
    const gdouble gap = 8, x = CAL_X + 4;
    const gdouble bw = (CAL_W - 8 - (n - 1) * gap) / n;
    gint i;

    for (i = 0; i < n; ++i)
        panel_button(cr, m, labels[i], x + i * (bw + gap), r->y + 6, bw,
                     r->h - 12, i == n - 1, TRUE, cell == i);
}

/* When what is being set would ring */
static gchar *cal_edit_when(void)
{
    ObAlarm a = { 0 };

    a.days = C.edit.days;
    a.date = C.edit_day = cal_edit_day(&C.edit, alarms_now());
    return alarm_when(&a, C.today);
}

/* Beside a list that has more than what shows */
static void cal_draw_bar(cairo_t *cr, CalRowType type, guint all,
                         const Material *m)
{
    const CalRow *top = NULL, *end = NULL;
    guint shown = 0;
    gint i;

    for (i = 0; i < C.n; ++i)
        if (C.rows[i].type == type) {
            if (!top) top = &C.rows[i];
            end = &C.rows[i];
            ++shown;
        }
    if (top)
        panel_bar(cr, m, CAL_PANEL_W - CAL_PANEL_PAD + 2, top->y,
                  end->y + end->h - top->y, top->n, shown, all);
}

static void cal_draw(cairo_t *cr, const Material *m)
{
    const RrFont *font = ob_rr_theme->menu_font;
    const gchar *ring[] = { _("Snooze 10 min"), _("Stop") };
    const gchar *edit[] = { _("Delete"), _("Cancel"), _("Save") };
    gchar *s;
    gint i, k;

    for (i = 0; i < C.n; ++i) {
        const CalRow *r = &C.rows[i];
        const gboolean hover = PN.hover == i;
        const gint cell = hover ? C.cell : -1;

        switch (r->type) {
        case CAL_ROW_TITLE:
            s = cal_title(C.year, C.month);
            cal_draw_ends(cr, r, cell, s, m);
            g_free(s);
            break;
        case CAL_ROW_NAMES:
            for (k = 0; k < 7; ++k) {
                s = cal_day_name((C.week_start + k) % 7);
                centred_text(cr, s, 11, PANGO_WEIGHT_MEDIUM,
                             CAL_X + (k + 0.5) * CAL_COL, r->y + r->h / 2.0,
                             m->ink, 0.5);
                g_free(s);
            }
            break;
        case CAL_ROW_WEEK:
            cal_draw_week(cr, r, cell, m);
            break;
        case CAL_ROW_RULE:
            panel_rule(cr, m, CAL_X + 8, r->y + r->h / 2.0, CAL_W - 16);
            break;
        case CAL_ROW_HEAD:
            panel_small(cr, _("Alarms"), m, CAL_X + 8, r->y + r->h / 2.0, 120);
            if (alarms_problem())
                menu_text(cr, _(alarms_problem()), font, RR_JUSTIFY_RIGHT,
                          CAL_X + 90, r->y, CAL_W - 98, r->h, m->ink, 1);
            break;
        case CAL_ROW_ALARM:
            cal_draw_alarm(cr, r, hover, m);
            break;
        case CAL_ROW_RING:
            cal_draw_buttons(cr, r, cell, 2, ring, m);
            break;
        case CAL_ROW_NEW:
            if (hover) {
                rrect(cr, CAL_X, r->y, CAL_W, r->h, 8);
                set_rgb(cr, m->hover, m->hover_a);
                cairo_fill(cr);
            }
            if (C.chosen > C.today) {
                gchar *day = alarm_when_day(C.chosen, C.today);
                s = g_strdup_printf("+  %s: %s", _("New alarm"), day);
                g_free(day);
            } else s = g_strdup_printf("+  %s", _("New alarm"));
            menu_text(cr, s, font, RR_JUSTIFY_LEFT, CAL_X + 8, r->y,
                      CAL_W - 16, r->h, m->ink, 1);
            g_free(s);
            break;
        case CAL_ROW_EDIT:
            menu_text(cr, C.edit.id ? _("Edit alarm") : _("New alarm"), font,
                      RR_JUSTIFY_CENTER, CAL_X + 8, r->y, CAL_W - 16, r->h,
                      m->ink, 1);
            break;
        case CAL_ROW_TIME:
            cal_draw_time(cr, r, cell, m);
            break;
        case CAL_ROW_DAYS:
            cal_draw_days(cr, r, cell, m);
            break;
        case CAL_ROW_DATE:
            s = cal_edit_when();
            if (C.edit.days)
                menu_text(cr, s, font, RR_JUSTIFY_CENTER, CAL_X + 8, r->y,
                          CAL_W - 16, r->h, m->ink, 0.8);
            else cal_draw_ends(cr, r, cell, s, m);
            g_free(s);
            break;
        case CAL_ROW_LABEL:
            cal_draw_label(cr, r, C.edit.name, C.edit.field == CAL_LABEL,
                           _("Name (optional)"), m);
            break;
        case CAL_ROW_DAY:
            if (hover && !agenda_full()) {
                rrect(cr, CAL_X, r->y, CAL_W, r->h, 8);
                set_rgb(cr, m->hover, m->hover_a);
                cairo_fill(cr);
            }
            s = alarm_when_day(cal_shown(), C.today);
            menu_text(cr, s, font, RR_JUSTIFY_LEFT, CAL_X + 8, r->y, 120, r->h,
                      m->ink, 1);
            g_free(s);
            if (agenda_problem()) s = g_strdup(_(agenda_problem()));
            else s = g_strdup_printf("+  %s", _("New event"));
            if (agenda_problem() || !agenda_full())
                menu_text(cr, s, font, RR_JUSTIFY_RIGHT, CAL_X + 130, r->y,
                          CAL_W - 138, r->h, m->ink, 0.8);
            g_free(s);
            break;
        case CAL_ROW_EVENT:
            cal_draw_event(cr, r, hover, m);
            break;
        case CAL_ROW_FREE:
            if (!r->n)
                panel_small(cr, _("No events"), m, CAL_X + 8,
                            r->y + r->h / 2.0, CAL_W - 16);
            break;
        case CAL_ROW_EV_EDIT:
            menu_text(cr, C.plan.id ? _("Edit event") : _("New event"), font,
                      RR_JUSTIFY_CENTER, CAL_X + 8, r->y, CAL_W - 16, r->h,
                      m->ink, 1);
            break;
        case CAL_ROW_EV_NAME:
            cal_draw_label(cr, r, C.plan.name, C.plan.field == AGENDA_NAME,
                           _("Name"), m);
            break;
        case CAL_ROW_EV_DATE:
            s = alarm_when_day(C.plan.date, C.today);
            cal_draw_ends(cr, r, cell, s, m);
            g_free(s);
            break;
        case CAL_ROW_EV_WHOLE:
            menu_text(cr, _("All day"), font, RR_JUSTIFY_LEFT, CAL_X + 8, r->y,
                      CAL_W - 24 - SWITCH_W, r->h, m->ink, hover ? 1 : 0.8);
            panel_switch(cr, m, CAL_X + CAL_W - 8, r->y + r->h / 2.0,
                         C.plan.all_day);
            break;
        case CAL_ROW_EV_TIME:
            cal_draw_times(cr, r, cell, m);
            break;
        case CAL_ROW_EV_REPEAT:
            cal_draw_ends(cr, r, cell, agenda_repeat_text(C.plan.repeat), m);
            break;
        case CAL_ROW_EV_REMIND:
            s = agenda_remind_text(C.plan.remind, C.plan.all_day);
            cal_draw_ends(cr, r, cell, s, m);
            g_free(s);
            break;
        case CAL_ROW_EV_BUTTONS:
        case CAL_ROW_BUTTONS:
            cal_draw_buttons(cr, r, cell, cal_buttons(),
                             edit + 3 - cal_buttons(), m);
            break;
        }
    }
    cal_draw_bar(cr, CAL_ROW_EVENT, agenda_count(cal_shown()), m);
    cal_draw_bar(cr, CAL_ROW_ALARM, alarms_count(), m);
}

/* The other view was asked for: only the second of a double click is not for
   what is there now */
static void cal_turn(void)
{
    const gint64 since = g_get_monotonic_time() - PANEL_ANSWER_US + 350000;
    gint i;

    panel_place();
    for (i = 0; i < C.n; ++i) C.spots[i].since = since;
    panel_paint();
}

static void cal_edit_end(void)
{
    if (!C.editing) return;
    C.editing = FALSE;
    g_string_free(C.edit.name, TRUE);
    C.edit.name = NULL;
    C.cell = -1;
    compose_reset();
}

/* Of an alarm, or a new one for the chosen day */
static void cal_edit_begin(const ObAlarm *a)
{
    const time_t now = alarms_now();
    struct tm tm;

    memset(&C.edit, 0, sizeof C.edit);
    C.edit.name = g_string_new(a && a->name ? a->name : NULL);
    if (a) {
        C.edit.id = a->id;
        C.edit.hour = a->hour;
        C.edit.minute = a->minute;
        C.edit.days = a->days;
        C.edit.date = a->date;
    } else {
        /* the next o'clock */
        localtime_r(&now, &tm);
        C.edit.hour = (tm.tm_hour + 1) % 24;
        C.edit.date = MAX(C.chosen, C.today);
    }
    C.editing = TRUE;
    C.cell = -1;
    cal_turn();
}

static void cal_edit_save(void)
{
    const CalEdit *e = &C.edit;

    alarms_set(e->id, e->hour, e->minute, e->days,
               cal_edit_day(e, alarms_now()), e->name->str);
    cal_edit_end();
    cal_turn();
}

static void cal_plan_end(void)
{
    if (!C.planning) return;
    C.planning = FALSE;
    agenda_edit_clear(&C.plan);
    C.cell = -1;
    compose_reset();
}

/* Of an event, or a new one for the day that shows */
static void cal_plan_begin(const AgendaEvent *e)
{
    if (e) agenda_edit_from(&C.plan, e);
    else if (agenda_full()) return;
    else agenda_edit_new(&C.plan, cal_shown(), alarms_now());
    C.planning = TRUE;
    C.cell = -1;
    cal_turn();
}

static void cal_plan_save(void)
{
    AgendaEvent e;

    agenda_edit_result(&C.plan, &e);
    if (!agenda_set(&e) && e.id) {
        /* it was deleted meanwhile: what was typed isn't lost */
        e.id = 0;
        agenda_set(&e);
    }
    /* where it is to be seen */
    C.chosen = e.date;
    C.first_event = 0;
    cal_go(e.date);
    cal_plan_end();
    cal_turn();
}

static void cal_month(gint by)
{
    cal_step(&C.year, &C.month, by);
    panel_paint();
}

static void cal_wheel(const ObInputEvent *e, gint row, gint dir)
{
    const gint cell = cal_cell(row, e->root_x - PN.area.x,
                               e->root_y - PN.area.y);
    guint was = C.first;
    gint i;

    if (row < 0) return;
    switch (C.rows[row].type) {
    case CAL_ROW_TITLE:
    case CAL_ROW_NAMES:
    case CAL_ROW_WEEK:
        cal_month(-dir);
        break;
    case CAL_ROW_TIME:
        if (cell < 0) break;
        cal_edit_step(&C.edit, cell < 3 ? CAL_HOUR : CAL_MINUTE,
                      cell < 3 ? dir : 5 * dir);
        panel_paint();
        break;
    case CAL_ROW_DATE:
        if (C.edit.days) break;
        cal_edit_day_step(&C.edit, alarms_now(), dir);
        panel_paint();
        break;
    case CAL_ROW_DAY:
    case CAL_ROW_EVENT:
        if (dir > 0 && !C.first_event) break;
        was = C.first_event;
        C.first_event -= dir;
        panel_place();
        if (C.first_event == was) break;
        for (i = 0; i < C.n; ++i) C.spots[i].since = 0;
        panel_paint();
        break;
    case CAL_ROW_EV_TIME:
        if (cell < 0) break;
        agenda_edit_step(&C.plan, AGENDA_HOUR + cell / 3,
                         cell / 3 % 2 ? 5 * dir : dir);
        panel_paint();
        break;
    case CAL_ROW_EV_DATE:
        agenda_edit_day(&C.plan, dir);
        panel_paint();
        break;
    case CAL_ROW_EV_REPEAT:
        agenda_edit_repeat(&C.plan, -dir);
        panel_paint();
        break;
    case CAL_ROW_EV_REMIND:
        agenda_edit_remind(&C.plan, dir);
        panel_paint();
        break;
    case CAL_ROW_HEAD:
    case CAL_ROW_ALARM:
    case CAL_ROW_RING:
    case CAL_ROW_NEW:
        if (dir > 0 && !C.first) break;
        C.first -= dir;
        panel_place();
        if (C.first == was) break;
        /* they moved because it was wanted */
        for (i = 0; i < C.n; ++i) C.spots[i].since = 0;
        panel_paint();
        break;
    default:
        break;
    }
}

static void cal_press_edit(const CalRow *r, gint cell)
{
    switch (r->type) {
    case CAL_ROW_TIME:
        C.edit.field = cell < 3 ? CAL_HOUR : CAL_MINUTE;
        C.edit.digits = 0;
        if (cell % 3 != 1)
            cal_edit_step(&C.edit, C.edit.field,
                          (cell % 3 ? -1 : 1) * (cell < 3 ? 1 : 5));
        break;
    case CAL_ROW_DAYS:
        C.edit.days ^= 1 << (C.week_start + cell) % 7;
        break;
    case CAL_ROW_DATE:
        if (!C.edit.days && cell != 1)
            cal_edit_day_step(&C.edit, alarms_now(), cell - 1);
        break;
    case CAL_ROW_LABEL:
        C.edit.field = CAL_LABEL;
        C.edit.digits = 0;
        break;
    case CAL_ROW_BUTTONS:
        cell += 3 - cal_buttons();
        if (cell == 2) cal_edit_save();
        else {
            if (cell == 0) alarms_remove(C.edit.id);
            cal_edit_end();
            cal_turn();
        }
        return;
    default:
        return;
    }
    panel_paint();
}

static void cal_press_plan(const CalRow *r, gint cell)
{
    switch (r->type) {
    case CAL_ROW_EV_NAME:
        C.plan.field = AGENDA_NAME;
        C.plan.digits = 0;
        break;
    case CAL_ROW_EV_DATE:
        agenda_edit_day(&C.plan, cell - 1);
        break;
    case CAL_ROW_EV_WHOLE:
        agenda_edit_all_day(&C.plan, !C.plan.all_day);
        break;
    case CAL_ROW_EV_TIME:
        /* who wants an hour doesn't want all the day */
        agenda_edit_all_day(&C.plan, FALSE);
        C.plan.field = AGENDA_HOUR + cell / 3;
        C.plan.digits = 0;
        if (cell % 3 != 1)
            agenda_edit_step(&C.plan, C.plan.field,
                             (cell % 3 ? -1 : 1) * (cell / 3 % 2 ? 5 : 1));
        break;
    case CAL_ROW_EV_REPEAT:
        agenda_edit_repeat(&C.plan, cell ? 1 : -1);
        break;
    case CAL_ROW_EV_REMIND:
        agenda_edit_remind(&C.plan, cell ? 1 : -1);
        break;
    case CAL_ROW_EV_BUTTONS:
        cell += 3 - cal_buttons();
        if (cell == 2) cal_plan_save();
        else {
            if (cell == 0) agenda_remove(C.plan.id);
            cal_plan_end();
            cal_turn();
        }
        return;
    default:
        return;
    }
    panel_paint();
}

/* A second click on the same place soon is for a new event, whatever day the
   first one left there */
static void cal_press_day(const CalRow *r, gint row, gint cell)
{
    const gint64 now = g_get_monotonic_time();
    const gboolean twice = row == C.day_row && cell == C.day_cell &&
        now - C.day_at < 400000;

    C.day_row = row;
    C.day_cell = cell;
    C.day_at = twice ? 0 : now;
    if (twice) {
        cal_plan_begin(NULL);
        return;
    }
    C.chosen = cal_first(C.year, C.month, C.week_start) + 7 * r->n + cell;
    C.first_event = 0;
    cal_go(C.chosen);
    panel_place();
    panel_paint();
}

static void cal_press(const ObInputEvent *e, gint row)
{
    const CalRow *r = &C.rows[row];
    const gint cell = cal_cell(row, e->root_x - PN.area.x,
                               e->root_y - PN.area.y);
    const guint id = C.spots[row].name ? atoi(C.spots[row].name) : 0;
    const ObAlarm *a = id ? alarms_find(id) : NULL;

    /* it came up under a click that was for something else */
    if (!panel_settled(&C.spots[row])) return;
    if (cell < 0 && r->type != CAL_ROW_NEW && r->type != CAL_ROW_LABEL) return;
    if (C.editing) {
        cal_press_edit(r, cell);
        return;
    }
    if (C.planning) {
        cal_press_plan(r, cell);
        return;
    }
    switch (r->type) {
    case CAL_ROW_TITLE:
        if (cell != 1) cal_month(cell - 1);
        else {
            C.chosen = 0;
            C.first_event = 0;
            cal_go(C.today);
            panel_place();
            panel_paint();
        }
        break;
    case CAL_ROW_WEEK:
        cal_press_day(r, row, cell);
        break;
    case CAL_ROW_DAY:
        cal_plan_begin(NULL);
        break;
    case CAL_ROW_EVENT:
        if (id && agenda_find(id)) cal_plan_begin(agenda_find(id));
        break;
    case CAL_ROW_ALARM:
        if (!a) break;
        if (cell) alarms_switch(id, !alarm_armed(a));
        else cal_edit_begin(a);
        break;
    case CAL_ROW_RING:
        if (!a) break;
        if (cell) alarms_stop(id);
        else alarms_snooze(id);
        break;
    case CAL_ROW_NEW:
        cal_edit_begin(NULL);
        break;
    default:
        break;
    }
}

static gboolean cal_motion(const ObInputEvent *e)
{
    const gint row = RECT_CONTAINS(PN.area, e->root_x, e->root_y) ?
        cal_at(e->root_y - PN.area.y) : -1;
    const gint cell = cal_cell(row, e->root_x - PN.area.x,
                               e->root_y - PN.area.y);

    if (row != PN.hover || cell != C.cell) {
        PN.hover = row;
        C.cell = cell;
        panel_paint();
    }
    return TRUE;
}

static gboolean cal_key_edit(const ObInputEvent *e)
{
    gunichar typed[8];
    gboolean any = FALSE;
    guint i, n;

    switch (e->keysym) {
    case XKB_KEY_Escape:
        cal_edit_end();
        cal_turn();
        return TRUE;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        cal_edit_save();
        return TRUE;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
        compose_reset();
        cal_edit_field(&C.edit, e->keysym == XKB_KEY_Tab &&
                       !(e->mods & OB_MOD_SHIFT) ? 1 : -1);
        any = TRUE;
        break;
    case XKB_KEY_Up:
    case XKB_KEY_Down:
        cal_edit_step(&C.edit, C.edit.field, e->keysym == XKB_KEY_Up ? 1 : -1);
        any = TRUE;
        break;
    case XKB_KEY_BackSpace:
        compose_reset();
        any = cal_edit_back(&C.edit);
        break;
    default:
        n = panel_text(e, typed, G_N_ELEMENTS(typed));
        for (i = 0; i < n; ++i) any |= cal_edit_type(&C.edit, typed[i]);
    }
    if (any) panel_paint();
    return TRUE;
}

static gboolean cal_key_plan(const ObInputEvent *e)
{
    gunichar typed[8];
    gboolean any = FALSE;
    guint i, n;

    switch (e->keysym) {
    case XKB_KEY_Escape:
        cal_plan_end();
        cal_turn();
        return TRUE;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        cal_plan_save();
        return TRUE;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
        compose_reset();
        agenda_edit_field(&C.plan, e->keysym == XKB_KEY_Tab &&
                          !(e->mods & OB_MOD_SHIFT) ? 1 : -1);
        any = TRUE;
        break;
    case XKB_KEY_Up:
    case XKB_KEY_Down:
        agenda_edit_step(&C.plan, C.plan.field,
                         e->keysym == XKB_KEY_Up ? 1 : -1);
        any = TRUE;
        break;
    case XKB_KEY_BackSpace:
        compose_reset();
        any = agenda_edit_back(&C.plan);
        break;
    default:
        n = panel_text(e, typed, G_N_ELEMENTS(typed));
        for (i = 0; i < n; ++i) any |= agenda_edit_type(&C.plan, typed[i]);
    }
    if (any) panel_paint();
    return TRUE;
}

static gboolean cal_key_pressed(const ObInputEvent *e)
{
    if (sound_key(e->keysym)) return FALSE;
    if (C.planning) return cal_key_plan(e);
    if (C.editing) return cal_key_edit(e);
    switch (e->keysym) {
    case XKB_KEY_Left:
    case XKB_KEY_Page_Up:
        cal_month(-1);
        return TRUE;
    case XKB_KEY_Right:
    case XKB_KEY_Page_Down:
        cal_month(1);
        return TRUE;
    case XKB_KEY_Home:
        cal_go(C.today);
        panel_paint();
        return TRUE;
    default:
        return FALSE;
    }
}

static void cal_closed(void)
{
    cal_edit_end();
    cal_plan_end();
    panel_spots_clear(C.spots, C.n);
    C.n = 0;
}

static const PanelKind cal_panel = {
    cal_available, cal_anchor, cal_opening, cal_layout, cal_at, cal_draw,
    cal_wheel, cal_press, cal_motion, NULL, cal_key_pressed, cal_closed
};

static void cal_panel_update(void)
{
    panel_update(&cal_panel);
}

/* The day may be another while it is open, or the first that an alarm can be
   for */
static void cal_tick(void)
{
    if (!PN.win || PN.kind != &cal_panel) return;
    if (C.today != alarm_day(alarms_now()) ||
        (C.editing && C.edit_day != cal_edit_day(&C.edit, alarms_now())))
        cal_panel_update();
}

static void volume_panel_update(void)
{
    panel_update(&volume_panel);
}

static const Material *chosen_material(void)
{
    const Material *m;

    if (config_shelf_material &&
        !g_ascii_strcasecmp(config_shelf_material, "light"))
        m = &mat_light;
    else if (config_shelf_material &&
             !g_ascii_strcasecmp(config_shelf_material, "dark"))
        m = &mat_dark;
    else
        m = theme_material();
    return override_material(m);
}

void shelf_colours(gdouble body[3], gdouble ink[3], gdouble accent[3])
{
    const Material *m = S.m ? S.m : chosen_material();

    body[0] = m->body.r; body[1] = m->body.g; body[2] = m->body.b;
    ink[0] = m->ink.r; ink[1] = m->ink.g; ink[2] = m->ink.b;
    accent[0] = m->accent.r; accent[1] = m->accent.g; accent[2] = m->accent.b;
}

void shelf_startup(gboolean reconfig)
{
    memset(&S, 0, sizeof S);
    S.hover = -1;
    S.volume.level = -1;
    STRUT_PARTIAL_SET(shelf_strut, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    if (!config_shelf_enabled) {
        tray_shutdown();
        notify_shutdown();
        equalizer_shutdown();
        bluetooth_shutdown();
        network_shutdown();
        alarms_shutdown();
        agenda_shutdown();
        return;
    }

    S.m = chosen_material();
    if (g_getenv("OB_SHELF_DEBUG")) dump_material(S.m);

    /* drawn with real alpha when a compositor runs, else over a copy of the
       wallpaper */
    S.win = (ObWindowId)ob_backend->canvas_new(OB_CANVAS_PANEL, OB_SURFACE_NONE,
                                           OB_CANVAS_INPUT_BUTTONS |
                                           OB_CANVAS_INPUT_MOTION |
                                           OB_CANVAS_INPUT_CROSSING |
                                           OB_CANVAS_ALPHA);
    S.argb = ob_backend->canvas_has_alpha(S.win);
    if (S.argb && config_shelf_opacity < 100) {
        const Rect none = { 0, 0, 0, 0 };
        gint i;
        for (i = 0; i < ISLANDS; ++i) {
            S.backs[i] = (ObWindowId)ob_backend->canvas_new(
                OB_CANVAS_BACKDROP, OB_SURFACE_NONE, OB_CANVAS_ALPHA);
            ob_backend->canvas_fill(S.backs[i], 0);
            ob_backend->canvas_set_input(S.backs[i], &none, 0);
        }
    }
    client_add_destroy_notify(preview_client_gone, NULL);
    load_pin_icons();
    start_feeds();
    if (config_shelf_tray) tray_startup();
    else tray_shutdown();
    if (config_shelf_attention && config_shelf_notifications) notify_startup();
    else notify_shutdown();
    if (session_until < 0)
        session_until = g_get_monotonic_time() + SESSION_US;
    app_launched_startup(start_launched);
    layout();
    paint_place(S.win, S.wx, S.wy, S.ww, S.wh);
    shape_input();
    screen_update_areas();
    resnap(1200);
    if (S.argb) snap_cb(NULL);
    S.tick_id = g_timeout_add(TICK_MS, tick, NULL);
}

void shelf_shutdown(gboolean reconfig)
{
    gint i;

    if (!S.win) return;
    app_launched_shutdown();
    /* kept when only the configuration is read again: the applications
       would have to register once more */
    if (!reconfig) { tray_shutdown(); notify_shutdown(); }
    preview_close();
    info_close();
    I.over = INFO_NONE;
    panel_close();
    if (P.clients) g_ptr_array_free(P.clients, TRUE);
    memset(&P, 0, sizeof P);
    client_remove_destroy_notify(preview_client_gone);
    if (shots && (!reconfig || !config_shelf_previews)) {
        g_hash_table_destroy(shots);
        shots = NULL;
    }
    if (S.tick_id) g_source_remove(S.tick_id);
    if (S.snap_id) g_source_remove(S.snap_id);
    if (S.anim_id) g_source_remove(S.anim_id);
    if (S.base) cairo_surface_destroy(S.base);
    g_slist_free_full(S.alerts, (GDestroyNotify)alert_free);
    g_slist_free_full(S.starts, start_free);
    ob_backend->canvas_free(S.win);
    for (i = 0; i < ISLANDS; ++i)
        if (S.backs[i]) ob_backend->canvas_free(S.backs[i]);
    if (S.bg) cairo_surface_destroy(S.bg);
    if (S.islands) cairo_surface_destroy(S.islands);
    if (S.icons) g_hash_table_destroy(S.icons);
    if (S.guests) g_hash_table_destroy(S.guests);
    if (S.tiles) g_array_free(S.tiles, TRUE);
    if (sys_cmds) { g_ptr_array_free(sys_cmds, TRUE); sys_cmds = NULL; }
    stop_feeds(reconfig);
    unload_pin_icons();
    g_free(S.sig);
    STRUT_PARTIAL_SET(shelf_strut, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    memset(&S, 0, sizeof S);
}

/* ---- events --------------------------------------------------------------- */

static gint hit(gint x, gint y)
{
    gint i;
    if (S.kitty_w && x >= S.kitty_x && x < S.kitty_x + S.kitty_w &&
        y >= S.island_y && y < S.island_y + ISLAND_H)
        return HIT_KITTY;
    if (S.media_w && y >= S.island_y + (ISLAND_H - BTN) / 2 &&
        y < S.island_y + (ISLAND_H + BTN) / 2) {
        gint bx = S.media_x + PAD + ART + 12 + S.text_w + 16;
        for (i = 0; i < 3; ++i)
            if (x >= bx + i * (BTN + BTN_GAP) &&
                x < bx + i * (BTN + BTN_GAP) + BTN)
                return HIT_PREV - i;
    }
    if (y >= S.island_y && y < S.island_y + ISLAND_H && x >= S.status_x &&
        x < S.status_x + PAD + S.clock_w + 4) return HIT_CLOCK;
    if (y >= S.island_y + PAD && y < S.island_y + PAD + TILE) {
        gint cw = col_w();
        gint gx = S.status_x + PAD + S.clock_w + DIVIDER_W;
        if (x >= gx && x < gx + tray_w())
            return HIT_TRAY - (x - gx) / TRAY_W;
        gx += tray_w();
        if (S.batt_pct >= 0) {
            if (x >= gx && x < gx + cw) return HIT_BATT;
            gx += cw;
        }
        if (S.lan) {
            if (x >= gx && x < gx + lan_w()) return HIT_LAN;
            gx += lan_w();
        }
        for (i = S.show_net ? 0 : 1; i < 3; ++i, gx += cw) {
            if (i == 1 && S.show_bt) {
                if (x >= gx && x < gx + cw) return HIT_BT;
                gx += cw;
            }
            if (x >= gx && x < gx + cw)
                return HIT_NET - i;
        }
    }
    if (y < S.island_y + PAD || y >= S.island_y + PAD + TILE) return -1;
    if (x >= S.dock_x + PAD && x < S.dock_x + PAD + TILE) return 0;
    for (i = 0; i < (gint)S.tiles->len; ++i) {
        Tile *t = &g_array_index(S.tiles, Tile, i);
        if (x >= t->x && x < t->x + TILE) return i + 1;
    }
    return -1;
}

/* The menu is not "user positioned": Openbox then keeps it on screen, which
   from the bottom edge means opening upwards. */
static void show_menu(const gchar *name, gint rx, gint ry, ObClient *c)
{
    GravityPoint pos = { { 0, }, };
    pos.x.pos = rx;
    pos.y.pos = ry;
    /* opened by the pointer: nothing is selected, so a menu's info line is
       not shown as if it were picked */
    menu_show((gchar*)name, &pos, screen_monitor_primary(FALSE), TRUE, FALSE,
              c);
}

/* ---- pinning from the dock ------------------------------------------------ */

#define SHELF_MENU_NAME "shelf-menu"
enum { SM_PIN = 1, SM_UNPIN, SM_WINDOW, SM_OPEN, SM_AGAIN };
#define SM_COMMAND  100   /* ids from here run sys_cmds[id - SM_COMMAND] */

static ObMenu *shelf_menu;
static ObShelfPin *menu_pin;     /* the tile the menu was opened on */
static ObClient   *menu_client;

/* the menu stays up when its window closes: forget the window then */
static void menu_client_gone(ObClient *c, gpointer data)
{
    if (menu_client == c) menu_client = NULL;
}

/* One pin per line: name|icon|command|class. '|' and newlines can not be
   part of a field. */
static void clean_field(GString *g, const gchar *f)
{
    for (; f && *f; ++f)
        g_string_append_c(g, *f == '|' || *f == '\n' ? ' ' : *f);
}

static void save_pins(void)
{
    GString *g;
    GSList *it;
    gchar *dir;

    if (!config_shelf_pins_file || !*config_shelf_pins_file) return;
    g = g_string_new("# name|icon|command|class, written by the shelf\n");
    for (it = config_shelf_pins; it; it = g_slist_next(it)) {
        ObShelfPin *p = it->data;
        clean_field(g, p->name);    g_string_append_c(g, '|');
        clean_field(g, p->icon);    g_string_append_c(g, '|');
        clean_field(g, p->command); g_string_append_c(g, '|');
        clean_field(g, p->wmclass); g_string_append_c(g, '\n');
    }
    dir = g_path_get_dirname(config_shelf_pins_file);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    if (!g_file_set_contents(config_shelf_pins_file, g->str, g->len, NULL))
        g_message("Failed to write the shelf pins to %s",
                  config_shelf_pins_file);
    g_string_free(g, TRUE);
}

static void pins_changed(void)
{
    save_pins();
    S.pins_rev++;
    S.tiles_old = TRUE;
    g_free(S.sig);
    S.sig = NULL;   /* repaint on the next tick */
}

/* The window's command line, to start it again: every argument, quoted, the
   first ones alone when the line is long. NULL when the process can't say:
   what a window calls itself is never run. */
static gchar *client_command(const ObClient *c, gchar **exe)
{
    gchar *path = g_strdup_printf("/proc/%d/cmdline", (gint)c->pid);
    gchar *data = NULL;
    gsize len = 0, off;
    GString *cmd = NULL;

    if (c->pid > 0 && g_file_get_contents(path, &data, &len, NULL) && len &&
        *data) {
        cmd = g_string_new(NULL);
        *exe = g_strdup(data);
        for (off = 0; off < len; off += strlen(data + off) + 1) {
            gchar *q = g_shell_quote(data + off);
            if (cmd->len) {
                if (cmd->len + strlen(q) > 480) { g_free(q); break; }
                g_string_append_c(cmd, ' ');
            }
            g_string_append(cmd, q);
            g_free(q);
        }
    }
    g_free(data);
    g_free(path);
    return cmd ? g_string_free(cmd, FALSE) : NULL;
}

/* The command of the window's application by its desktop file, or NULL: the
   one that says the window's class is its own, else the one called like it.
   A process can't always be started again by its command line; one in a
   sandbox only knows its own side of it. Reads them all: only for a click. */
static gchar *desktop_command(const ObClient *c)
{
    const gchar *const *sys = g_get_system_data_dirs();
    gchar *best = NULL;
    gint i, best_fit = 0;

    /* the user's own first, which stand for the system's */
    for (i = -1; i < 0 || sys[i]; ++i) {
        gchar *path = g_build_filename(i < 0 ? g_get_user_data_dir() : sys[i],
                                       "applications", NULL);
        GDir *dir = g_dir_open(path, 0, NULL);
        const gchar *f;

        while (dir && (f = g_dir_read_name(dir))) {
            GKeyFile *kf;
            gchar *file, *id, *wm, *exec;
            gint fit;

            if (!g_str_has_suffix(f, ".desktop")) continue;
            id = g_strndup(f, strlen(f) - strlen(".desktop"));
            file = g_build_filename(path, f, NULL);
            kf = g_key_file_new();
            if (g_key_file_load_from_file(kf, file, G_KEY_FILE_NONE, NULL)) {
                wm = g_key_file_get_string(kf, "Desktop Entry",
                                           "StartupWMClass", NULL);
                fit = MAX(app_id_fits(id, c->class),
                          app_id_fits(id, c->name));
                if (wm && *wm &&
                    ((c->class && !g_ascii_strcasecmp(wm, c->class)) ||
                     (c->name && !g_ascii_strcasecmp(wm, c->name))))
                    fit += 3;
                if (fit > best_fit &&
                    !g_key_file_get_boolean(kf, "Desktop Entry", "Terminal",
                                            NULL) &&
                    (exec = g_key_file_get_string(kf, "Desktop Entry", "Exec",
                                                  NULL)))
                {
                    g_free(best);
                    best = app_plain_command(exec);
                    best_fit = fit;
                    g_free(exec);
                }
                g_free(wm);
            }
            g_key_file_free(kf);
            g_free(file);
            g_free(id);
        }
        if (dir) g_dir_close(dir);
        g_free(path);
    }
    if (best && !*best) { g_free(best); best = NULL; }
    return best;
}

/* What starts the tile's application once more, or NULL */
static gchar *tile_command(const Tile *t)
{
    const Guest *g;
    gchar *cmd, *exe = NULL;

    if (t->pin) return g_strdup(t->pin->command);
    if (!t->client) return NULL;
    if ((g = guest_of(t->client)) && *g->command) return g_strdup(g->command);
    if ((cmd = desktop_command(t->client))) return cmd;
    cmd = client_command(t->client, &exe);
    g_free(exe);
    return cmd;
}

static void pin_client(ObClient *c)
{
    ObShelfPin *p;
    gchar *low, *base, *file, *cmd, *exe = NULL;
    const Guest *g;

    if (!c || pinned(c)) return;
    g = guest_of(c);
    if (g && !*g->command) g = NULL;
    p = g_slice_new0(ObShelfPin);
    p->command = g ? g_strdup(g->command) : client_command(c, &exe);
    if (!g && (cmd = desktop_command(c))) {
        g_free(p->command);
        p->command = cmd;
    }
    if (!p->command) {
        g_free(exe);
        g_slice_free(ObShelfPin, p);
        return;
    }
    p->wmclass = g_strdup(g || !c->class ? c->name : c->class);
    p->name = g_strdup(g && g->name ? g->name : p->wmclass);
    low = g && g->icon ? g_strdup(g->icon) : g_ascii_strdown(p->wmclass, -1);
    base = g_path_get_basename(exe ? exe : p->wmclass);
    g_free(exe);
    /* the icon is the first of the class and the command that the theme has */
    file = app_icon_file(config_shelf_icon_theme, low);
    if (file) p->icon = g_strdup(low);
    else {
        g_free(file);
        file = app_icon_file(config_shelf_icon_theme, base);
        p->icon = g_strdup(file ? base : low);
    }
    g_free(file);
    g_free(low);
    g_free(base);
    config_shelf_pins = g_slist_append(config_shelf_pins, p);
    {
        gchar *f = app_icon_file(config_shelf_icon_theme, p->icon);
        RrImage *im = f ? RrImageNewFromName(ob_rr_icons, f) : NULL;
        g_free(f);
        g_hash_table_insert(S.pin_icons, p, im);
    }
    pins_changed();
}

static void unpin(ObShelfPin *p)
{
    RrImage *im;
    GSList *it, *next;

    if (!p || !g_slist_find(config_shelf_pins, p)) return;
    for (it = S.starts; it; it = next) {
        next = g_slist_next(it);
        if (((Start*)it->data)->pin == p) start_drop(it->data);
    }
    config_shelf_pins = g_slist_remove(config_shelf_pins, p);
    if ((im = g_hash_table_lookup(S.pin_icons, p))) RrImageUnref(im);
    g_hash_table_remove(S.pin_icons, p);
    g_free(p->name);
    g_free(p->icon);
    g_free(p->command);
    g_free(p->wmclass);
    g_slice_free(ObShelfPin, p);
    pins_changed();
}

static void shelf_menu_execute(ObMenuEntry *e, ObMenuFrame *f, ObClient *c,
                               guint state, gpointer data)
{
    if (!S.win) return;
    switch (e->id) {
    case SM_PIN:   pin_client(menu_client); break;
    case SM_UNPIN: unpin(menu_pin); break;
    case SM_OPEN:
        if (g_slist_find(config_shelf_pins, menu_pin)) start_pin(menu_pin);
        break;
    case SM_AGAIN:
        if (sys_cmds && sys_cmds->len)
            start_again(g_slist_find(config_shelf_pins, menu_pin) ? menu_pin :
                        NULL, menu_client, g_ptr_array_index(sys_cmds, 0));
        break;
    default:
        if (e->id >= SM_COMMAND && sys_cmds &&
            (guint)(e->id - SM_COMMAND) < sys_cmds->len)
        {
            launch(g_ptr_array_index(sys_cmds, e->id - SM_COMMAND));
            g_timeout_add(700, refresh_status_later, NULL);
        }
    }
    menu_pin = NULL;
    menu_client = NULL;
    menu_frame_hide_all();
}

/* Above the tile that was clicked: below it would be under the shelf */
static void shelf_menu_place(ObMenuFrame *frame, gint *x, gint *y,
                             gboolean mouse, gpointer data)
{
    gint dx, dy;

    *y -= frame->area.height;
    menu_frame_move_on_screen(frame, *x, *y, &dx, &dy);
    *x += dx;
    *y += dy;
}

gint shelf_menu_limit(void)
{
    if (!S.win || !S.shown) return -1;
    return S.wy + S.island_y - 8;
}

/* the text of a menu entry, in the theme's font, laid out in a box */
static void menu_text(cairo_t *cr, const gchar *text, const RrFont *font,
                      RrJustify justify, gdouble x, gdouble y, gdouble w,
                      gdouble h, Rgb c, gdouble alpha)
{
    PangoLayout *l;
    gint lw, lh;

    if (!text || !*text || w <= 0) return;
    l = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(l, font->font_desc);
    pango_layout_set_text(l, text, -1);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_width(l, (gint)(w * PANGO_SCALE));
    pango_layout_set_alignment(l, justify == RR_JUSTIFY_CENTER ?
                               PANGO_ALIGN_CENTER : justify == RR_JUSTIFY_RIGHT ?
                               PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    pango_layout_get_pixel_size(l, &lw, &lh);
    set_rgb(cr, c, alpha);
    cairo_move_to(cr, x, y + floor((h - lh) / 2.0));
    shelf_show_text(cr, l);
    g_object_unref(l);
}

/* a 1-bit mask of the theme (the client menu's glyphs), centred in a box */
static void menu_mask(cairo_t *cr, const RrPixmapMask *m, gdouble x,
                      gdouble y, gdouble size, Rgb c, gdouble alpha)
{
    gint i, j, stride;
    gdouble ox, oy;

    if (!m || !m->data) return;
    stride = (m->width + 7) / 8;
    ox = floor(x + (size - m->width) / 2.0);
    oy = floor(y + (size - m->height) / 2.0);
    set_rgb(cr, c, alpha);
    for (j = 0; j < m->height; ++j)
        for (i = 0; i < m->width; ++i)
            if (m->data[j * stride + i / 8] & (1 << (i % 8)))
                cairo_rectangle(cr, ox + i, oy + j, 1, 1);
    cairo_fill(cr);
}

void shelf_menu_paint(ObMenuFrame *f)
{
    const RrTheme *t = ob_rr_theme;
    gint w = f->area.width, h = f->area.height, b = t->mbwidth;
    gint s = f->shadow, ww = w + 2 * s, wh = h + 2 * s;
    gint pad = MENU_ITEM_PADDING;
    gdouble r = MIN(config_shelf_menu_radius, MIN(w, h) / 2.0);
    gdouble ir = CLAMP(r - config_shelf_menu_padding, 4, 8);
    Fill bg = rr_fill(t->a_menu), sel = rr_fill(t->a_menu_selected);
    Rgb bgm = fill_mean(&bg), selm = fill_mean(&sel);
    Rgb ink = readable(rr_rgb(t->menu_color), bgm, 4.5);
    cairo_surface_t *dst;
    ObImage img;
    cairo_t *cr;
    GList *it;
    gboolean effects;
    gdouble a = 1;

    if (w <= 0 || h <= 0) return;
    effects = popup_effects(f->window, s, w, h, r);
    if (effects) a = config_shelf_opacity / 100.0;
    dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ww, wh);
    cr = cairo_create(dst);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    /* a soft shadow like the islands': a wide one and a close one */
    if (s && !effects) {
        shadow(cr, s, s, w, h, r, 8, 22, -4, mat_dark.shadow, 0.34, ww, wh);
        shadow(cr, s, s, w, h, r, 1, 4, 0, mat_dark.shadow, 0.22, ww, wh);
    }
    cairo_translate(cr, s, s);

    /* the box: the border, then the background inside it; the background
       has the size of the items' own, so gradients line up */
    if (b > 0) {
        rrect(cr, 0, 0, w, h, r);
        if (effects) {
            /* not under the background */
            rrect(cr, b, b, w - 2 * b, h - 2 * b, MAX(r - b, 0));
            cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        }
        set_rgb(cr, rr_rgb(t->menu_border_color), 1);
        cairo_fill(cr);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
    }
    rrect(cr, b, b, w - 2 * b, h - 2 * b, MAX(r - b, 0));
    fill_source(cr, &bg, b, b, w - 2 * b, h - 2 * b, a);
    cairo_fill(cr);
    if (b == 0) {
        rrect(cr, 0.5, 0.5, w - 1, h - 1, MAX(r - 0.5, 0));
        cairo_set_line_width(cr, 1);
        set_rgb(cr, ink, 0.12);
        cairo_stroke(cr);
    }

    for (it = f->entries; it; it = g_list_next(it)) {
        ObMenuEntryFrame *e = it->data;
        ObMenuEntry *me = e->entry;
        gdouble ex = b + e->area.x, ey = b + e->area.y;
        gdouble ew = e->area.width, eh = e->area.height;
        gboolean selected = e == f->selected, enabled = TRUE;
        const gchar *label = NULL;
        Rgb c;
        gdouble isz, calpha;

        if (me->type == OB_MENU_ENTRY_TYPE_SEPARATOR) {
            if (me->data.separator.label) {
                /* a title: quiet text on the menu, not a box */
                menu_text(cr, me->data.separator.label, t->menu_title_font,
                          t->a_menu_text_title->texture[0].data.text.justify,
                          ex + pad + 2, ey, ew - 2 * pad - 4, eh, ink, 0.55);
            } else {
                cairo_rectangle(cr, ex + pad + 2, floor(ey + eh / 2.0),
                                ew - 2 * pad - 4, 1);
                set_rgb(cr, ink, 0.14);
                cairo_fill(cr);
            }
            continue;
        }

        if (me->type == OB_MENU_ENTRY_TYPE_NORMAL) {
            enabled = me->data.normal.enabled;
            label = me->data.normal.label;
        } else if (me->data.submenu.submenu) {
            label = me->data.submenu.submenu->title;
        }
        if (selected && enabled) {
            rrect(cr, ex, ey, ew, eh, MIN(ir, eh / 2.0));
            fill_source(cr, &sel, ex, ey, ew, eh, 1);
            cairo_fill(cr);
        }
        /* the theme's colours, as long as they read on what is under them;
           a disabled entry that would vanish is the text, dimmed */
        {
            gdouble alpha = 1;
            if (!enabled) {
                c = rr_rgb(t->menu_disabled_color);
                if (contrast(c, bgm) < 3.0) { c = ink; alpha = 0.45; }
            } else if (selected) {
                c = readable(rr_rgb(t->menu_selected_color), selm, 4.5);
            } else {
                c = ink;
            }
            calpha = alpha;
        }

        isz = eh - f->item_margin.top - f->item_margin.bottom;
        if (me->data.normal.icon) {
            cairo_surface_t *ic = icon_surface(me->data.normal.icon, TILE);
            if (ic) {
                gint iw = cairo_image_surface_get_width(ic);
                gint ih = cairo_image_surface_get_height(ic);
                const Back under = back_begin(cr, ex + pad,
                                              ey + f->item_margin.top, isz,
                                              isz, c);

                cairo_save(cr);
                cairo_translate(cr, ex + pad, ey + f->item_margin.top);
                cairo_scale(cr, isz / iw, isz / ih);
                cairo_set_source_surface(cr, ic, 0, 0);
                cairo_pattern_set_filter(cairo_get_source(cr),
                                         CAIRO_FILTER_BEST);
                cairo_paint_with_alpha(cr, enabled ?
                                       me->data.normal.icon_alpha / 255.0 :
                                       0.5);
                cairo_restore(cr);
                back(cr, under);
                cairo_surface_destroy(ic);
            }
        } else if (me->type == OB_MENU_ENTRY_TYPE_NORMAL &&
                   me->data.normal.mask) {
            const Back under = back_begin(cr, ex + pad,
                                          ey + f->item_margin.top, isz, isz, c);

            menu_mask(cr, me->data.normal.mask, ex + pad,
                      ey + f->item_margin.top, isz, c, calpha);
            back(cr, under);
        }

        menu_text(cr, label, t->menu_font, RR_JUSTIFY_LEFT, ex + f->text_x,
                  ey, f->text_w - (me->type == OB_MENU_ENTRY_TYPE_SUBMENU ?
                                   eh : 0), eh, c, calpha);

        if (me->type == OB_MENU_ENTRY_TYPE_SUBMENU) {
            /* the arrow: a small chevron at the right end */
            gdouble ax = ex + ew - pad - 6, ay = ey + eh / 2.0;
            const Back under = back_begin(cr, ax - 3, ay - 5, 6, 10, c);

            cairo_new_path(cr);
            cairo_move_to(cr, ax - 2.5, ay - 4.5);
            cairo_line_to(cr, ax + 2, ay);
            cairo_line_to(cr, ax - 2.5, ay + 4.5);
            cairo_set_line_width(cr, 1.6);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            set_rgb(cr, c, 0.8 * calpha);
            cairo_stroke(cr);
            back(cr, under);
        }
    }

    cairo_destroy(cr);
    cairo_surface_flush(dst);
    img.data = (const guint32*)cairo_image_surface_get_data(dst);
    img.width = ww;
    img.height = wh;
    img.stride = cairo_image_surface_get_stride(dst);
    ob_backend->canvas_present(f->window, &img, NULL);
    cairo_surface_destroy(dst);
}

void shelf_menu_open(ObMenu *menu, gint x)
{
    if (!S.win) return;
    menu_set_place_func(menu, shelf_menu_place);
    show_menu(menu->name, x, S.wy + S.island_y - MENU_GAP, NULL);
}

void shelf_menu_startup(void)
{
    shelf_menu = menu_new(SHELF_MENU_NAME, "Dock", FALSE, NULL);
    menu_set_execute_func(shelf_menu, shelf_menu_execute);
    menu_set_place_func(shelf_menu, shelf_menu_place);
    client_remove_destroy_notify(menu_client_gone);  /* once, on reconfigure too */
    client_add_destroy_notify(menu_client_gone, NULL);
}

/* ---- the status glyphs' menus --------------------------------------------- */

static void sys_menu_begin(void)
{
    menu_clear_entries(shelf_menu);
    menu_pin = NULL;
    menu_client = NULL;
    if (sys_cmds) g_ptr_array_free(sys_cmds, TRUE);
    sys_cmds = g_ptr_array_new_with_free_func(g_free);
}

static void sys_menu_add(const gchar *label, const gchar *command,
                         gboolean enabled)
{
    ObMenuEntry *e;
    gint id = SM_COMMAND + sys_cmds->len;

    g_ptr_array_add(sys_cmds, g_strdup(command ? command : ""));
    e = menu_add_normal(shelf_menu, id, label, NULL, FALSE);
    e->data.normal.enabled = enabled && command;
}

/* A line that only informs: a title, never a selectable entry */
static void sys_menu_info(const gchar *label)
{
    menu_add_separator(shelf_menu, -1, label);
}

static gchar *replace_all(const gchar *s, const gchar *what, const gchar *with)
{
    gchar **parts = g_strsplit(s, what, -1);
    gchar *r = g_strjoinv(with, parts);
    g_strfreev(parts);
    return r;
}

/* "in-use:name" lines; a ':' in the name is escaped with a backslash */
static void network_menu(void)
{
    gchar **lines;
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             NULL);
    gint i, n = 0;

    /* what was last read: asking now could take seconds */
    lines = g_strsplit(S.net.out ? S.net.out : "", "\n", -1);
    for (i = 0; lines[i] && n < 20; ++i) {
        gchar *colon = strchr(lines[i], ':');
        gboolean active;
        GString *name;
        gchar *c, *label, *cmd = NULL, *q, *signal = NULL, *secure = NULL;

        if (!colon || !colon[1]) continue;
        active = lines[i][0] == '*';
        name = g_string_new(NULL);
        c = colon + 1;
        /* "in-use:signal:name" when the command prints the signal too */
        {
            gchar *e = c;
            while (g_ascii_isdigit(*e)) ++e;
            if (e > c && *e == ':' && e[1]) {
                signal = g_strndup(c, e - c);
                c = e + 1;
            }
        }
        /* a ':' that is not escaped now ends the security column */
        {
            gchar *e = c;
            while (*e && *e != ':') { if (*e == '\\' && e[1]) ++e; ++e; }
            if (signal && *e == ':' && e[1]) {
                secure = g_strndup(c, e - c);
                c = e + 1;
            }
        }
        for (; *c; ++c) {
            if (*c == '\\' && c[1]) ++c;
            g_string_append_c(name, *c);
        }
        if (g_hash_table_contains(seen, name->str)) {
            g_string_free(name, TRUE);
            g_free(signal);
            g_free(secure);
            continue;
        }
        g_hash_table_add(seen, g_strdup(name->str));
        label = g_strdup_printf("%s%s%s%s%s", active ? "\342\234\223 " : "",
                                name->str, signal ? "   " : "",
                                signal ? signal : "", signal ? "%" : "");
        g_free(signal);
        if (config_shelf_network->connect && !active) {
            gboolean locked = secure && *secure && strcmp(secure, "--") &&
                              config_shelf_network->secured &&
                              config_shelf_network->password;
            q = g_shell_quote(name->str);
            if (locked) {
                /* ask first; the answer reaches the command as "$pw" */
                gchar *t = replace_all(config_shelf_network->secured, "%p",
                                       "\"$pw\""), *c2 = replace_all(t, "%s", q);
                cmd = g_strdup_printf("pw=$(%s) || exit 0; %s",
                                      config_shelf_network->password, c2);
                g_free(t);
                g_free(c2);
            } else {
                cmd = replace_all(config_shelf_network->connect, "%s", q);
            }
            g_free(q);
        }
        g_free(secure);
        sys_menu_add(label, cmd, TRUE);
        g_free(label);
        g_free(cmd);
        g_string_free(name, TRUE);
        ++n;
    }
    if (!n) sys_menu_info(S.net.out ? "No networks found" :
                          "Looking for networks...");
    g_strfreev(lines);
    g_hash_table_destroy(seen);
}

/* Level (when the config can print it) and the steps of the volume */
static void volume_menu(void)
{
    ObShelfVolume *v = config_shelf_volume;

    if (v->level) {
        gchar *l = g_strdup_printf("Volume %s", S.vol.out && *S.vol.out ?
                                   S.vol.out : "unknown");
        sys_menu_info(l);
        g_free(l);
    }
    if (v->up) sys_menu_add("Louder", v->up, TRUE);
    if (v->down) sys_menu_add("Quieter", v->down, TRUE);
    if (v->toggle) sys_menu_add("Mute / unmute", v->toggle, TRUE);
}

static void show_status_menu(gint h, gint rx, gint ry)
{
    GSList *it;

    if (!shelf_menu) return;
    if (h == HIT_NET && config_shelf_network) {
        sys_menu_begin();
        network_menu();
    } else if (h == HIT_VOL && config_shelf_volume) {
        sys_menu_begin();
        volume_menu();
    } else if (h == HIT_POWER && config_shelf_power) {
        sys_menu_begin();
        for (it = config_shelf_power; it; it = g_slist_next(it)) {
            ObShelfPower *p = it->data;
            sys_menu_add(p->name, p->command, TRUE);
        }
    } else if (h == HIT_BATT && S.batt_pct >= 0) {
        gchar *l;
        sys_menu_begin();
        l = g_strdup_printf("%d%%, %s", S.batt_pct,
                            S.batt_charging ? "charging" : "on battery");
        sys_menu_info(l);
        g_free(l);
    } else {
        return;
    }
    show_menu(SHELF_MENU_NAME, rx, ry, NULL);
    /* read them again for the next time */
    refresh_status_later(NULL);
}

static void show_tile_menu(Tile *t, gint rx, gint ry)
{
    gchar *cmd = NULL;
    ObMenuEntry *e;

    /* one that only starts has nothing to do yet */
    if (!shelf_menu || (!t->pin && !t->client)) return;
    sys_menu_begin();
    menu_pin = t->pin;
    menu_client = t->client;
    if (t->client) {
        cmd = tile_command(t);
        g_ptr_array_add(sys_cmds, g_strdup(cmd ? cmd : ""));
        e = menu_add_normal(shelf_menu, SM_AGAIN, _("New window"), NULL,
                            FALSE);
        e->data.normal.enabled = cmd && *cmd;
    } else
        menu_add_normal(shelf_menu, SM_OPEN, _("Open"), NULL, FALSE);
    if (t->pin)
        menu_add_normal(shelf_menu, SM_UNPIN, _("Unpin from dock"), NULL, FALSE);
    else {
        /* nothing to keep without a way to start it */
        e = menu_add_normal(shelf_menu, SM_PIN, _("Pin to dock"), NULL, FALSE);
        e->data.normal.enabled = cmd != NULL;
    }
    g_free(cmd);
    if (t->client) {
        menu_add_separator(shelf_menu, -1, NULL);
        menu_add_submenu(shelf_menu, SM_WINDOW, "client-menu");
    }
    show_menu(SHELF_MENU_NAME, rx, ry, t->client);
}

/* Left click on a tile: start it, or focus it, or minimise it */
static void tile_click(Tile *t)
{
    ObClient *c = t->client;

    if (!c) {
        if (t->pin) {
            GSList *it, *next;
            for (it = S.alerts; it; it = next) {
                Alert *a = it->data;
                next = g_slist_next(it);
                if (a->client || !alert_of_pin(a, t->pin)) continue;
                S.alerts = g_slist_delete_link(S.alerts, it);
                alert_free(a);
            }
            start_pin(t->pin);
        }
        return;
    }
    if (!g_list_find(client_list, c)) return;
    if (c == focus_client && !c->iconic)
        client_iconify(c, TRUE, TRUE, TRUE);
    else
        /* one on another desktop is here for wanting attention: go there */
        client_activate(c, TRUE, listed(c), TRUE, TRUE, TRUE);
}

/* Drops a dragged pin where another one is */
static void move_pin(gint from, gint to)
{
    Tile *a = &g_array_index(S.tiles, Tile, from - 1);
    Tile *b = &g_array_index(S.tiles, Tile, to - 1);
    ObShelfPin *p = a->pin;
    gint at;

    if (!p || !b->pin || p == b->pin) return;
    at = g_slist_index(config_shelf_pins, b->pin);
    config_shelf_pins = g_slist_remove(config_shelf_pins, p);
    config_shelf_pins = g_slist_insert(config_shelf_pins, p, at);
    pins_changed();
}

void shelf_cancel_input(void)
{
    panel_close();
    S.press = 0;
    S.dragging = FALSE;
}

/* Where the tile held down is now, or 0 once it is gone */
static gint pressed_tile(void)
{
    guint i;

    for (i = 0; S.press && i < S.tiles->len; ++i) {
        const Tile *t = &g_array_index(S.tiles, Tile, i);
        if (t->pin == S.press_pin && (t->pin || (t->client &&
                                                 t->client == S.press_client)))
            return i + 1;
    }
    return 0;
}

gboolean shelf_input(const ObInputEvent *e)
{
    gint h;

    if (PN.win && panel_input(e)) return TRUE;
    if (P.win && e->over == (guintptr)P.win) {
        preview_input(e);
        return TRUE;
    }
    if (I.win && e->over == (guintptr)I.win) {
        info_input(e);
        return TRUE;
    }
    if (!S.win || e->over != (guintptr)S.win) return FALSE;
    /* the tile under the pointer is one that there is */
    if (S.tiles_old) tick(NULL);
    if (S.tiles_old) { place(); paint(); }

    switch (e->type) {
    case OB_INPUT_MOTION:
        h = hit(e->x, e->y);
        if (S.press && ABS(e->x - S.press_x) > 6) S.dragging = TRUE;
        info_hover(S.dragging ? INFO_NONE : info_at(e->x, e->y));
        if (S.dragging) preview_close();
        else if (h != S.hover)
            preview_hover(h > 0 ? &g_array_index(S.tiles, Tile, h - 1) :
                          NULL);
        if (h != S.hover) { S.hover = h; paint(); }
        break;
    case OB_INPUT_BUTTON_RELEASE:
        if (e->button == 1 && S.press) {
            const gint from = pressed_tile();
            S.press = 0;
            h = hit(e->x, e->y);
            if (!from) {
                /* nothing to do any more */
            } else if (!S.dragging) {
                if (h == from) tile_click(&g_array_index(S.tiles, Tile, from - 1));
            } else if (h > 0) {
                move_pin(from, h);
            }
            S.dragging = FALSE;
        }
        break;
    case OB_INPUT_LEAVE:
        preview_hover(NULL);
        info_hover(INFO_NONE);
        if (S.hover != -1) { S.hover = -1; paint(); }
        break;
    case OB_INPUT_BUTTON_PRESS:
        h = hit(e->x, e->y);
        /* the click is the answer: not again until the pointer changes
           tiles */
        preview_close();
        if (info_at(e->x, e->y) == INFO_NONE) info_close();
        if (h == HIT_KITTY) {
            if (e->button == 1) {
                shelf_kitty_toggle(S.wx + S.kitty_x, S.wy + S.island_y,
                                   S.kitty_w, ISLAND_H);
            } else if (e->button == 3 && shelf_kitty_present()) {
                gchar *stop = shelf_kitty_command("Stop");
                gchar *quit = shelf_kitty_command("Quit");
                sys_menu_begin();
                sys_menu_add(_("Stop task"), stop,
                             !strcmp(shelf_kitty_state(), "working"));
                sys_menu_add(_("Quit Kitty"), quit, TRUE);
                g_free(stop);
                g_free(quit);
                show_menu(SHELF_MENU_NAME, S.wx + S.kitty_x,
                          S.wy + S.island_y - MENU_GAP, NULL);
            }
        } else if (h == 0 && e->button == 1 && config_shelf_launcher &&
            *config_shelf_launcher) {
            /* where to open: over the tile, above the shelf */
            gchar *cmd = g_strdup_printf("export LUMEN_SHELF_X=%d "
                                         "LUMEN_SHELF_Y=%d; %s",
                                         S.wx + S.dock_x,
                                         S.wy + S.island_y - MENU_GAP,
                                         config_shelf_launcher);
            session_until = 0;
            apps_press();
            launch(cmd);
            g_free(cmd);
        } else if (h == 0 && (e->button == 1 || e->button == 3)) {
            show_menu("root-menu", S.wx + S.dock_x,
                      S.wy + S.island_y - MENU_GAP, NULL);
        } else if (h == HIT_CLOCK) {
            if (e->button == 1 || e->button == 3) panel_open(&cal_panel);
        } else if (h == HIT_BT) {
            if (e->button == 1 || e->button == 3) panel_open(&bt_panel);
        } else if (h == HIT_LAN || (h == HIT_NET && own_network())) {
            if (e->button == 1 || e->button == 3) {
                E.from_lan = h == HIT_LAN;
                panel_open(&net_panel);
            }
        } else if (h <= HIT_NET && h >= HIT_LAN) {
            guint b = e->button;
            if (h == HIT_VOL && config_shelf_volume) {
                const gchar *cmd = b == 2 ? config_shelf_volume->toggle :
                                   b == 4 ? config_shelf_volume->up :
                                   b == 5 ? config_shelf_volume->down : NULL;
                if (own_volume()) {
                    if (b == 1 || b == 3) panel_open(&volume_panel);
                    else if (b == 2) audio_toggle_mute(OB_AUDIO_OUTPUT);
                    else if (b == 4) step_volume(OB_AUDIO_OUTPUT, 5);
                    else if (b == 5) step_volume(OB_AUDIO_OUTPUT, -5);
                } else if (cmd) {
                    launch(cmd);
                    g_timeout_add(200, refresh_status_later, NULL);
                } else if (b == 1 || b == 3)
                    show_status_menu(h, e->root_x,
                                     S.wy + S.island_y - MENU_GAP);
            } else if (b == 1) {
                show_status_menu(h, e->root_x,
                                 S.wy + S.island_y - MENU_GAP);
            }
        } else if (h <= HIT_TRAY) {
            ObTrayItem *it = tray_nth(HIT_TRAY - h);
            if (it) tray_item_button(it, e->button, e->root_x, e->root_y);
        } else if (h <= HIT_PREV && e->button == 1) {
            media_button(h);
        } else if (h > 0) {
            Tile *t = &g_array_index(S.tiles, Tile, h - 1);
            if (e->button == 3) {
                show_tile_menu(t, S.wx + t->x, S.wy + S.island_y - MENU_GAP);
            } else if (e->button == 1) {
                /* acts on release: a drag moves a pin instead */
                S.press = h;
                S.press_pin = t->pin;
                S.press_client = t->client;
                S.press_x = e->x;
                S.dragging = FALSE;
            }
        }
        break;
    default:
        break;
    }
    return TRUE;
}
