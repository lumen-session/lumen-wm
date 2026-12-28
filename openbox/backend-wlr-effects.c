/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-effects.c for the Lumen window manager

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


/* What picom does on X11, with OpenGL: glass behind what is translucent, that
   blurs and has edges as a lens, shadows, round corners, windows that flow
   like silk when dragged, and turn to dust when they close
   (backend-wlr-cloth.c has how those move). wlroots' GLES2 renderer draws each node of the scene at once,
   so a node put right below a window, told as soon as it was drawn
   (output_sample), finds in the framebuffer just what is under the window:
   it blurs that and draws it back. A window that bends or blows away is first
   drawn into a picture, which a node over it draws bent; the window itself is
   made clear only while an output is drawn, so nothing else notices, neither
   the pointer nor its client; popups fade in the same way, and a picture of
   one that went fades out. Windows without the focus have a little black over
   them. Round corners are put back as they were before
   the window was drawn, and shadows are pictures around it. The settings are
   picom.conf's, so there is one place for them, and are followed as they
   change. With another renderer, or without shaders, none of
   this shows. */

#include "backend-wlr-int.h"
#include "backend-wlr-cloth.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>
#include <drm_fourcc.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/transform.h>
#ifdef USE_XWAYLAND
#include <wlr/xwayland.h>
#endif

#include "openbox/config.h"
#include "openbox/moveresize.h"

#ifdef HAVE_GLES2
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <wlr/render/gles2.h>

#define MAX_LEVELS 5
/* the edge of glass bends what is behind it by up to BEND, in the layout's
   pixels, with blur-refraction at 1; and these are what that, how wide the
   edge is and how far its colours part are unless set */
#define BEND 200.0
#define BLUR_REFRACTION 0.5
#define REFRACTION_WIDTH 48
#define REFRACTION_COLOR 0.3
/* water: how much and how fast it moves unless set, how far it moves what is
   behind at most, in the layout's pixels, and every how many ms it does. After
   so many seconds it begins again, with no jump: the turns of its waves and of
   its light, whole ones every RIPPLE_TURN seconds, fit in it */
#define RIPPLE_STRENGTH 0.5
#define RIPPLE_SPEED 1.0
#define RIPPLE_REACH "46.0"
#define RIPPLE_EVERY 16
#define RIPPLE_TURN "64.0"
#define RIPPLE_AGAIN 4096
/* the radius of the shelf's islands, the start menu and notifications */
#define ISLAND_RADIUS 16
/* RADIUS in kitty/widget.py */
#define BUBBLE_RADIUS 12
/* silk is cut into cells this large, narrower across for round pleats */
#define SILK_CELL_W 8
#define SILK_CELL_H 24
/* a window opening over dust hides it in so many us */
#define DUST_CUT 120000
/* windows turning to dust at once, as each is a lot to draw */
#define MAX_DUST 6
/* as in picom.conf: to the taskbar and back, opening, hidden where it is, the
   start menu up and down, popups in and out, and from a size to another at
   most, in us; and how long to wait for a client to draw its new size */
#define FLY_TIME 170000
#define OPEN_TIME 200000
#define LEAVE_TIME 110000
#define RISE_TIME 280000
#define SINK_TIME 160000
#define FADE_IN_TIME 100000
#define FADE_OUT_TIME 70000
#define SIZE_TIME 180000
#define SIZE_WAIT 150000
/* popups come from so many pixels above */
#define FADE_SLIDE 6
/* no window that draws its own frame has rounder corners */
#define OWN_RADIUS 24

struct _WlrGlass {
    struct wlr_scene_buffer *node;
    WlrSurface *client;         /* its own alpha shapes the glass, or... */
    gint width, height;
    gfloat radius;              /* ...round corners do */
    gfloat seed[2];             /* where its water is */
    struct wl_listener sample, destroy;
    WlrGlass **owner;           /* what points here */
};

/* the parts of a shadow: four corners and four sides, cut from one picture
   that fits windows of any size */
struct _WlrShadow {
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *part[8];
    gint corner;
};

typedef struct {
    WlrCorners *of;
    struct wlr_scene_buffer *under, *over;
    struct wl_listener copy, restore;
} Corner;

struct _WlrCorners {
    WlrCanvas *canvas;
    WlrCorners **owner;                     /* what points here */
    WlrSurface *client;                     /* its own alpha shapes them */
    gint radius;
    struct wlr_scene_tree *under, *over;    /* the window is between them */
    struct wl_listener destroy;             /* over is in the client's tree */
    Corner corner[4];
};

/* a window without the focus is a little darker */
struct _WlrDim {
    WlrDim **owner;                         /* what points here */
    struct wlr_scene_tree *tree;            /* over the client */
    struct wlr_scene_buffer *node;
    /* a client that draws its own frame isn't darker outside of its round
       corners */
    WlrCorners *corners;
    struct wl_listener destroy;
};

typedef struct {
    GLuint id;
    GLint tex, mask, norm, offset, target, size, radius, scale, mask_box,
        opacity, whole, blurred, origin, body, lens, sharp, ratio, turn, bending,
        edge_width, parting, clear, ripple, phase, seed, was, was_box, mixing, seen,
        frame, frame_width;
} Program;

enum { A_DST, A_SRC, A_POS };

typedef struct {
    GLuint tex, fbo;
    gint w, h;
} Level;

/* a window that bends, turns to dust, goes to the taskbar, comes back from
   it, opens, is hidden where it is, or goes from one size to another; and the
   start menu, that rises and sinks */
typedef enum {
    SILK, DUST, HIDE, SHOW, OPEN, LEAVE, RISE, SINK, SIZE
} EffectKind;

typedef struct {
    EffectKind kind;
    WlrCanvas *canvas;                  /* its frame; NULL once it is gone */
    const WlrCanvas *gone;              /* the one that was hidden */
    struct wlr_scene_buffer *node;      /* draws it */
    struct wl_listener sample;
    struct lw_cloth cloth;
    struct lw_dust dust;
    gint64 since, last, cut;            /* us; when the dust is to go away */
    gfloat fade;                        /* how much of the dust shows */
    gint x, y, width, height;           /* the window, in the layout */
    /* its picture, larger than it by what it draws around itself */
    struct wlr_box pic;
    struct wlr_buffer *buffer;
    struct wlr_texture *texture;
    gint buffer_w, buffer_h;
    gboolean glass;
    struct wlr_box lens;                /* where it is, in the window */
    gint lens_radius;
    gfloat whole;                       /* as glass_whole() says */
    gfloat seed[2];
    gint radius;                        /* of its corners */
    gint frame_width;                   /* of the line along them */
    gfloat frame[4];
    /* all but SILK and DUST: where the window shows now, and how much */
    struct wlr_fbox at;
    gfloat seen;
    /* how far from its place it began, and is, from 0 to 1 */
    gdouble start, far;
    /* SIZE: where it was, with the picture it had there, which goes away
       since its client drew the new size */
    struct wlr_fbox from;
    gboolean waiting;                   /* not to be resized yet */
    gint64 time, drawn;
    gfloat mixing;
    struct wlr_box was_pic, was_lens;
    gint was_width, was_height;
    struct wlr_buffer *was_buffer;
    struct wlr_texture *was;
} Effect;

/* a popup that comes, or the picture of one that went */
typedef struct {
    struct wlr_scene_tree *tree;
    gconstpointer who;                  /* it, should it come again */
    gboolean gone;
    gint64 made, since;                 /* us; since it was first drawn */
    gfloat from, seen;                  /* how much shows */
    gint slid;                          /* while an output is drawn */
    WlrGlass *glass;                    /* the picture's */
    struct wl_listener destroy;
} Fade;

/* what is clear while an output is drawn */
typedef struct {
    struct wlr_scene_node *node;
    gfloat opacity;                     /* a buffer's */
    gfloat color[4];                    /* a rectangle's */
} Hidden;

static struct wlr_allocator *allocator;
static GList *effects;
static GList *fades;
static GArray *hidden;
static gdouble silk;                    /* its strength; 0: none */
static gdouble dust_time;               /* seconds; 0: none */
/* which animations there are: of windows, the start menu and popups */
static gboolean flies, returns, opens, leaves, resizes;
static gboolean rises, sinks, fades_in, fades_out;
static gdouble dim;                     /* without the focus; 0: as with it */
static struct wlr_renderer *renderer;
static GList *glasses;
static GList *rounded;                  /* WlrCorners */
/* programs and textures are there; made in the first draw */
static gboolean ready, failed;
static Program copy, down, up;
static Program cornered[3];             /* round, by a mask: 2D, external */
static Program final[3];                /* no mask, 2D, external */
static Program mesh[2];                 /* 2D, external */
static Level behind, levels[MAX_LEVELS + 1];
static gboolean effects_on;             /* the renderer can */
static gint iterations;                 /* 0: no blur */
static gfloat offset;
static gdouble refraction;              /* 0: none */
static gdouble refraction_width, refraction_color;
static gdouble ripple, ripple_speed;    /* water; 0: still */
static gdouble ripple_phase;            /* seconds, at that speed */
static gint64 ripple_last;              /* when that was */
static guint ripple_id;
static struct {
    gboolean on;
    gint radius, x, y;                  /* x, y: how far it falls */
    gdouble opacity;
} shade;
static gint corner_radius;
static GHashTable *shadows;             /* pictures by corner radius */
static Level corner_copy[4];            /* what was under each corner... */
static const Corner *copied[4];         /* ...of this window */
static struct wlr_box copied_box[4];
static GFileMonitor *monitor;
static guint reload_id;

static gboolean has_glass(void)
{
    return iterations || refraction || ripple;
}

/* settings */

/* they are read as bytes: a comment may be in any encoding */
#define PICOM_REGEX G_REGEX_RAW
/* a number, that is not negative */
#define PICOM_NUMBER "([0-9.]+(?:[eE][-+]?[0-9]+)?)"
/* conditions in more parentheses than these are not read, nor all of them the
   stack */
#define PICOM_DEEP 64

/*! What comes after the string that begins at p. */
static const gchar *string_end(const gchar *p)
{
    for (++p; *p && *p != '"'; ++p)
        if (*p == '\\' && p[1]) ++p;
    return *p ? p + 1 : p;
}

/*! The settings without their comments, that lumen-settings also turns the
  animations off with; what is in quotes stays. */
static gchar *picom_plain(const gchar *text)
{
    GString *plain = g_string_new(NULL);
    const gchar *p = text, *end;

    while (*p) {
        if (*p == '#' || (*p == '/' && p[1] == '/'))
            end = p + strcspn(p, "\n");
        else if (*p == '/' && p[1] == '*') {
            end = strstr(p + 2, "*/");
            end = end ? end + 2 : p + strlen(p);
        } else {
            end = *p == '"' ? string_end(p) : p + 1;
            g_string_append_len(plain, p, end - p);
        }
        p = end;
    }
    return g_string_free(plain, FALSE);
}

/*! At the start of a line, as rules have some of the same. NULL if it is not
  there. */
static gchar *picom_setting(const gchar *text, const gchar *name)
{
    gchar *pattern = g_strdup_printf("^%s\\s*[=:]\\s*\"?([^\";#\\s]+)",
                                     name);
    GRegex *re = g_regex_new(pattern, G_REGEX_MULTILINE | PICOM_REGEX, 0,
                                 NULL);
    GMatchInfo *m;
    gchar *value = NULL;

    if (g_regex_match(re, text, 0, &m)) value = g_match_info_fetch(m, 1);
    g_match_info_free(m);
    g_regex_unref(re);
    g_free(pattern);
    return value;
}

static gdouble picom_number(const gchar *text, const gchar *name,
                            gdouble otherwise, gdouble low, gdouble high)
{
    gchar *v = picom_setting(text, name), *end;
    gdouble n;

    if (!v) return otherwise;
    n = g_ascii_strtod(v, &end);
    if (end == v || !(n >= low)) n = end == v ? otherwise : low;
    g_free(v);
    return MIN(n, high);
}

static gboolean picom_is(const gchar *text, const gchar *name,
                         const gchar *what)
{
    gchar *v = picom_setting(text, name);
    const gboolean is = v && !strcmp(v, what);

    g_free(v);
    return is;
}

/* a window as the rules see it: one of each sort is asked about */
typedef struct {
    const gchar *type, *app;
    gboolean popup, minimized;
} Sort;

/* a rule, as { match = "..."; dim = 0.1; } */
typedef struct {
    gchar *match;               /* NULL: all windows */
    gchar *body;
} Rule;

static void rule_free(gpointer data)
{
    Rule *r = data;

    g_free(r->match);
    g_free(r->body);
    g_free(r);
}

/*! The rule whose settings are at body. */
static Rule *rule_new(const gchar *body, gsize length)
{
    GRegex *re = g_regex_new("\\bmatch\\s*[=:]\\s*\"", PICOM_REGEX, 0, NULL);
    Rule *r = g_new0(Rule, 1);
    GMatchInfo *m;
    gint at;

    r->body = g_strndup(body, length);
    if (g_regex_match(re, r->body, 0, &m) &&
        g_match_info_fetch_pos(m, 0, NULL, &at))
    {
        GString *match = g_string_new(NULL);
        const gchar *p = r->body + at - 1;

        /* strings one after another are one */
        for (; *p == '"'; p += strspn(p, " \t\r\n")) {
            const gchar *const end = string_end(p);

            for (++p; p < end && *p != '"'; ++p) {
                if (*p == '\\' && p[1]) ++p;
                g_string_append_c(match, *p);
            }
            p = end;
        }
        r->match = g_string_free(match, FALSE);
    }
    g_match_info_free(m);
    g_regex_unref(re);
    return r;
}

/*! All that rules = ( ... ) has. */
static GPtrArray *picom_rules(const gchar *text)
{
    GRegex *re = g_regex_new("^\\s*rules\\s*[=:]\\s*\\(",
                             G_REGEX_MULTILINE | PICOM_REGEX, 0, NULL);
    GPtrArray *rules = g_ptr_array_new_with_free_func(rule_free);
    const gchar *p = "", *body = NULL;
    GMatchInfo *m;
    gint at, deep = 0;

    if (g_regex_match(re, text, 0, &m) &&
        g_match_info_fetch_pos(m, 0, NULL, &at))
        p = text + at;
    g_match_info_free(m);
    g_regex_unref(re);
    while (*p && (deep || *p != ')')) {
        if (*p == '"') {
            p = string_end(p);
            continue;
        }
        if (*p == '{' && !deep++)
            body = p + 1;
        else if (*p == '}' && deep && !--deep)
            g_ptr_array_add(rules, rule_new(body, p - body));
        ++p;
    }
    return rules;
}

static void skip(const gchar **p, const gchar *chars)
{
    *p += strspn(*p, chars);
}

/*! One condition, as class_g = 'kitty' or fullscreen. What isn't known of a
  sort of window isn't so. */
static gboolean rule_test(const gchar **p, const Sort *s)
{
    const gchar *const letters = G_CSET_a_2_z G_CSET_A_2_Z G_CSET_DIGITS "_";
    const gchar *is = NULL;
    gchar *name, *op, *value = NULL;
    gsize n = strspn(*p, letters);
    gboolean yes = FALSE, not = FALSE;

    name = g_strndup(*p, n);
    *p += n;
    /* which of a property's values */
    if (**p == '@' || **p == '[' || **p == ':')
        skip(p, "@[]*:" G_CSET_a_2_z G_CSET_DIGITS);
    skip(p, " \t\n");
    n = strspn(*p, "!=^*~%?<>");
    op = g_strndup(*p, n);
    *p += n;
    skip(p, " \t\n");
    if (*op && (**p == '\'' || **p == '"')) {
        const gchar q = *(*p)++;

        n = strcspn(*p, q == '"' ? "\"" : "'");
        value = g_strndup(*p, n);
        *p += n + ((*p)[n] != 0);
    } else if (*op) {
        not = **p == '0' || g_str_has_prefix(*p, "false");
        skip(p, letters);
    }

    if (!strcmp(name, "window_type")) is = s->type;
    else if (!strcmp(name, "class_g")) is = s->app;
    else if (!strcmp(name, "override_redirect") && !value) yes = s->popup;
    else if (!strcmp(name, "_NET_WM_STATE") && s->minimized)
        is = "_NET_WM_STATE_HIDDEN";
    if (is && value) {
        gchar *any = strchr(op, '?') ? g_ascii_strdown(is, -1) : NULL;

        if (any) {
            gchar *lower = g_ascii_strdown(value, -1);

            g_free(value);
            value = lower;
            is = any;
        }
        yes = strchr(op, '^') ? g_str_has_prefix(is, value) :
            strchr(op, '*') ? strstr(is, value) != NULL :
            strchr(op, '%') ? g_pattern_match_simple(value, is) :
            strchr(op, '~') ? g_regex_match_simple(value, is, PICOM_REGEX, 0) :
            !strcmp(is, value);
        g_free(any);
    }
    if (*op == '!') yes = !yes;
    if (not) yes = !yes;
    g_free(name);
    g_free(op);
    g_free(value);
    return yes;
}

/*! What a rule's match says of a window; it is in so many parentheses. */
static gboolean rule_matches(const gchar **p, const Sort *s, gint deep)
{
    gboolean any = FALSE, all = TRUE;

    for (;;) {
        const gchar *const from = *p;
        gboolean no = FALSE, yes;

        for (skip(p, " \t\n"); **p == '!'; skip(p, " \t\n")) {
            no = !no;
            ++*p;
        }
        if (**p == '(') {
            if (deep >= PICOM_DEEP) {
                *p += strlen(*p);
                return FALSE;
            }
            ++*p;
            yes = rule_matches(p, s, deep + 1);
            if (**p == ')') ++*p;
        } else
            yes = rule_test(p, s);
        all = all && yes != no;
        skip(p, " \t\n");
        if (g_str_has_prefix(*p, "||")) {
            any = any || all;
            all = TRUE;
        } else if (!g_str_has_prefix(*p, "&&") || *p == from)
            return any || all;
        *p += 2;
    }
}

/*! What the last rule for such windows that has the pattern says in its
  parentheses, NULL if none does; and which rule that is. */
static gchar *picom_rule(const GPtrArray *rules, const Sort *s,
                         const gchar *pattern, gint *which)
{
    GRegex *re = g_regex_new(pattern, PICOM_REGEX, 0, NULL);
    gchar *value = NULL;
    guint i;

    for (i = rules->len; i-- > 0 && !value;) {
        const Rule *r = g_ptr_array_index(rules, i);
        const gchar *p = r->match;
        GMatchInfo *m;

        if (g_regex_match(re, r->body, 0, &m) &&
            (!p || rule_matches(&p, s, 0)))
        {
            value = g_match_info_fetch(m, 1);
            if (which) *which = i;
        }
        g_match_info_free(m);
    }
    g_regex_unref(re);
    return value;
}

/*! Which rule has the animation of such windows for that; -1: none. */
static gint picom_animates(const GPtrArray *rules, const Sort *s,
                           const gchar *trigger)
{
    gchar *pattern = g_strdup_printf(
        "\\btriggers\\s*[=:]\\s*(?:[\\[(][^\\])]*)?\"(%s)\"", trigger);
    gint which = -1;

    g_free(picom_rule(rules, s, pattern, &which));
    g_free(pattern);
    return which;
}

static gchar *picom_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "picom", "picom.conf",
                            NULL);
}

static void read_settings(void)
{
    /* picom's own, by blur-strength */
    static const struct { gint iterations; gfloat offset; } strengths[] = {
        { 1, 1.25 }, { 1, 2.25 }, { 2, 2.00 }, { 2, 3.00 }, { 2, 4.25 },
        { 3, 2.50 }, { 3, 3.25 }, { 3, 4.25 }, { 3, 5.50 }, { 4, 3.25 },
        { 4, 4.00 }, { 4, 5.00 }, { 4, 6.00 }, { 4, 7.25 }, { 4, 8.25 },
        { 5, 4.50 }, { 5, 5.25 }, { 5, 6.25 }, { 5, 7.25 }, { 5, 8.50 }
    };
    static const Sort window = { "normal", "", FALSE, FALSE };
    static const Sort minimized = { "normal", "", FALSE, TRUE };
    static const Sort popup = { "popup_menu", "", TRUE, FALSE };
    static const Sort utility = { "utility", "", FALSE, FALSE };
    static const Sort start = { "utility", "Lumen-start", FALSE, FALSE };
    gchar *path = picom_path(), *text = NULL, *v;
    GPtrArray *rules;
    gint strength;

    /* without it, only the glass */
    if (!g_file_get_contents(path, &text, NULL, NULL)) text = g_strdup("");
    v = text;
    text = picom_plain(v);
    g_free(v);
    rules = picom_rules(text);
    strength = picom_number(text, "blur-strength", 6, 0,
                            G_N_ELEMENTS(strengths));
    if (picom_is(text, "blur-method", "none")) strength = 0;
    refraction = picom_number(text, "blur-refraction", BLUR_REFRACTION, 0, 1);
    refraction_width = picom_number(text, "blur-refraction-width",
                                    REFRACTION_WIDTH, 1, 400);
    refraction_color = picom_number(text, "blur-refraction-color",
                                    REFRACTION_COLOR, 0, 1);
    ripple = picom_is(text, "blur-ripple", "true") ?
        picom_number(text, "blur-ripple-strength", RIPPLE_STRENGTH, 0, 1) : 0;
    ripple_speed = picom_number(text, "blur-ripple-speed", RIPPLE_SPEED, 0,
                                5);
    silk = picom_is(text, "wobbly-windows", "true") ?
        picom_number(text, "wobbly-strength", 0.75, 0, 3) : 0;
    dust_time = dim = 0;
    if ((v = picom_rule(rules, &window, "\\bdust\\s*[=:]\\s*\\{[^}]*?"
                        "\\bduration\\s*[=:]\\s*" PICOM_NUMBER, NULL)))
        dust_time = CLAMP(g_ascii_strtod(v, NULL), 0, 10);
    g_free(v);
    if ((v = picom_rule(rules, &window, "(?:^|[;,\\s])dim\\s*[=:]\\s*" PICOM_NUMBER,
                        NULL)))
        dim = CLAMP(g_ascii_strtod(v, NULL), 0, 1);
    g_free(v);
    opens = picom_animates(rules, &window, "open") >= 0;
    leaves = picom_animates(rules, &window, "hide") >= 0;
    returns = picom_animates(rules, &window, "show") >= 0;
    resizes = picom_animates(rules, &window, "geometry") >= 0;
    /* those with a rule of their own */
    flies = picom_animates(rules, &minimized, "hide") !=
        picom_animates(rules, &window, "hide");
    fades_in = picom_animates(rules, &popup, "open") >= 0;
    fades_out = picom_animates(rules, &popup, "close") >= 0;
    rises = picom_animates(rules, &start, "open") !=
        picom_animates(rules, &utility, "open");
    sinks = picom_animates(rules, &start, "close") !=
        picom_animates(rules, &utility, "close");
    corner_radius = picom_number(text, "corner-radius", 0, 0, 100);
    /* the defaults are picom's; an offset of minus the radius centres it */
    shade.on = picom_is(text, "shadow", "true");
    shade.radius = picom_number(text, "shadow-radius", 12, 0, 100);
    shade.opacity = picom_number(text, "shadow-opacity", 0.75, 0, 1);
    shade.x = shade.radius + picom_number(text, "shadow-offset-x", -15,
                                          -200, 200);
    shade.y = shade.radius + picom_number(text, "shadow-offset-y", -15,
                                          -200, 200);
    if (!shade.radius || !shade.opacity) shade.on = FALSE;
    iterations = strength ? strengths[strength - 1].iterations : 0;
    offset = strength ? strengths[strength - 1].offset : 0;
    g_ptr_array_free(rules, TRUE);
    g_free(text);
    g_free(path);
}

/* OpenGL */

static const gchar vertex_src[] =
    "attribute vec2 dst, src, pos;\n"
    "uniform vec2 target;\n"
    "varying vec2 uv, at;\n"
    "void main() {\n"
    "    uv = src;\n"
    "    at = pos;\n"
    "    gl_Position = vec4(dst / target * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

/* NVIDIA has highp without saying so in GL_FRAGMENT_PRECISION_HIGH, and
   mediump is 16 bits there: shader() asks and defines HAS_HIGHP */
#define FRAGMENT                                        \
    "#if defined(GL_FRAGMENT_PRECISION_HIGH) || defined(HAS_HIGHP)\n" \
    "precision highp float;\n"                          \
    "#else\n"                                           \
    "precision mediump float;\n"                        \
    "#endif\n"                                          \
    "varying vec2 uv, at;\n"                            \
    "uniform sampler2D tex;\n"                          \
    "uniform vec2 norm;\n"                              \
    "uniform float offset;\n"

/* what may not be looked at (outside of the glass, or under a window above
   it, where the framebuffer has other things) stays at alpha 0, and the end
   divides by the alpha */
static const gchar copy_src[] = FRAGMENT
    "void main() { gl_FragColor = vec4(texture2D(tex, uv).rgb, 1.0); }\n";

/* dual kawase, as picom's */
static const gchar down_src[] = FRAGMENT
    "void main() {\n"
    "    vec2 o = offset * norm * 0.5;\n"
    "    gl_FragColor = (texture2D(tex, uv) * 4.0 +\n"
    "        texture2D(tex, uv - o) + texture2D(tex, uv + o) +\n"
    "        texture2D(tex, uv + vec2(o.x, -o.y)) +\n"
    "        texture2D(tex, uv - vec2(o.x, -o.y))) / 8.0;\n"
    "}\n";

#define UPSAMPLE                                                    \
    "vec4 upsample(sampler2D tex, vec2 uv) {\n"                                           \
    "    vec2 o = offset * norm;\n"                                 \
    "    return (texture2D(tex, uv + vec2(-o.x, 0.0)) +\n"          \
    "        texture2D(tex, uv + vec2(o.x, 0.0)) +\n"               \
    "        texture2D(tex, uv + vec2(0.0, o.y)) +\n"               \
    "        texture2D(tex, uv + vec2(0.0, -o.y)) +\n"              \
    "        texture2D(tex, uv + vec2(-0.5, 0.5) * o) * 2.0 +\n"    \
    "        texture2D(tex, uv + vec2(0.5, 0.5) * o) * 2.0 +\n"     \
    "        texture2D(tex, uv + vec2(0.5, -0.5) * o) * 2.0 +\n"    \
    "        texture2D(tex, uv + vec2(-0.5, -0.5) * o) * 2.0) / 12.0;\n" \
    "}\n"

static const gchar up_src[] = FRAGMENT UPSAMPLE
    "void main() { gl_FragColor = upsample(tex, uv); }\n";

/* the glass itself, over what blur_behind() left */
#define LENS UPSAMPLE \
    "uniform float bending, edge_width, parting, clear;\n" \
    "uniform sampler2D sharp;\n" \
    "uniform vec2 ratio;\n" \
    "uniform mat2 turn;\n" \
    /* what is behind some way from p, in the layout */ \
    "vec4 behind(vec2 p, vec2 way) {\n" \
    "    p += turn * way * 0.5 * norm;\n" \
    "    return clear > 0.0 ? texture2D(sharp, p * ratio) :\n" \
    "        upsample(tex, p);\n" \
    "}\n" \
    /* water: how steep it is at p, by waves that each push the next ones \
       around, so that they never look like rings or rows */ \
    "uniform float ripple, phase;\n" \
    "uniform vec2 seed;\n" \
    "vec2 slope(vec2 p) {\n" \
    "    float t = phase * 6.2831853 / " RIPPLE_TURN ", k = 0.017, a = 0.34;\n" \
    "    vec2 d = vec2(0.8, 0.6), g = vec2(0.0);\n" \
    "    for (int i = 0; i < 5; ++i) {\n" \
    "        g += d * a * cos(dot(p + g * 40.0, d) * k + float(i) * 1.7 +\n" \
    "                         floor(76.0 * sqrt(k) + 0.5) * t);\n" \
    "        d = mat2(-0.6, 0.8, -0.8, -0.6) * d;\n" \
    "        k *= 1.36;\n" \
    "        a *= 0.78;\n" \
    "    }\n" \
    "    return g;\n" \
    "}\n" \
    /* the light it gathers behind it, a net of bright threads as at the \
       bottom of a pool: a point is folded over and over, and s is how fast \
       each fold turns */ \
    "float fold(vec2 p, inout vec2 q, float s) {\n" \
    "    s *= phase * 6.2831853 / " RIPPLE_TURN ";\n" \
    "    q = p + vec2(cos(s - q.x) + sin(s + q.y),\n" \
    "                 sin(s - q.y) + cos(s + q.x));\n" \
    "    vec2 w = vec2(sin(q.x + s), cos(q.y + s));\n" \
    /* its weight falls slowly along p, as if from far away */ \
    "    return abs(w.x * w.y) /\n" \
    "        max(length((1.0 - p * 0.00398) * w.yx), 0.001);\n" \
    "}\n" \
    "float net(vec2 p) {\n" \
    "    p = mod(p, 6.2831853);\n" \
    "    vec2 q = p;\n" \
    "    float c = fold(p, q, -13.0);\n" \
    "    c += fold(p, q, -4.0);\n" \
    "    c += fold(p, q, -1.0);\n" \
    "    c += fold(p, q, 1.0);\n" \
    "    c += fold(p, q, 2.0);\n" \
    "    c = abs(1.17 - pow(0.2 + c * 0.159, 1.4));\n" \
    "    c *= c;\n" \
    "    c *= c;\n" \
    "    return min(c * c, 1.5);\n" \
    "}\n" \
    /* mid is from the middle of the glass; more is a bend of its own */ \
    "vec3 lens(vec2 p, vec2 mid, vec2 box, float r, vec2 more) {\n" \
    "    vec4 c = behind(p, vec2(0.0));\n" \
    "    vec3 rgb = c.rgb / max(c.a, 0.001);\n" \
    "    if (bending <= 0.0 && ripple <= 0.0) return rgb;\n" \
    "    vec2 q = abs(mid) - box * 0.5 + r;\n" \
    "    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n" \
    "    float light = 0.0;\n" \
    /* it is calm at the edge, past which there is nothing to look at */ \
    "    if (ripple > 0.0) {\n" \
    "        vec2 g = slope(mid + seed);\n" \
    "        more += g * ripple * smoothstep(0.0, 14.0, -d) *\n" \
    "            " RIPPLE_REACH ";\n" \
    /* seen through the same waves, and turned, or its squares would show */ \
    "        light = net(mat2(0.94, 0.34, -0.34, 0.94) *\n" \
    "                    (mid + seed + g * 40.0) * 0.012);\n" \
    "    }\n" \
    /* its corners are at least as round as the edge is wide, or they'd \
       have a crease */ \
    "    float least = min(box.x, box.y);\n" \
    "    float edge = min(edge_width, least * 0.45);\n" \
    "    float round = max(r, edge);\n" \
    "    vec2 e = max(abs(mid) - box * 0.5 + round, 0.0);\n" \
    "    float t = clamp(1.0 - (round - length(e)) / edge, 0.0, 1.0);\n" \
    "    vec2 n = e / max(length(e), 0.001) * sign(mid);\n" \
    /* it bends most where it ends, but not past its other side */ \
    "    vec2 way = more - n * t * t * t * (t * (t * 6.0 - 15.0) + 10.0) *\n" \
    "        min(bending * BEND, least * 0.8);\n" \
    "    vec4 cr = behind(p, way * (1.0 - 0.3 * parting)),\n" \
    "        cg = behind(p, way),\n" \
    "        cb = behind(p, way * (1.0 + 0.3 * parting));\n" \
    "    vec3 l = vec3(cr.r, cg.g, cb.b) /\n" \
    "        max(vec3(cr.a, cg.a, cb.a), 0.001);\n" \
    /* what a window above hides can't be looked at */ \
    "    rgb = mix(rgb, l, smoothstep(0.1, 0.6,\n" \
    "                                 min(cr.a, min(cg.a, cb.a))));\n" \
    /* and it shines where it faces the light, and across from there */ \
    "    float s = dot(n, vec2(0.7071));\n" \
    "    rgb += (1.0 - smoothstep(0.0, 1.8, -d)) * (0.2 + 0.8 * s * s) *\n" \
    "        min(1.1 * bending, 0.7);\n" \
    /* brighter in the net and a little darker out of it, also with nothing \
       behind */ \
    "    rgb += ripple * (light * (rgb * 0.9 + 0.12) - rgb * 0.12);\n" \
    "    return clamp(rgb, 0.0, 1.0);\n" \
    "}\n"

static const gchar final_src[] = FRAGMENT LENS
    "uniform vec2 size;\n"
    "uniform float radius, scale, opacity;\n"
    "#ifdef MASK\n"
    "uniform MASK mask;\n"
    "uniform vec4 mask_box;\n"
    "uniform float whole;\n"
    "#endif\n"
    "void main() {\n"
    "    vec2 mid = at - size * 0.5;\n"
    "    vec2 q = abs(mid) - size * 0.5 + radius;\n"
    "    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;\n"
    "    float a = radius > 0.0 ? clamp(0.5 - d * scale, 0.0, 1.0) : 1.0;\n"
    "    vec3 rgb = lens(uv, mid, size, radius, vec2(0.0));\n"
    "#ifdef MASK\n"
    /* not behind the soft shadow a client draws around itself */
    "    a *= smoothstep(whole / 8.0, whole,\n"
    "                    texture2D(mask, (at + mask_box.xy) * mask_box.zw).a);\n"
    "#endif\n"
    "    a *= opacity;\n"
    "    gl_FragColor = vec4(rgb * a, a);\n"
    "}\n";

/* how much of a point is on the line along a window's sides, whose inner
   corners are round as well. q: how far it is past the inside of the window's
   corner, from its middle */
#define FRAME \
    "uniform vec4 frame;\n" \
    "uniform float frame_width;\n" \
    "float framed(vec2 q, float radius, float scale) {\n" \
    "    float r = max(radius - frame_width, 0.0);\n" \
    "    vec2 p = q - radius + frame_width + r;\n" \
    "    float d = length(max(p, 0.0)) + min(max(p.x, p.y), 0.0) - r;\n" \
    "    return frame_width > 0.0 ? clamp(0.5 + d * scale, 0.0, 1.0) *\n" \
    "        step(0.0, min(q.x, q.y)) : 0.0;\n" \
    "}\n"

/* what was under a corner, outside of its round, or of what a client drew;
   and the window's line inside of it, which is drawn straight */
static const gchar corner_src[] = FRAGMENT FRAME
    "uniform vec2 size;\n"
    "uniform float radius, scale;\n"
    "#ifdef MASK\n"
    "uniform MASK mask;\n"
    "uniform vec4 mask_box;\n"
    "#endif\n"
    "void main() {\n"
    "#ifdef MASK\n"
    "    float a = 1.0 -\n"
    "        texture2D(mask, (at + mask_box.xy) * mask_box.zw).a;\n"
    "#else\n"
    "    vec2 q = abs(at - size * 0.5) - size * 0.5 + radius;\n"
    "    float d = length(max(q, 0.0)) - radius;\n"
    "    float a = clamp(0.5 + d * scale, 0.0, 1.0);\n"
    "#endif\n"
    "    vec4 c = vec4(texture2D(tex, uv).rgb * a, a);\n"
    "#ifndef MASK\n"
    "    c += frame * framed(q, radius, scale) * (1.0 - a);\n"
    "#endif\n"
    "    gl_FragColor = c;\n"
    "}\n";

/* a window's picture, bent (at.x is how lit it is) or in specks (minus how
   much of each is seen); size is the picture's, in pixels, and body where
   in it the window is, with its shadow around */
static const gchar mesh_src[] = FRAGMENT LENS FRAME
    "uniform PICTURE mask, was;\n"
    "uniform vec2 size, origin;\n"
    "uniform float blurred, radius, mixing, seen, whole;\n"
    "uniform vec4 body, glass, was_box;\n"
    /* mixed with what it was before, as large as it is now */
    "vec4 some(vec2 p) {\n"
    "    vec4 c = texture2D(mask, p);\n"
    "    if (mixing > 0.0)\n"
    "        c = mix(c, texture2D(was, (p * size - body.xy) * was_box.xy +\n"
    "                             was_box.zw), mixing);\n"
    "    return c;\n"
    "}\n"
    "void main() {\n"
    "#ifdef GL_OES_standard_derivatives\n"
    /* where 8x MSAA looks, as the picture's pixels aren't the screen's */
    "    vec2 dx = dFdx(uv) / 16.0, dy = dFdy(uv) / 16.0;\n"
    "    vec4 c = (some(uv + dx - 3.0 * dy) + some(uv - dx + 3.0 * dy) +\n"
    "        some(uv + 5.0 * dx + dy) + some(uv - 3.0 * dx - 5.0 * dy) +\n"
    "        some(uv - 5.0 * dx + 5.0 * dy) + some(uv - 7.0 * dx - dy) +\n"
    "        some(uv + 3.0 * dx + 7.0 * dy) +\n"
    "        some(uv + 7.0 * dx - 7.0 * dy)) / 8.0;\n"
    "    if (at.x >= 0.0) {\n"
    "        vec2 q = min(uv, 1.0 - uv) / max(fwidth(uv), vec2(1e-6));\n"
    "        c *= clamp(min(q.x, q.y), 0.0, 1.0);\n"
    "    }\n"
    "#else\n"
    "    vec4 c = some(uv);\n"
    "#endif\n"
    "    vec2 half_size = body.zw * 0.5;\n"
    "    vec2 r = abs(uv * size - body.xy - half_size) - half_size;\n"
    "    float inside = step(max(r.x, r.y), 0.0);\n"
    "    if (radius > 0.0) {\n"
    "        float f = framed(r + radius, radius, 1.0) * inside;\n"
    "        c = c * (1.0 - f * frame.a) + frame * f;\n"
    "        c *= mix(1.0, clamp(0.5 + radius -\n"
    "            length(max(r + radius, 0.0)), 0.0, 1.0), inside);\n"
    "    }\n"
    "    if (blurred > 0.0) {\n"
    "        float a = (1.0 - c.a) * smoothstep(whole / 8.0, whole, c.a) *\n"
    "            inside;\n"
    /* its folds bend it as well: at.x is their light, 1 where it is flat */
    "        c += vec4(lens((gl_FragCoord.xy - origin) * 0.5 * norm,\n"
    "                       uv * size - glass.xy - glass.zw * 0.5, glass.zw,\n"
    "                       blurred - 1.0, vec2(0.6, 0.8) *\n"
    "                       (at.x - 1.0) * bending * BEND) * a, a);\n"
    "    }\n"
    "    if (at.x < 0.0) c *= -at.x;\n"
    "    else c.rgb = min(c.rgb * at.x, vec3(c.a));\n"
    "    gl_FragColor = c * seen;\n"
    "}\n";

static GLuint shader(GLenum type, const gchar *head, const gchar *src)
{
    const gchar *parts[3] = { "", head, src };
    GLuint s = glCreateShader(type);
    GLint ok, range[2] = { 0, 0 }, precision = 0;

    if (type == GL_FRAGMENT_SHADER) {
        glGetShaderPrecisionFormat(type, GL_HIGH_FLOAT, range, &precision);
        if (precision > 0) parts[0] = "#define HAS_HIGHP\n";
    }
    glShaderSource(s, 3, parts, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        gchar log[1024] = "";

        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        g_message("The glass effect's shader doesn't compile: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static gboolean program(Program *p, const gchar *head, const gchar *src)
{
    GLuint v = shader(GL_VERTEX_SHADER, "", vertex_src);
    GLuint f = shader(GL_FRAGMENT_SHADER, head, src);
    GLint ok = 0;

    if (v && f) {
        p->id = glCreateProgram();
        glAttachShader(p->id, v);
        glAttachShader(p->id, f);
        glBindAttribLocation(p->id, A_DST, "dst");
        glBindAttribLocation(p->id, A_SRC, "src");
        glBindAttribLocation(p->id, A_POS, "pos");
        glLinkProgram(p->id);
        glGetProgramiv(p->id, GL_LINK_STATUS, &ok);
        p->tex = glGetUniformLocation(p->id, "tex");
        p->mask = glGetUniformLocation(p->id, "mask");
        p->norm = glGetUniformLocation(p->id, "norm");
        p->offset = glGetUniformLocation(p->id, "offset");
        p->target = glGetUniformLocation(p->id, "target");
        p->size = glGetUniformLocation(p->id, "size");
        p->radius = glGetUniformLocation(p->id, "radius");
        p->scale = glGetUniformLocation(p->id, "scale");
        p->mask_box = glGetUniformLocation(p->id, "mask_box");
        p->opacity = glGetUniformLocation(p->id, "opacity");
        p->whole = glGetUniformLocation(p->id, "whole");
        p->blurred = glGetUniformLocation(p->id, "blurred");
        p->origin = glGetUniformLocation(p->id, "origin");
        p->sharp = glGetUniformLocation(p->id, "sharp");
        p->ratio = glGetUniformLocation(p->id, "ratio");
        p->turn = glGetUniformLocation(p->id, "turn");
        p->bending = glGetUniformLocation(p->id, "bending");
        p->edge_width = glGetUniformLocation(p->id, "edge_width");
        p->parting = glGetUniformLocation(p->id, "parting");
        p->lens = glGetUniformLocation(p->id, "glass");
        p->clear = glGetUniformLocation(p->id, "clear");
        p->ripple = glGetUniformLocation(p->id, "ripple");
        p->phase = glGetUniformLocation(p->id, "phase");
        p->seed = glGetUniformLocation(p->id, "seed");
        p->body = glGetUniformLocation(p->id, "body");
        p->was = glGetUniformLocation(p->id, "was");
        p->was_box = glGetUniformLocation(p->id, "was_box");
        p->mixing = glGetUniformLocation(p->id, "mixing");
        p->seen = glGetUniformLocation(p->id, "seen");
        p->frame = glGetUniformLocation(p->id, "frame");
        p->frame_width = glGetUniformLocation(p->id, "frame_width");
    }
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    return ok;
}

/*! The same program for both kinds of texture; the first has to work. */
static gboolean programs(Program p[2], const gchar *name, const gchar *head,
                         const gchar *src)
{
    gchar *h = g_strdup_printf("%s#define %s sampler2D\n", head, name);
    const gboolean ok = program(&p[0], h, src);

    g_free(h);
    if (ok && wlr_gles2_renderer_check_ext(renderer,
                                           "GL_OES_EGL_image_external")) {
        h = g_strdup_printf("#extension GL_OES_EGL_image_external : require\n"
                            "%s#define %s samplerExternalOES\n", head, name);
        if (!program(&p[1], h, src)) p[1].id = 0;
        g_free(h);
    }
    return ok;
}

/*! The renderer's context is current. */
static gboolean gl_ready(void)
{
    static const gchar head[] =
        "#extension GL_OES_standard_derivatives : enable\n"
        "#define BEND " G_STRINGIFY(BEND) "\n";

    if (ready || failed) return ready;
    ready = program(&copy, "", copy_src) && program(&down, "", down_src) &&
        program(&up, "", up_src) && program(&cornered[0], "", corner_src) &&
        programs(&cornered[1], "MASK", "", corner_src) &&
        program(&final[0], head, final_src) &&
        programs(&final[1], "MASK", head, final_src) &&
        programs(mesh, "PICTURE", head, mesh_src);
    failed = !ready;
    return ready;
}

/*! A texture of at least w x h to draw on. */
static gboolean level_fit(Level *l, gint w, gint h, GLenum format)
{
    if (l->tex && l->w >= w && l->h >= h) return TRUE;
    if (!l->tex) glGenTextures(1, &l->tex);
    if (!l->fbo) glGenFramebuffers(1, &l->fbo);
    l->w = MAX(l->w, w);
    l->h = MAX(l->h, h);
    glBindTexture(GL_TEXTURE_2D, l->tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, format, l->w, l->h, 0, format,
                 GL_UNSIGNED_BYTE, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, l->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, l->tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        return TRUE;
    l->w = l->h = 0;
    return FALSE;
}

/* two triangles: where on the target, where in the source and where on the
   glass each corner is */
typedef struct { GLfloat dst[2], src[2], pos[2]; } Vertex;
/* of a box: 1 is its right, 2 its bottom */
static const gint corners[6] = { 0, 1, 2, 2, 1, 3 };

static void vertices(const Vertex *v, gint n)
{
    static GLuint buffer;

    /* the graphics card takes thousands of them better this way */
    if (!buffer) glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, n * sizeof(*v), v, GL_STREAM_DRAW);
    glVertexAttribPointer(A_DST, 2, GL_FLOAT, GL_FALSE, sizeof(*v),
                          (void*)G_STRUCT_OFFSET(Vertex, dst));
    glVertexAttribPointer(A_SRC, 2, GL_FLOAT, GL_FALSE, sizeof(*v),
                          (void*)G_STRUCT_OFFSET(Vertex, src));
    glVertexAttribPointer(A_POS, 2, GL_FLOAT, GL_FALSE, sizeof(*v),
                          (void*)G_STRUCT_OFFSET(Vertex, pos));
    glEnableVertexAttribArray(A_DST);
    glEnableVertexAttribArray(A_SRC);
    glEnableVertexAttribArray(A_POS);
}

static void vertices_end(void)
{
    glDisableVertexAttribArray(A_DST);
    glDisableVertexAttribArray(A_SRC);
    glDisableVertexAttribArray(A_POS);
    /* wlroots' are in memory */
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void draw(const Vertex *v, gint n)
{
    vertices(v, n);
    glDrawArrays(GL_TRIANGLES, 0, n);
    vertices_end();
}

static void use(const Program *p, const Level *from, gint tw, gint th)
{
    glUseProgram(p->id);
    glUniform1i(p->tex, 0);
    glUniform2f(p->norm, 1.0 / from->w, 1.0 / from->h);
    glUniform1f(p->offset, offset);
    glUniform2f(p->target, tw, th);
    glBindTexture(GL_TEXTURE_2D, from->tex);
    glViewport(0, 0, tw, th);
}

/*! Draws all of a level from another k times as large. */
static void pass(const Program *p, const Level *from, const Level *to,
                 gint w, gint h, gdouble k)
{
    const gfloat sx = k / from->w, sy = k / from->h;
    const Vertex v[6] = {
        { { 0, 0 }, { 0, 0 } }, { { w, 0 }, { w * sx, 0 } },
        { { 0, h }, { 0, h * sy } }, { { 0, h }, { 0, h * sy } },
        { { w, 0 }, { w * sx, 0 } }, { { w, h }, { w * sx, h * sy } }
    };

    glBindFramebuffer(GL_FRAMEBUFFER, to->fbo);
    use(p, from, w, h);
    draw(v, 6);
}

/* from the layout to the framebuffer */

typedef struct {
    gfloat scale;
    gint x, y;                  /* the output's place in the layout */
    gint w, h;                  /* its size as it is looked at, in pixels */
    enum wl_output_transform inverse;
} Mapping;

static void mapping_of(struct wlr_scene_output *so, Mapping *m)
{
    m->scale = so->output->scale;
    m->x = so->x;
    m->y = so->y;
    wlr_output_transformed_resolution(so->output, &m->w, &m->h);
    m->inverse = wlr_output_transform_invert(so->output->transform);
}

/*! Where a box of the layout is, with wlroots' rounding. */
static void map_box(const Mapping *m, gint x1, gint y1, gint x2, gint y2,
                    struct wlr_box *out)
{
    out->x = round((x1 - m->x) * m->scale);
    out->y = round((y1 - m->y) * m->scale);
    out->width = round((x2 - m->x) * m->scale) - out->x;
    out->height = round((y2 - m->y) * m->scale) - out->y;
    wlr_box_transform(out, out, m->inverse, m->w, m->h);
}

/*! The same for a point, which can be between pixels. */
static void map_point(const Mapping *m, gdouble x, gdouble y, GLfloat to[2])
{
    struct wlr_fbox b = { (x - m->x) * m->scale, (y - m->y) * m->scale, 0, 0 };

    wlr_fbox_transform(&b, &b, m->inverse, m->w, m->h);
    to[0] = b.x;
    to[1] = b.y;
}

/*! What shows of a node on an output, in its framebuffer. */
static void shown_region(struct wlr_scene_buffer *node, const Mapping *m,
                         pixman_region32_t *out)
{
    const pixman_box32_t *r;
    gint n, i, w = m->w, h = m->h;

    pixman_region32_init(out);
    if (m->inverse % 2) { w = m->h; h = m->w; }
    r = pixman_region32_rectangles(&node->node.visible, &n);
    for (i = 0; i < n; ++i) {
        struct wlr_box b;

        map_box(m, r[i].x1, r[i].y1, r[i].x2, r[i].y2, &b);
        pixman_region32_union_rect(out, out, b.x, b.y, b.width, b.height);
    }
    pixman_region32_intersect_rect(out, out, 0, 0, w, h);
}

static gfloat glass_whole(WlrSurface *s);

/*! The client's own picture, which shapes the glass and its corners; NULL if
  the whole of it is as it seems. */
static struct wlr_texture *client_mask(WlrSurface *s, gfloat box[4])
{
    struct wlr_surface *ws = s ? lw_surface_wl(s) : NULL;
    struct wlr_texture *t = ws ? wlr_surface_get_texture(ws) : NULL;
    struct wlr_box b;

    if (!t || ws->current.transform != WL_OUTPUT_TRANSFORM_NORMAL ||
        ws->current.viewport.has_src ||
        !lw_surface_visible_box(s, &b))
        return NULL;
    box[0] = b.x;
    box[1] = b.y;
    box[2] = 1.0 / MAX(ws->current.width, 1);
    box[3] = 1.0 / MAX(ws->current.height, 1);
    return t;
}

typedef struct { GLint fbo, view[4]; } Saved;

static void gl_begin(Saved *s)
{
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &s->fbo);
    glGetIntegerv(GL_VIEWPORT, s->view);
    glActiveTexture(GL_TEXTURE0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

/*! Leaves everything as wlroots does between two of its textures. */
static void gl_end(const Saved *s)
{
    gint i;

    for (i = 2; i >= 0; --i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbo);
    glViewport(s->view[0], s->view[1], s->view[2], s->view[3]);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(0);
}

/*! Draws on the screen again, with the blur in unit 0 and what isn't blurred
  in 2. */
static void use_final(const Program *p, const Saved *s, struct wlr_output *o,
                      const Mapping *m)
{
    GLfloat zero[2], turn[4];
    gint i;

    glBindFramebuffer(GL_FRAMEBUFFER, s->fbo);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    use(p, &levels[1], o->width, o->height);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, levels[0].tex);
    glUniform1i(p->sharp, 2);
    glUniform2f(p->ratio, 2.0 * levels[1].w / levels[0].w,
                2.0 * levels[1].h / levels[0].h);
    glActiveTexture(GL_TEXTURE0);
    glUniform1f(p->bending, refraction);
    glUniform1f(p->edge_width, refraction_width);
    glUniform1f(p->parting, refraction_color);
    glUniform1f(p->clear, !iterations);
    glUniform1f(p->ripple, ripple);
    glUniform1f(p->phase, ripple_phase);
    /* the framebuffer may be turned, and larger */
    map_point(m, 0, 0, zero);
    map_point(m, 1, 0, &turn[0]);
    map_point(m, 0, 1, &turn[2]);
    for (i = 0; i < 4; ++i) turn[i] -= zero[i % 2];
    glUniformMatrix2fv(p->turn, 1, GL_FALSE, turn);
}

/*! A texture of wlroots' in a unit. */
static void use_texture(GLint uniform, gint unit,
                        const struct wlr_gles2_texture_attribs *a)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(a->target, a->tex);
    glTexParameteri(a->target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(a->target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(a->target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(a->target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(uniform, unit);
    glActiveTexture(GL_TEXTURE0);
}

static void drop_texture(gint unit, const struct wlr_gles2_texture_attribs *a)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(a->target, 0);
    glActiveTexture(GL_TEXTURE0);
}

/*! Blurs what the framebuffer has in a region, which begins at the start of
  levels[1], at half its size; and is in levels[0] as it was. */
static gboolean blur_behind(const Saved *s, pixman_region32_t *shows)
{
    const pixman_box32_t *r, *all = pixman_region32_extents(shows);
    const gint w = all->x2 - all->x1, h = all->y2 - all->y1;
    Vertex *v;
    gint i, k, n;

    glDisable(GL_BLEND);
    if (!level_fit(&behind, w, h, GL_RGB)) return FALSE;
    for (i = 0; i <= MAX(iterations, 1); ++i)
        if (!level_fit(&levels[i], (w >> i) + 2, (h >> i) + 2, GL_RGBA))
            return FALSE;

    /* what is there, only where it is what is under the glass */
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbo);
    glBindTexture(GL_TEXTURE_2D, behind.tex);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, all->x1, all->y1, w, h);
    glClearColor(0, 0, 0, 0);
    for (i = iterations; i >= 0; --i) {
        glBindFramebuffer(GL_FRAMEBUFFER, levels[i].fbo);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    r = pixman_region32_rectangles(shows, &n);
    v = g_new0(Vertex, n * 6);
    for (i = 0; i < n; ++i)
        for (k = 0; k < 6; ++k) {
            const gint c = corners[k];
            Vertex *q = &v[i * 6 + k];

            q->dst[0] = (c & 1 ? r[i].x2 : r[i].x1) - all->x1;
            q->dst[1] = (c & 2 ? r[i].y2 : r[i].y1) - all->y1;
            q->src[0] = q->dst[0] / behind.w;
            q->src[1] = q->dst[1] / behind.h;
        }
    use(&copy, &behind, w, h);
    draw(v, n * 6);
    g_free(v);

    for (i = 1; i <= iterations; ++i)
        pass(&down, &levels[i - 1], &levels[i], (w >> i) + 1, (h >> i) + 1,
             2);
    /* the last pass goes on the screen */
    for (i = iterations; i > 1; --i)
        pass(&up, &levels[i], &levels[i - 1], (w >> (i - 1)) + 1,
             (h >> (i - 1)) + 1, 0.5);
    return TRUE;
}

static void glass_drawn(struct wl_listener *l, void *data)
{
    WlrGlass *g = wl_container_of(l, g, sample);
    const struct wlr_scene_output_sample_event *e = data;
    struct wlr_gles2_texture_attribs attribs = { 0 };
    struct wlr_texture *mask;
    const pixman_box32_t *r, *all;
    const Program *p = &final[0];
    pixman_region32_t shows;
    gfloat box[4];
    Mapping m;
    Saved saved;
    Vertex *v;
    gint i, k, n, lx, ly;

    /* clear while its window bends */
    if (e->direct_scanout || !g->node->opacity || !gl_ready()) return;
    wlr_scene_node_coords(&g->node->node, &lx, &ly);
    mapping_of(e->output, &m);
    shown_region(g->node, &m, &shows);
    if (!pixman_region32_not_empty(&shows)) {
        pixman_region32_fini(&shows);
        return;
    }
    all = pixman_region32_extents(&shows);
    gl_begin(&saved);
    if (!blur_behind(&saved, &shows)) goto out;

    if ((mask = client_mask(g->client, box))) {
        wlr_gles2_texture_get_attribs(mask, &attribs);
        if (attribs.has_alpha && attribs.target == GL_TEXTURE_2D)
            p = &final[1];
        else if (attribs.has_alpha && final[2].id)
            p = &final[2];
    }
    use_final(p, &saved, e->output->output, &m);
    glUniform2f(p->size, g->width, g->height);
    glUniform1f(p->radius, g->radius);
    glUniform1f(p->scale, m.scale);
    glUniform1f(p->opacity, g->node->opacity);
    glUniform2fv(p->seed, 1, g->seed);
    if (p != &final[0]) {
        use_texture(p->mask, 1, &attribs);
        glUniform4fv(p->mask_box, 1, box);
        glUniform1f(p->whole, glass_whole(g->client));
    }
    r = pixman_region32_rectangles(&g->node->node.visible, &n);
    v = g_new0(Vertex, n * 6);
    for (i = 0; i < n; ++i)
        for (k = 0; k < 6; ++k) {
            const gint c = corners[k];
            const gint x = c & 1 ? r[i].x2 : r[i].x1;
            const gint y = c & 2 ? r[i].y2 : r[i].y1;
            Vertex *q = &v[i * 6 + k];
            struct wlr_box b;

            /* a corner is a box of no size */
            map_box(&m, x, y, x, y, &b);
            q->dst[0] = b.x;
            q->dst[1] = b.y;
            q->src[0] = (b.x - all->x1) * 0.5 / levels[1].w;
            q->src[1] = (b.y - all->y1) * 0.5 / levels[1].h;
            q->pos[0] = x - lx;
            q->pos[1] = y - ly;
        }
    draw(v, n * 6);
    g_free(v);
    if (p != &final[0]) drop_texture(1, &attribs);
out:
    gl_end(&saved);
    pixman_region32_fini(&shows);
}

/* a clear pixel, for the node to have something to draw */

static const guint32 clear_pixel = 0;

static void pixel_destroy(struct wlr_buffer *b)
{
    g_free(b);
}

static bool pixel_begin(struct wlr_buffer *b, uint32_t flags, void **data,
                        uint32_t *format, size_t *stride)
{
    if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) return false;
    *data = (void*)&clear_pixel;
    *format = DRM_FORMAT_ARGB8888;
    *stride = 4;
    return true;
}

static void pixel_end(struct wlr_buffer *b)
{
}

static const struct wlr_buffer_impl pixel_impl = {
    .destroy = pixel_destroy,
    .begin_data_ptr_access = pixel_begin,
    .end_data_ptr_access = pixel_end,
};

/*! The same for all, and kept: the scene lets go of it once the graphics card
  has it, and to draw a node again it is given again. */
static struct wlr_buffer *pixel(void)
{
    static struct wlr_buffer *b;

    if (!b) {
        b = g_new0(struct wlr_buffer, 1);
        wlr_buffer_init(b, &pixel_impl, 1, 1);
    }
    return b;
}

static bool takes_no_input(struct wlr_scene_buffer *b, double *x, double *y)
{
    return false;
}

static void glass_destroyed(struct wl_listener *l, void *data)
{
    WlrGlass *g = wl_container_of(l, g, destroy);

    wl_list_remove(&g->sample.link);
    wl_list_remove(&g->destroy.link);
    glasses = g_list_remove(glasses, g);
    *g->owner = NULL;
    g_free(g);
}

/*! Glass at the bottom of a tree; *owner is NULL again once it goes. */
static WlrGlass *glass_new(struct wlr_scene_tree *tree, WlrGlass **owner)
{
    WlrGlass *g = g_new0(WlrGlass, 1);

    /* not the same in each */
    g->seed[0] = g_random_int_range(0, 4000);
    g->seed[1] = g_random_int_range(0, 4000);
    g->node = wlr_scene_buffer_create(tree, pixel());
    g->node->point_accepts_input = takes_no_input;
    wlr_scene_node_lower_to_bottom(&g->node->node);
    g->sample.notify = glass_drawn;
    wl_signal_add(&g->node->events.output_sample, &g->sample);
    g->destroy.notify = glass_destroyed;
    wl_signal_add(&g->node->node.events.destroy, &g->destroy);
    glasses = g_list_prepend(glasses, g);
    g->owner = owner;
    return *owner = g;
}

static void glass_size(WlrGlass *g, gint w, gint h)
{
    if (g->width == w && g->height == h) return;
    g->width = w;
    g->height = h;
    wlr_scene_buffer_set_dest_size(g->node, w, h);
}

/*! Calls f with each buffer and rectangle that shows in n, bottom first;
  force, and the trees in it, are taken as shown: wlroots hides a client that
  went away, and its surfaces in turn. x and y are n's parent's. */
typedef void (*LeafFunc)(struct wlr_scene_node *n, gint x, gint y,
                         gpointer data);

static void each_leaf(struct wlr_scene_node *n, gint x, gint y,
                      const struct wlr_scene_node *force, LeafFunc f,
                      gpointer data)
{
    struct wlr_scene_node *child;

    if (!n->enabled && n != force) return;
    x += n->x;
    y += n->y;
    if (n->type != WLR_SCENE_NODE_TREE) {
        f(n, x, y, data);
        return;
    }
    wl_list_for_each(child, &wlr_scene_tree_from_node(n)->children, link)
        each_leaf(child, x, y, n == force &&
                  child->type == WLR_SCENE_NODE_TREE ? child : force, f,
                  data);
}

static void glass_free(WlrGlass *g)
{
    if (g) wlr_scene_node_destroy(&g->node->node);
}

/*! Glass over a part of a tree, or none. */
static void glass_put(struct wlr_scene_tree *tree, WlrGlass **owner,
                      const struct wlr_box *b, gint radius)
{
    if (!has_glass() || !b) {
        glass_free(*owner);
        return;
    }
    if (!*owner) glass_new(tree, owner);
    (*owner)->radius = radius;
    wlr_scene_node_set_position(&(*owner)->node->node, b->x, b->y);
    glass_size(*owner, b->width, b->height);
}

void lw_glass_popup(struct wlr_scene_tree *tree, WlrGlass **glass, gint width,
                    gint height)
{
    const struct wlr_box b = { 0, 0, width, height };

    glass_put(tree, glass, &b, ISLAND_RADIUS);
}

static gboolean is_bubble(WlrSurface *s);
static gboolean draws_own(WlrSurface *s);

/*! Whether the glass of a glass theme's window has to take its shape from what
  the client draws: it has no title bar, and draws a shadow or a body of its
  own inside of its surface. */
static gboolean shapes_itself(const WlrCanvas *c, WlrSurface *s)
{
    struct wlr_box b;

    if (!s->tree || !lw_surface_visible_box(s, &b) ||
        /* a title bar makes the frame taller by more than it is wider */
        c->height + 2 * c->border_width - b.height >
        c->width + 2 * c->border_width - b.width)
        return FALSE;
#ifdef USE_XWAYLAND
    if (s->xw &&
        (s->xw->decorations & WLR_XWAYLAND_SURFACE_DECORATIONS_NO_TITLE))
        return TRUE;
#endif
    return draws_own(s) || is_bubble(s);
}

static void glass_client(WlrSurface *s)
{
    /* what picom.conf blurs behind, by app id or class */
    static const gchar *const apps[] = {
        "lumen-start", "lumen-files", "lumen-terminal", "lumen-player",
        "xfce4-terminal", "kitty", "kitty-bubble"
    };
    const gchar *title, *app = NULL;
    struct wlr_box b;
    gboolean on = FALSE;
    guint i;

    if (!s->tree) return;
    if (has_glass() && !(s->states & OB_SURFACE_STATE_FULLSCREEN)) {
        if (s->frame && s->frame->glass_window)
            /* or else the frame has it, all of it */
            on = shapes_itself(s->frame, s);
        else if (lw_surface_names(lw_surface_id(s), &title, &app) && app)
            for (i = 0; i < G_N_ELEMENTS(apps) && !on; ++i)
                on = !g_ascii_strcasecmp(app, apps[i]);
    }
    on = on && lw_surface_visible_box(s, &b);
    if (!on) {
        glass_free(s->glass);
        return;
    }
    if (!s->glass) glass_new(s->tree, &s->glass)->client = s;
    glass_size(s->glass, b.width, b.height);
}

/* shadows */

typedef struct {
    struct wlr_buffer base;
    guint32 *data;
} ShadowBuffer;

static void shadow_buffer_destroy(struct wlr_buffer *b)
{
    ShadowBuffer *sb = wl_container_of(b, sb, base);

    g_free(sb->data);
    g_free(sb);
}

static bool shadow_buffer_begin(struct wlr_buffer *b, uint32_t flags,
                                void **data, uint32_t *format, size_t *stride)
{
    ShadowBuffer *sb = wl_container_of(b, sb, base);

    if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) return false;
    *data = sb->data;
    *format = DRM_FORMAT_ARGB8888;
    *stride = b->width * 4;
    return true;
}

static const struct wlr_buffer_impl shadow_impl = {
    .destroy = shadow_buffer_destroy,
    .begin_data_ptr_access = shadow_buffer_begin,
    .end_data_ptr_access = pixel_end,
};

/* how far the shadow reaches out of the window on each side, and how far in
   from its corners it is not yet as along the whole side */
typedef struct { gint left, right, top, bottom, in; } Reach;

static Reach shadow_reach(gint corner)
{
    Reach r = {
        MAX(shade.radius - shade.x, 0), MAX(shade.radius + shade.x, 0),
        MAX(shade.radius - shade.y, 0), MAX(shade.radius + shade.y, 0),
        MAX(shade.radius + MAX(ABS(shade.x), ABS(shade.y)), corner) + 2
    };

    return r;
}

/*! How much of a point a shadow n long, from 0, has. */
static gdouble shadow_at(gdouble x, gint n)
{
    /* it is as good as nothing at the radius, as picom has it */
    const gdouble k = 2.66 / shade.radius / G_SQRT2;

    return (erf(x * k) - erf((x - n) * k)) / 2;
}

/*! A black pixel, to be drawn at some opacity. */
static struct wlr_buffer *black(void)
{
    static ShadowBuffer *b;

    if (!b) {
        b = g_new0(ShadowBuffer, 1);
        b->data = g_new(guint32, 1);
        *b->data = 0xff000000;
        wlr_buffer_init(&b->base, &shadow_impl, 1, 1);
    }
    return &b->base;
}

/*! The shadow of the smallest window that has all of its parts, without what
  is under the window itself: that shows through if it is translucent. */
static struct wlr_buffer *shadow_picture(gint corner)
{
    const Reach r = shadow_reach(corner);
    const gint n = 2 * r.in + 1;
    const gint w = r.left + n + r.right, h = r.top + n + r.bottom;
    ShadowBuffer *b = shadows ?
        g_hash_table_lookup(shadows, GINT_TO_POINTER(corner)) : NULL;
    gint x, y;

    if (b) return &b->base;
    b = g_new0(ShadowBuffer, 1);
    b->data = g_new(guint32, w * h);
    wlr_buffer_init(&b->base, &shadow_impl, w, h);
    for (y = 0; y < h; ++y)
        for (x = 0; x < w; ++x) {
            const gdouble px = x - r.left + 0.5, py = y - r.top + 0.5;
            const gdouble qx = fabs(px - n / 2.0) - n / 2.0 + corner;
            const gdouble qy = fabs(py - n / 2.0) - n / 2.0 + corner;
            const gdouble d = MAX(qx, qy) <= 0 ? -1 :
                hypot(MAX(qx, 0), MAX(qy, 0)) - corner;
            const gdouble a = shade.opacity * shadow_at(px - shade.x, n) *
                shadow_at(py - shade.y, n) * CLAMP(d + 0.5, 0, 1);

            b->data[y * w + x] = (guint32)(a * 255 + 0.5) << 24;
        }
    if (!shadows)
        shadows = g_hash_table_new_full(NULL, NULL, NULL,
                                        (GDestroyNotify)wlr_buffer_drop);
    g_hash_table_insert(shadows, GINT_TO_POINTER(corner), b);
    return &b->base;
}

static void shadow_free(WlrCanvas *c)
{
    if (!c->shadow) return;
    wlr_scene_node_destroy(&c->shadow->tree->node);
    g_free(c->shadow);
    c->shadow = NULL;
}

/*! The output that has all of a box, as its shadow is not to fall on others;
  FALSE if none does. */
static gboolean only_output(const struct wlr_box *b, struct wlr_box *out)
{
    struct wlr_output *o = wlr_output_layout_output_at(lw_layout,
        b->x + b->width / 2.0, b->y + b->height / 2.0);

    if (!o) return FALSE;
    wlr_output_layout_get_box(lw_layout, o, out);
    return b->x >= out->x && b->y >= out->y &&
        b->x + b->width <= out->x + out->width &&
        b->y + b->height <= out->y + out->height;
}

/*! A shadow around b, which is relative to the canvas; NULL: none. */
static void shadow_put(WlrCanvas *c, const struct wlr_box *b, gint corner)
{
    const Reach r = shadow_reach(corner);
    const gint n = 2 * r.in + 1;
    struct wlr_box out, at;
    gboolean crop;
    gint i, l, right, t, bottom;

    if (!b || !shade.on) {
        shadow_free(c);
        return;
    }
    if (c->shadow && c->shadow->corner != corner) shadow_free(c);
    if (!c->shadow) {
        c->shadow = g_new0(WlrShadow, 1);
        c->shadow->corner = corner;
        c->shadow->tree = wlr_scene_tree_create(c->tree);
        for (i = 0; i < 8; ++i) {
            c->shadow->part[i] = wlr_scene_buffer_create(c->shadow->tree,
                                                         shadow_picture(corner));
            c->shadow->part[i]->point_accepts_input = takes_no_input;
        }
    }
    at.x = c->tree->node.x + b->x;
    at.y = c->tree->node.y + b->y;
    at.width = b->width;
    at.height = b->height;
    crop = only_output(&at, &out);
    /* a small window has less of each corner */
    l = MIN(r.in, b->width / 2);
    right = MIN(r.in, b->width - l);
    t = MIN(r.in, b->height / 2);
    bottom = MIN(r.in, b->height - t);
    for (i = 0; i < 8; ++i) {
        /* 0 1 2, 3 4, 5 6 7 in rows */
        const gint col = i < 3 ? i : i < 5 ? (i - 3) * 2 : i - 5;
        const gint row = i < 3 ? 0 : i < 5 ? 1 : 2;
        struct wlr_scene_buffer *p = c->shadow->part[i];
        struct wlr_fbox src;
        struct wlr_box to, seen;
        const gboolean corner_part = col != 1 && row != 1;

        /* from the window's corner */
        to.x = col == 0 ? -r.left : col == 1 ? l : b->width -
            (corner_part ? right : 0);
        to.width = col == 0 ? r.left + (corner_part ? l : 0) :
            col == 1 ? b->width - l - right :
            r.right + (corner_part ? right : 0);
        to.y = row == 0 ? -r.top : row == 1 ? t : b->height -
            (corner_part ? bottom : 0);
        to.height = row == 0 ? r.top + (corner_part ? t : 0) :
            row == 1 ? b->height - t - bottom :
            r.bottom + (corner_part ? bottom : 0);
        src.x = col == 0 ? 0 : col == 1 ? r.left + r.in :
            r.left + n - (corner_part ? right : 0);
        src.y = row == 0 ? 0 : row == 1 ? r.top + r.in :
            r.top + n - (corner_part ? bottom : 0);
        src.width = col == 1 ? 1 : to.width;
        src.height = row == 1 ? 1 : to.height;

        to.x += at.x;
        to.y += at.y;
        seen = to;
        if (to.width <= 0 || to.height <= 0 ||
            (crop && !wlr_box_intersection(&seen, &to, &out)))
        {
            wlr_scene_node_set_enabled(&p->node, FALSE);
            continue;
        }
        if (col != 1) {
            src.x += seen.x - to.x;
            src.width = seen.width;
        }
        if (row != 1) {
            src.y += seen.y - to.y;
            src.height = seen.height;
        }
        wlr_scene_buffer_set_source_box(p, &src);
        wlr_scene_buffer_set_dest_size(p, seen.width, seen.height);
        wlr_scene_node_set_position(&p->node, seen.x - c->tree->node.x,
                                    seen.y - c->tree->node.y);
        wlr_scene_node_set_enabled(&p->node, TRUE);
    }
}

/* round corners */

/*! Where in the framebuffer a corner is, and what of it is on the output. */
static gboolean corner_box(const Corner *k, const struct wlr_scene_buffer *n,
                           struct wlr_scene_output *so, Mapping *m,
                           struct wlr_box *box, struct wlr_box *part)
{
    const gint r = k->of->radius;
    struct wlr_box all = { 0, 0, so->output->width, so->output->height };
    gint x, y;

    wlr_scene_node_coords((struct wlr_scene_node*)&n->node, &x, &y);
    mapping_of(so, m);
    map_box(m, x, y, x + r, y + r, box);
    return wlr_box_intersection(part, box, &all);
}

static void corner_copied(struct wl_listener *l, void *data)
{
    Corner *k = wl_container_of(l, k, copy);
    const struct wlr_scene_output_sample_event *e = data;
    struct wlr_box box, part;
    Mapping m;
    Saved saved;
    const gint i = k - k->of->corner;

    copied[i] = NULL;
    if (e->direct_scanout || !k->under->opacity || !gl_ready() ||
        !corner_box(k, k->under, e->output, &m, &box, &part))
        return;
    gl_begin(&saved);
    if (level_fit(&corner_copy[i], box.width, box.height, GL_RGB)) {
        glBindFramebuffer(GL_FRAMEBUFFER, saved.fbo);
        glBindTexture(GL_TEXTURE_2D, corner_copy[i].tex);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, part.x - box.x, part.y - box.y,
                            part.x, part.y, part.width, part.height);
        copied[i] = k;
        copied_box[i] = box;
    }
    gl_end(&saved);
}

/*! The line along the sides of a window, as it shows. */
static gint frame_line(const WlrCanvas *c, gfloat rgba[4])
{
    /* what darkens a window without the focus is under its corners */
    const gfloat lit = (c->dim ? 1 - dim : 1) / 255;

    rgba[0] = (c->edge_argb >> 16 & 0xff) * lit;
    rgba[1] = (c->edge_argb >> 8 & 0xff) * lit;
    rgba[2] = (c->edge_argb & 0xff) * lit;
    rgba[3] = 1;
    return c->edge_width;
}

static void corner_restored(struct wl_listener *l, void *data)
{
    Corner *k = wl_container_of(l, k, restore);
    const struct wlr_scene_output_sample_event *e = data;
    const gint n = k - k->of->corner, r = k->of->radius;
    const WlrCanvas *c = k->of->canvas;
    const gint w = c->width + 2 * c->border_width;
    const gint h = c->height + 2 * c->border_width;
    const Program *p = &cornered[0];
    struct wlr_gles2_texture_attribs attribs = { 0 };
    struct wlr_texture *mask;
    struct wlr_box box, part;
    gfloat mask_box[4];
    Mapping m;
    Saved saved;
    Vertex v[6];
    gint i, lx, ly;
    gfloat frame[4];

    /* nothing drawn there now: it is as it was left */
    if (copied[n] != k) return;
    copied[n] = NULL;
    if (!k->over->opacity ||
        !corner_box(k, k->over, e->output, &m, &box, &part) ||
        !wlr_box_equal(&box, &copied_box[n]))
        return;
    if (k->of->client) {
        if ((mask = client_mask(k->of->client, mask_box)))
            wlr_gles2_texture_get_attribs(mask, &attribs);
        p = &cornered[attribs.target == GL_TEXTURE_2D ? 1 : 2];
        /* opaque: its corners are square */
        if (!attribs.has_alpha || !p->id) return;
    }
    wlr_scene_node_coords(&k->over->node, &lx, &ly);
    for (i = 0; i < 6; ++i) {
        const gint x = corners[i] & 1 ? r : 0, y = corners[i] & 2 ? r : 0;
        struct wlr_box b;

        map_box(&m, lx + x, ly + y, lx + x, ly + y, &b);
        v[i].dst[0] = b.x;
        v[i].dst[1] = b.y;
        v[i].src[0] = (gfloat)(b.x - box.x) / corner_copy[n].w;
        v[i].src[1] = (gfloat)(b.y - box.y) / corner_copy[n].h;
        v[i].pos[0] = x + (n & 1 ? w - r : 0);
        v[i].pos[1] = y + (n & 2 ? h - r : 0);
    }
    gl_begin(&saved);
    glBindFramebuffer(GL_FRAMEBUFFER, saved.fbo);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    use(p, &corner_copy[n], e->output->output->width,
        e->output->output->height);
    glUniform2f(p->size, w, h);
    glUniform1f(p->radius, r);
    glUniform1f(p->frame_width, k->of->client ? 0 : frame_line(c, frame));
    if (!k->of->client) {
        /* see-through as the rest of it */
        for (i = 0; i < 4; ++i) frame[i] *= k->over->opacity;
        glUniform4fv(p->frame, 1, frame);
    }
    glUniform1f(p->scale, m.scale);
    if (p != &cornered[0]) {
        use_texture(p->mask, 1, &attribs);
        glUniform4fv(p->mask_box, 1, mask_box);
    }
    draw(v, 6);
    if (p != &cornered[0]) drop_texture(1, &attribs);
    gl_end(&saved);
}

/*! wlroots doesn't draw what is under an opaque window, but it is to be there
  in its corners. */
static void leaf_solid(struct wlr_scene_node *n, gint x, gint y, gpointer data)
{
    const gboolean on = GPOINTER_TO_INT(data);

    if (n->type == WLR_SCENE_NODE_RECT) {
        struct wlr_scene_rect *r = wlr_scene_rect_from_node(n);

        if (r->color[3] == (on ? 1 : SOLID)) {
            const gfloat c[4] = { r->color[0], r->color[1], r->color[2],
                                  on ? SOLID : 1 };

            wlr_scene_rect_set_color(r, c);
        }
    } else {
        struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(n);

        if (b->opacity == (on ? 1 : SOLID))
            wlr_scene_buffer_set_opacity(b, on ? SOLID : 1);
    }
}

static void corners_destroyed(struct wl_listener *l, void *data)
{
    WlrCorners *k = wl_container_of(l, k, destroy);
    gint i;

    for (i = 0; i < 4; ++i) {
        wl_list_remove(&k->corner[i].copy.link);
        wl_list_remove(&k->corner[i].restore.link);
        if (copied[i] == &k->corner[i]) copied[i] = NULL;
    }
    wl_list_remove(&k->destroy.link);
    wlr_scene_node_destroy(&k->under->node);
    *k->owner = NULL;
    rounded = g_list_remove(rounded, k);
    g_free(k);
}

static void corners_free(WlrCanvas *c)
{
    if (!c->corners) return;
    /* the rest goes with it */
    wlr_scene_node_destroy(&c->corners->over->node);
    each_leaf(&c->tree->node, 0, 0, &c->tree->node, leaf_solid,
              GINT_TO_POINTER(FALSE));
}

/*! Of a canvas, for what is drawn between these two of its trees. */
static void corners_make(WlrCanvas *c, WlrCorners **owner, gint radius,
                         struct wlr_scene_tree *under,
                         struct wlr_scene_tree *over)
{
    const gint w = c->width + 2 * c->border_width;
    const gint h = c->height + 2 * c->border_width;
    WlrCorners *k = *owner;
    gint i;

    if (!k) {
        k = *owner = g_new0(WlrCorners, 1);
        rounded = g_list_prepend(rounded, k);
        k->canvas = c;
        k->owner = owner;
        k->radius = radius;
        k->under = wlr_scene_tree_create(under);
        k->over = wlr_scene_tree_create(over);
        k->destroy.notify = corners_destroyed;
        wl_signal_add(&k->over->node.events.destroy, &k->destroy);
        for (i = 0; i < 4; ++i) {
            Corner *n = &k->corner[i];

            n->of = k;
            n->under = wlr_scene_buffer_create(k->under, pixel());
            n->over = wlr_scene_buffer_create(k->over, pixel());
            n->under->point_accepts_input = takes_no_input;
            n->over->point_accepts_input = takes_no_input;
            wlr_scene_buffer_set_dest_size(n->under, radius, radius);
            wlr_scene_buffer_set_dest_size(n->over, radius, radius);
            n->copy.notify = corner_copied;
            wl_signal_add(&n->under->events.output_sample, &n->copy);
            n->restore.notify = corner_restored;
            wl_signal_add(&n->over->events.output_sample, &n->restore);
        }
    }
    for (i = 0; i < 4; ++i) {
        const gint x = i & 1 ? w - radius : 0, y = i & 2 ? h - radius : 0;

        wlr_scene_node_set_position(&k->corner[i].under->node, x, y);
        wlr_scene_node_set_position(&k->corner[i].over->node, x, y);
    }
}

/*! Something over a client is at the start of its frame. */
static void over_client(const WlrCanvas *c, const WlrSurface *s,
                        struct wlr_scene_tree *over)
{
    if (s->tree)
        wlr_scene_node_set_position(&over->node,
                                    -c->border_width - s->tree->node.x,
                                    -c->border_width - s->tree->node.y);
}

static void corners_put(WlrCanvas *c, WlrSurface *s, gint radius)
{
    radius = MIN(radius, MIN(c->width, c->height) / 2 + c->border_width);
    if (radius <= 0 || (c->corners && c->corners->radius != radius))
        corners_free(c);
    if (radius <= 0) return;
    /* over the client, but under its menus, which come later */
    corners_make(c, &c->corners, radius, c->tree, s->tree ? s->tree : c->tree);
    over_client(c, s, c->corners->over);
}

/* which windows have what */

static gboolean one_of(const gchar *name, const gchar *const *list)
{
    /* one ending in * is how it starts */
    for (; name && *list; ++list)
        if (g_pattern_match_simple(*list, name)) return TRUE;
    return FALSE;
}

/*! The start menu, which is like no other window. */
static gboolean is_start(WlrSurface *s)
{
    const gchar *title, *app = NULL;

    return lw_surface_names(lw_surface_id(s), &title, &app) && app &&
        !g_ascii_strcasecmp(app, "lumen-start");
}

/*! Kitty's bubble: it draws its own round body, with a tail to one side. */
static gboolean is_bubble(WlrSurface *s)
{
    const gchar *title, *app = NULL;

    return lw_surface_names(lw_surface_id(s), &title, &app) && app &&
        !g_ascii_strcasecmp(app, "kitty-bubble");
}

/*! Its body, in its frame; FALSE if nothing is left of it. */
static gboolean bubble_body(const WlrCanvas *c, const WlrSurface *s,
                            struct wlr_box *b)
{
    b->x = c->border_width + s->around[0];
    b->y = c->border_width + s->around[2];
    b->width = c->width - s->around[0] - s->around[1];
    b->height = c->height - s->around[2] - s->around[3];
    return b->width > 2 * BUBBLE_RADIUS && b->height > 2 * BUBBLE_RADIUS;
}

/*! From what alpha on a client has glass behind it, all of it: from almost
  none, for it to be as clear as it likes; but not behind the soft shadow
  that X11 clients with a frame of their own have inside of their window. */
static gfloat glass_whole(WlrSurface *s)
{
#ifdef USE_XWAYLAND
    if (s && s->xw && !is_start(s) &&
        s->xw->decorations != WLR_XWAYLAND_SURFACE_DECORATIONS_ALL)
        return 0.4;
#endif
    return 0.06;
}

/*! Neither a menu, a bar, a splash screen... */
static gboolean is_window(WlrSurface *s)
{
    ObSurfaceInfo info = { 0 };

    lw_surface_info(lw_surface_id(s), OB_SURFACE_INFO_TYPE, &info);
    return !info.has_type || info.type == OB_SURFACE_TYPE_NORMAL ||
        info.type == OB_SURFACE_TYPE_DIALOG;
}

/*! Its frame, with a shadow around it. */
static gboolean draws_own(WlrSurface *s)
{
    const struct wlr_surface *w = lw_surface_wl(s);
    struct wlr_box b;

    return s->toplevel && lw_surface_visible_box(s, &b) &&
        (b.width < w->current.width || b.height < w->current.height);
}

/*! What picom.conf leaves alone too: games and VR. */
static gboolean apart(const gchar *title, const gchar *app)
{
    static const gchar *const list[] = { "vr*", "steam_app_*", "gamescope",
                                         NULL };

    return one_of(app, list) || (title && !strcmp(title, "SteamVR"));
}

/*! Whether what it does is animated, as that of ordinary windows. */
static gboolean plays(WlrSurface *s)
{
    const gchar *title = NULL, *app = NULL;

    if (s->states & OB_SURFACE_STATE_FULLSCREEN) return FALSE;
    lw_surface_names(lw_surface_id(s), &title, &app);
    return !apart(title, app) && !is_start(s) && is_window(s);
}

/*! What the example picom.conf's rules say, which is what makes sense. */
static void window_dress(WlrSurface *s, gint *corner, gboolean *shadow)
{
    static const gchar *const flat[] = { "vr*", "steam_app_438100", "Steam",
                                         "steam", NULL };
    static const gchar *const square[] = { "vrchat.exe", "vrmonitor",
                                           "steam_app_*", NULL };
    const gchar *title = NULL, *app = NULL;

    *corner = 0;
    *shadow = FALSE;
    if (s->states & OB_SURFACE_STATE_FULLSCREEN) return;
    lw_surface_names(lw_surface_id(s), &title, &app);
    if (is_start(s)) {
        *corner = ISLAND_RADIUS;
        *shadow = TRUE;
        return;
    }
    if (!is_window(s) || draws_own(s)) return;
    if (title && !strcmp(title, "SteamVR")) return;
    *corner = one_of(app, square) ? 0 : corner_radius;
    *shadow = !one_of(app, flat);
}

static void dim_destroyed(struct wl_listener *l, void *data)
{
    WlrDim *d = wl_container_of(l, d, destroy);

    wl_list_remove(&d->destroy.link);
    if (d->corners) wlr_scene_node_destroy(&d->corners->over->node);
    *d->owner = NULL;
    g_free(d);
}

static void dim_free(WlrCanvas *c)
{
    if (c->dim) wlr_scene_node_destroy(&c->dim->tree->node);
}

/*! A window without the focus is darker, but not a video. */
static gboolean is_dim(WlrSurface *s)
{
    static const gchar *const players[] = {
        "mpv", "vlc", "Celluloid", "*.Celluloid", "Totem", "*.Totem", NULL
    };
    const gchar *title, *app = NULL;

    if (!dim || s == lw_focused_surface() || !plays(s)) return FALSE;
    lw_surface_names(lw_surface_id(s), &title, &app);
    return !one_of(app, players);
}

/*! Black over a window, with all of its frame, or none. It is an ordinary
  node, for wlroots to draw it only where the rest is drawn again, and to be
  in the window's pictures. */
static void dim_put(WlrCanvas *c, WlrSurface *s)
{
    const gint w = c->width + 2 * c->border_width;
    const gint h = c->height + 2 * c->border_width;
    struct wlr_scene_node *child;
    WlrDim *d = c->dim;
    gint r;

    /* a client that went has no part in its frame */
    if (!is_dim(s) || (!s->tree && !s->dialog)) {
        dim_free(c);
        return;
    }
    if (!d) {
        d = c->dim = g_new0(WlrDim, 1);
        d->owner = &c->dim;
        d->tree = wlr_scene_tree_create(s->tree ? s->tree : c->tree);
        d->node = wlr_scene_buffer_create(d->tree, black());
        d->node->point_accepts_input = takes_no_input;
        wlr_scene_buffer_set_opacity(d->node, dim);
        d->destroy.notify = dim_destroyed;
        wl_signal_add(&d->tree->node.events.destroy, &d->destroy);
        if (s->toplevel)
            /* the client's part is the first tree, and its menus come after */
            wl_list_for_each(child, &s->tree->children, link)
                if (child->type == WLR_SCENE_NODE_TREE) {
                    wlr_scene_node_place_above(&d->tree->node, child);
                    break;
                }
        /* they put back what was under all of the window */
        if (c->corners)
            wlr_scene_node_place_below(&d->tree->node,
                                       &c->corners->over->node);
    }
    over_client(c, s, d->tree);
    wlr_scene_buffer_set_dest_size(d->node, w, h);
    r = draws_own(s) ? MIN(OWN_RADIUS, MIN(w, h) / 2) : 0;
    if (d->corners && d->corners->radius != r)
        wlr_scene_node_destroy(&d->corners->over->node);
    if (r > 0) {
        corners_make(c, &d->corners, r, d->tree, d->tree);
        d->corners->client = s;
        wlr_scene_node_lower_to_bottom(&d->corners->under->node);
    }
}

/*! Puts what goes under all a canvas shows in its order. */
static void settle(WlrCanvas *c)
{
    struct wlr_scene_node *const order[] = {
        c->shadow ? &c->shadow->tree->node : NULL,
        c->corners ? &c->corners->under->node : NULL,
        c->glass && c->glass->node->node.parent == c->tree ?
            &c->glass->node->node : NULL
    };
    struct wlr_scene_node *last = NULL;
    guint i;

    for (i = 0; i < G_N_ELEMENTS(order); ++i) {
        if (!order[i]) continue;
        if (last) wlr_scene_node_place_above(order[i], last);
        else wlr_scene_node_lower_to_bottom(order[i]);
        last = order[i];
    }
}

void lw_dress(WlrCanvas *c)
{
    const struct wlr_box all = {
        0, 0, c->width + 2 * c->border_width, c->height + 2 * c->border_width
    };
    WlrSurface *s;

    if (!effects_on || c->parent) return;
    if (c->dialog && c->dialog->frame && c->dialog->frame != c) {
        /* its frame has them */
        lw_undress(c);
        return;
    }
    if (c->layer == OB_CANVAS_BACKDROP)
        glass_put(c->tree, &c->glass, &all, ISLAND_RADIUS);
    else if (c->dressed) {
        const struct wlr_box b = {
            c->body.x, c->body.y, c->body.width, c->body.height
        };

        glass_put(c->tree, &c->glass, &b, c->body_radius);
        shadow_put(c, &b, c->body_radius);
    } else if ((s = c->owner && c->owner->frame == c ? c->owner :
                c->dialog)) {
        struct wlr_box body;
        gboolean shadow;
        gint corner;

        window_dress(s, &corner, &shadow);
        corners_put(c, s, corner);
        if (is_bubble(s))
            shadow_put(c, bubble_body(c, s, &body) ? &body : NULL,
                       BUBBLE_RADIUS);
        else
            shadow_put(c, shadow ? &all : NULL,
                       c->corners ? c->corners->radius : 0);
        dim_put(c, s);
        /* a glass theme's window has glass behind all of it */
        glass_put(c->tree, &c->glass,
                  c->glass_window &&
                  !(s->states & OB_SURFACE_STATE_FULLSCREEN) &&
                  !shapes_itself(c, s) ? &all : NULL,
                  c->corners ? c->corners->radius : 0);
        glass_client(s);
    } else {
        glass_put(c->tree, &c->glass, NULL, 0);
        shadow_put(c, NULL, 0);
    }
    settle(c);
}

void lw_dress_client(WlrSurface *s)
{
    if (s->dialog) lw_dress(s->dialog);
    if (s->frame) lw_dress(s->frame);
    else if (effects_on) glass_client(s);
}

void lw_undress(WlrCanvas *c)
{
    glass_free(c->glass);
    dim_free(c);
    corners_free(c);
    shadow_free(c);
}

gboolean lw_canvas_set_effects(ObCanvasId id, const Rect *body, gint radius)
{
    WlrCanvas *c = (WlrCanvas*)id;

    c->dressed = effects_on && body;
    if (body) c->body = *body;
    c->body_radius = radius;
    lw_dress(c);
    return c->dressed;
}

static void dress_again(WlrCanvas *c)
{
    WlrSurface *s = c->owner && c->owner->frame == c ? c->owner : NULL;
    WlrGlass was = { 0 }, was_client = { 0 };

    /* its water stays as it is */
    if (c->glass) was = *c->glass;
    if (s && s->glass) was_client = *s->glass;
    lw_undress(c);
    if (s) glass_free(s->glass);
    lw_dress(c);
    if (was.node && c->glass)
        memcpy(c->glass->seed, was.seed, sizeof(was.seed));
    if (was_client.node && s->glass)
        memcpy(s->glass->seed, was_client.seed, sizeof(was.seed));
}

/*! Draws the glass that shows again, as its water moved. */
static gboolean ripple_tick(gpointer data)
{
    GList *it;

    if (lw_session_away()) return TRUE;
    for (it = glasses; it; it = g_list_next(it)) {
        const WlrGlass *g = it->data;

        /* else nobody sees it, as under a game */
        if (pixman_region32_not_empty(&g->node->node.visible))
            wlr_scene_buffer_set_buffer_with_damage(g->node, pixel(), NULL);
    }
    return TRUE;
}

static void ripple_update(void)
{
    const gboolean on = ripple > 0 && ripple_speed > 0;

    if (on == !!ripple_id) return;
    if (on) {
        ripple_last = g_get_monotonic_time();
        ripple_id = g_timeout_add(RIPPLE_EVERY, ripple_tick, NULL);
    } else {
        g_source_remove(ripple_id);
        ripple_id = 0;
    }
}

static gboolean reload(gpointer data)
{
    reload_id = 0;
    read_settings();
    ripple_update();
    /* those that show them keep them until they have the new ones */
    if (shadows) g_hash_table_remove_all(shadows);
    lw_canvas_each(dress_again);
    return FALSE;
}

static void picom_changed(GFileMonitor *m, GFile *f, GFile *other,
                          GFileMonitorEvent e, gpointer data)
{
    /* once it is all there */
    if (reload_id) g_source_remove(reload_id);
    reload_id = g_timeout_add(60, reload, NULL);
}

static void watch_settings(void)
{
    gchar *path = picom_path();
    GFile *f = g_file_new_for_path(path);

    monitor = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (monitor) {
        g_file_monitor_set_rate_limit(monitor, 100);
        g_signal_connect(monitor, "changed", G_CALLBACK(picom_changed), NULL);
    }
    g_object_unref(f);
    g_free(path);
}

/* wlroots draws the box around all that changed once it is in more pieces than
   this (wlr_damage_ring_rotate_buffer) */
#define DAMAGE_PIECES 20

/*! What wlroots may draw next, as it is for each buffer the output may use:
  all that changed since that one was drawn. Regions to free with
  drawn_free(). */
static GArray *drawn_next(struct wlr_scene_output *so)
{
    const struct wlr_damage_ring *ring = &so->damage_ring;
    GArray *all = g_array_new(FALSE, FALSE, sizeof(pixman_region32_t));
    struct wlr_damage_ring_buffer *b;
    pixman_region32_t sum;

    pixman_region32_init(&sum);
    pixman_region32_copy(&sum, (pixman_region32_t*)&ring->current);
    wl_list_for_each(b, &ring->buffers, link) {
        pixman_region32_t r;

        pixman_region32_init(&r);
        if (pixman_region32_n_rects(&sum) > DAMAGE_PIECES) {
            const pixman_box32_t *e = pixman_region32_extents(&sum);

            pixman_region32_union_rect(&r, &r, e->x1, e->y1, e->x2 - e->x1,
                                       e->y2 - e->y1);
        } else
            pixman_region32_copy(&r, &sum);
        g_array_append_val(all, r);
        pixman_region32_union(&sum, &sum, &b->damage);
    }
    pixman_region32_fini(&sum);
    return all;
}

static void drawn_free(GArray *all)
{
    guint i;

    for (i = 0; i < all->len; ++i)
        pixman_region32_fini(&g_array_index(all, pixman_region32_t, i));
    g_array_free(all, TRUE);
}

/*! Damages all of what a node shows if only part of it would be drawn, TRUE
  if it did. */
static gboolean damage_all(struct wlr_scene_buffer *n,
                           struct wlr_scene_output *so, const GArray *drawn)
{
    /* as the damage is, which isn't turned as the framebuffer */
    const Mapping m = {
        .scale = so->output->scale, .x = so->x, .y = so->y,
        .w = so->damage_ring.width, .h = so->damage_ring.height,
        .inverse = WL_OUTPUT_TRANSFORM_NORMAL
    };
    pixman_region32_t shows, part;
    gboolean more = FALSE;
    guint i;

    shown_region(n, &m, &shows);
    pixman_region32_init(&part);
    for (i = 0; i < drawn->len && !more; ++i) {
        pixman_region32_intersect(&part, &shows,
            &g_array_index(drawn, pixman_region32_t, i));
        more = pixman_region32_not_empty(&part) &&
            !pixman_region32_equal(&part, &shows);
    }
    if (more) wlr_scene_buffer_set_buffer_with_damage(n, pixel(), NULL);
    pixman_region32_fini(&part);
    pixman_region32_fini(&shows);
    return more;
}

/*! Damages all of the glass and the corners that would be drawn in part. */
static void damage_glass(struct wlr_scene_output *so)
{
    gboolean again = TRUE;
    guint tries = g_list_length(glasses) + 4 * g_list_length(rounded) + 1;
    GList *it;
    gint i;

    /* a change in part of what is under glass shows all over it; and that
       may be under another glass */
    if (!so->output->needs_frame &&
        !pixman_region32_not_empty(&so->pending_commit_damage))
        return;
    while (again && tries--) {
        GArray *drawn = drawn_next(so);

        again = FALSE;
        for (it = glasses; it; it = g_list_next(it))
            if (damage_all(((WlrGlass*)it->data)->node, so, drawn))
                again = TRUE;
        for (it = rounded; it; it = g_list_next(it)) {
            const WlrCorners *k = it->data;

            for (i = 0; i < 4; ++i)
                if (damage_all(k->corner[i].over, so, drawn)) again = TRUE;
        }
        drawn_free(drawn);
    }
}

/* silk, dust, and windows that go somewhere */

static void leaf_size(struct wlr_scene_node *n, gint *w, gint *h)
{
    if (n->type == WLR_SCENE_NODE_RECT) {
        const struct wlr_scene_rect *r = wlr_scene_rect_from_node(n);

        *w = r->width;
        *h = r->height;
    } else {
        const struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(n);

        *w = b->dst_width;
        *h = b->dst_height;
        if (!*w || !*h) {
            *w = b->buffer_width;
            *h = b->buffer_height;
            wlr_output_transform_coords(b->transform, w, h);
        }
    }
}

typedef struct {
    struct wlr_render_pass *pass;
    struct wlr_box pic;         /* in the window */
    gdouble k;
    GSList *textures;           /* to free after */
} Drawing;

static void leaf_bounds(struct wlr_scene_node *n, gint x, gint y,
                        gpointer data)
{
    struct wlr_box *b = data;
    gint w, h, right, bottom;

    leaf_size(n, &w, &h);
    if (w <= 0 || h <= 0) return;
    right = MAX(b->x + b->width, x + w);
    bottom = MAX(b->y + b->height, y + h);
    b->x = MIN(b->x, x);
    b->y = MIN(b->y, y);
    b->width = right - b->x;
    b->height = bottom - b->y;
}

static void leaf_draw(struct wlr_scene_node *n, gint x, gint y, gpointer data)
{
    Drawing *d = data;
    struct wlr_box to;
    gint w, h;

    leaf_size(n, &w, &h);
    x -= d->pic.x;
    y -= d->pic.y;
    to.x = round(x * d->k);
    to.y = round(y * d->k);
    to.width = round((x + w) * d->k) - to.x;
    to.height = round((y + h) * d->k) - to.y;
    if (to.width <= 0 || to.height <= 0) return;
    if (n->type == WLR_SCENE_NODE_RECT) {
        const gfloat *c = wlr_scene_rect_from_node(n)->color;

        wlr_render_pass_add_rect(d->pass, &(struct wlr_render_rect_options){
            .box = to,
            .color = { c[0], c[1], c[2], c[3] }
        });
    } else {
        struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(n);
        struct wlr_texture *t = b->texture;

        if (!t && b->buffer) {
            struct wlr_client_buffer *cb = wlr_client_buffer_get(b->buffer);

            if (cb)
                t = cb->texture;
            else if ((t = wlr_texture_from_buffer(renderer, b->buffer)))
                d->textures = g_slist_prepend(d->textures, t);
        }
        if (!t) return;
        wlr_render_pass_add_texture(d->pass,
            &(struct wlr_render_texture_options){
                .texture = t,
                .src_box = b->src_box,
                .dst_box = to,
                .alpha = &b->opacity,
                .transform = wlr_output_transform_invert(b->transform),
                .filter_mode = b->filter_mode
            });
    }
}

static void picture_free(Effect *e)
{
    if (e->texture) wlr_texture_destroy(e->texture);
    if (e->buffer) wlr_buffer_drop(e->buffer);
    e->texture = NULL;
    e->buffer = NULL;
}

static struct wlr_buffer *picture_buffer(gint w, gint h)
{
    const struct wlr_drm_format_set *formats =
        wlr_renderer_get_texture_formats(renderer, allocator->buffer_caps);
    const struct wlr_drm_format *format = formats ?
        wlr_drm_format_set_get(formats, DRM_FORMAT_ARGB8888) : NULL;

    return format ? wlr_allocator_create_buffer(allocator, w, h, format) :
        NULL;
}

/*! Draws what is in part of a tree, with force shown, k times as large. */
static gboolean picture_draw(struct wlr_scene_tree *t,
                             const struct wlr_scene_node *force,
                             const struct wlr_box *pic, gdouble k,
                             struct wlr_buffer *b)
{
    Drawing d = { .pic = *pic, .k = k };
    gboolean drawn;

    if (!(d.pass = wlr_renderer_begin_buffer_pass(renderer, b, NULL)))
        return FALSE;
    wlr_render_pass_add_rect(d.pass, &(struct wlr_render_rect_options){
        .box = { .width = b->width, .height = b->height },
        .blend_mode = WLR_RENDER_BLEND_MODE_NONE
    });
    each_leaf(&t->node, -t->node.x, -t->node.y, force, leaf_draw, &d);
    drawn = wlr_render_pass_submit(d.pass);
    g_slist_free_full(d.textures, (GDestroyNotify)wlr_texture_destroy);
    return drawn;
}

/*! Draws the window's frame and what is in it into e's picture. */
static gboolean picture_take(Effect *e, WlrCanvas *c,
                             const struct wlr_scene_node *force, gdouble k)
{
    struct wlr_box pic = { 0 };
    const gint border = 2 * c->border_width, around = 80;
    struct wlr_box limit;
    gint w, h;

    e->width = c->width + border;
    e->height = c->height + border;
    pic.width = e->width;
    pic.height = e->height;
    /* relative to the window: its tree is the only one not at 0, 0 */
    each_leaf(&c->tree->node, -c->tree->node.x, -c->tree->node.y, force,
              leaf_bounds, &pic);
    limit.x = limit.y = -around;
    limit.width = e->width + 2 * around;
    limit.height = e->height + 2 * around;
    if (!wlr_box_intersection(&pic, &pic, &limit)) return FALSE;
    e->pic = pic;
    e->radius = c->corners ? c->corners->radius : 0;
    e->frame_width = frame_line(c, e->frame);
    w = ceil(pic.width * k);
    h = ceil(pic.height * k);

    if (e->texture) wlr_texture_destroy(e->texture);
    e->texture = NULL;
    if (!e->buffer || e->buffer_w != w || e->buffer_h != h) {
        picture_free(e);
        if (!(e->buffer = picture_buffer(w, h))) return FALSE;
        e->buffer_w = w;
        e->buffer_h = h;
    }
    if (picture_draw(c->tree, force, &pic, k, e->buffer))
        e->texture = wlr_texture_from_buffer(renderer, e->buffer);
    return e->texture != NULL;
}

/*! The bent window as triangles. */
static Vertex *silk_mesh(const Effect *e, const Mapping *m, gint *n)
{
    const gint cols = (e->pic.width + SILK_CELL_W - 1) / SILK_CELL_W;
    const gint rows = (e->pic.height + SILK_CELL_H - 1) / SILK_CELL_H;
    Vertex *points = g_new0(Vertex, (cols + 1) * (rows + 1)), *v, *q;
    gint x, y, k;

    for (y = 0; y <= rows; ++y)
        for (x = 0; x <= cols; ++x) {
            const gint px = MIN(x * SILK_CELL_W, e->pic.width);
            const gint py = MIN(y * SILK_CELL_H, e->pic.height);
            const gdouble wx = e->pic.x + px, wy = e->pic.y + py;
            gdouble dx, dy, light;

            q = &points[y * (cols + 1) + x];
            lw_cloth_at(&e->cloth, wx / e->width, wy / e->height, &dx, &dy,
                        &light);
            map_point(m, e->x + wx + dx, e->y + wy + dy, q->dst);
            q->src[0] = (gfloat)px / e->pic.width;
            q->src[1] = (gfloat)py / e->pic.height;
            q->pos[0] = light;
        }
    *n = cols * rows * 6;
    q = v = g_new(Vertex, *n);
    for (y = 0; y < rows; ++y)
        for (x = 0; x < cols; ++x)
            for (k = 0; k < 6; ++k)
                *q++ = points[(y + (corners[k] >> 1)) * (cols + 1) + x +
                              (corners[k] & 1)];
    g_free(points);
    return v;
}

/*! Where the window shows now, as large as it is there. */
static Vertex *flat_mesh(const Effect *e, const Mapping *m, gint *n)
{
    const gdouble sx = e->at.width / e->width, sy = e->at.height / e->height;
    Vertex *v = g_new0(Vertex, 6);
    gint k;

    for (k = 0; k < 6; ++k) {
        v[k].src[0] = corners[k] & 1;
        v[k].src[1] = corners[k] >> 1;
        map_point(m, e->at.x + (e->pic.x + v[k].src[0] * e->pic.width) * sx,
                  e->at.y + (e->pic.y + v[k].src[1] * e->pic.height) * sy,
                  v[k].dst);
        v[k].pos[0] = 1;
    }
    *n = 6;
    return v;
}

/*! The specks still there, two triangles each. */
static Vertex *dust_mesh(const Effect *e, const Mapping *m, gint *n)
{
    const gint cell = lw_dust_cell(&e->dust);
    const gint x1 = e->pic.x, y1 = e->pic.y;
    const gint x2 = x1 + e->pic.width, y2 = y1 + e->pic.height;
    const gint gx1 = floor((gdouble)x1 / cell), gy1 = floor((gdouble)y1 / cell);
    const gint cols = (x2 + cell - 1) / cell - gx1;
    const gint rows = (y2 + cell - 1) / cell - gy1;
    Vertex *v = g_new(Vertex, MAX(cols * rows, 1) * 6), *q = v;
    gint i, j, k;

    for (j = gy1; j < gy1 + rows; ++j) {
        /* those still in their place, side by side, are drawn as one */
        gboolean still = FALSE;

        for (i = gx1; i < gx1 + cols; ++i) {
            const gint l = MAX(i * cell, x1), r = MIN((i + 1) * cell, x2);
            const gint t = MAX(j * cell, y1), b = MIN((j + 1) * cell, y2);
            const gdouble cx = (l + r) / 2.0, cy = (t + b) / 2.0;
            gdouble dx, dy, s, a;

            if (l >= r || t >= b ||
                !lw_dust_speck(&e->dust, i, j, &dx, &dy, &s, &a)) {
                still = FALSE;
                continue;
            }
            if (s == 1 && still) {
                /* its right side goes further */
                for (k = 0; k < 6; ++k)
                    if (corners[k] & 1) {
                        map_point(m, e->x + r,
                                  e->y + (corners[k] & 2 ? b : t),
                                  q[k - 6].dst);
                        q[k - 6].src[0] = (gfloat)(r - x1) / e->pic.width;
                    }
                continue;
            }
            still = s == 1;
            for (k = 0; k < 6; ++k, ++q) {
                const gint x = corners[k] & 1 ? r : l;
                const gint y = corners[k] & 2 ? b : t;

                map_point(m, e->x + cx + (x - cx) * s + dx,
                          e->y + cy + (y - cy) * s + dy, q->dst);
                q->src[0] = (gfloat)(x - x1) / e->pic.width;
                q->src[1] = (gfloat)(y - y1) / e->pic.height;
                q->pos[0] = -MAX(a * e->fade, 1e-4);
                q->pos[1] = 0;
            }
        }
    }
    *n = q - v;
    return v;
}

static void effect_drawn(struct wl_listener *l, void *data)
{
    Effect *e = wl_container_of(l, e, sample);
    const struct wlr_scene_output_sample_event *ev = data;
    struct wlr_gles2_texture_attribs attribs, was;
    const pixman_box32_t *r, *all;
    pixman_region32_t shows;
    const Program *p;
    Mapping m;
    Saved saved;
    Vertex *v;
    gint i, n, count;

    if (ev->direct_scanout || !e->texture || !gl_ready()) return;
    wlr_gles2_texture_get_attribs(e->texture, &attribs);
    p = &mesh[attribs.target != GL_TEXTURE_2D];
    if (!p->id) return;
    mapping_of(ev->output, &m);
    shown_region(e->node, &m, &shows);
    if (pixman_region32_not_empty(&shows)) {
        const gboolean glass = e->glass && has_glass();
        gfloat mixing = e->was ? e->mixing : 0;

        gl_begin(&saved);
        if (e->was) {
            wlr_gles2_texture_get_attribs(e->was, &was);
            if (was.target != attribs.target) mixing = 0;
        }
        if (!glass || blur_behind(&saved, &shows)) {
            all = pixman_region32_extents(&shows);
            use_final(p, &saved, ev->output->output, &m);
            use_texture(p->mask, 1, &attribs);
            /* never in the unit of another kind of texture */
            glUniform1i(p->was, 3);
            glUniform1f(p->mixing, mixing);
            glUniform1f(p->seen, e->kind == SILK || e->kind == DUST ? 1 :
                        e->seen);
            if (mixing > 0) {
                use_texture(p->was, 3, &was);
                glUniform4f(p->was_box, (gfloat)e->was_width / e->width /
                            e->was_pic.width, (gfloat)e->was_height /
                            e->height / e->was_pic.height,
                            -(gfloat)e->was_pic.x / e->was_pic.width,
                            -(gfloat)e->was_pic.y / e->was_pic.height);
            }
            /* and how round the glass is */
            glUniform1f(p->whole, e->whole);
            glUniform1f(p->blurred, glass ? 1 + e->lens_radius : 0);
            glUniform4f(p->lens, e->lens.x - e->pic.x,
                        e->lens.y - e->pic.y, e->lens.width, e->lens.height);
            glUniform2f(p->origin, all->x1, all->y1);
            glUniform2fv(p->seed, 1, e->seed);
            glUniform2f(p->size, e->pic.width, e->pic.height);
            glUniform4f(p->body, -e->pic.x, -e->pic.y, e->width, e->height);
            glUniform1f(p->radius, e->radius);
            glUniform1f(p->frame_width, e->frame_width);
            glUniform4fv(p->frame, 1, e->frame);
            v = e->kind == SILK ? silk_mesh(e, &m, &count) :
                e->kind == DUST ? dust_mesh(e, &m, &count) :
                flat_mesh(e, &m, &count);
            /* not over the windows above it */
            glEnable(GL_SCISSOR_TEST);
            r = pixman_region32_rectangles(&shows, &n);
            vertices(v, count);
            for (i = 0; i < n; ++i) {
                glScissor(r[i].x1, r[i].y1, r[i].x2 - r[i].x1,
                          r[i].y2 - r[i].y1);
                glDrawArrays(GL_TRIANGLES, 0, count);
            }
            vertices_end();
            g_free(v);
            drop_texture(1, &attribs);
            if (mixing > 0) drop_texture(3, &was);
        }
        gl_end(&saved);
    }
    pixman_region32_fini(&shows);
}

static Effect *effect_new(WlrCanvas *c, EffectKind kind)
{
    Effect *e = g_new0(Effect, 1);

    e->kind = kind;
    e->canvas = c;
    e->x = c->tree->node.x;
    e->y = c->tree->node.y;
    e->since = e->last = g_get_monotonic_time();
    e->fade = 1;
    e->node = wlr_scene_buffer_create(lw_layers[WLR_LAYER_WINDOWS], pixel());
    e->node->point_accepts_input = takes_no_input;
    wlr_scene_node_place_above(&e->node->node, &c->tree->node);
    e->sample.notify = effect_drawn;
    wl_signal_add(&e->node->events.output_sample, &e->sample);
    effects = g_list_append(effects, e);
    /* they begin as they are first drawn */
    if (kind != SILK && kind != DUST && kind != SIZE) e->since = 0;
    return e;
}

static void was_free(Effect *e)
{
    if (e->was) wlr_texture_destroy(e->was);
    if (e->was_buffer) wlr_buffer_drop(e->was_buffer);
    e->was = NULL;
    e->was_buffer = NULL;
}

static void effect_free(Effect *e)
{
    effects = g_list_remove(effects, e);
    wl_list_remove(&e->sample.link);
    wlr_scene_node_destroy(&e->node->node);
    picture_free(e);
    was_free(e);
    g_free(e);
}

static Effect *effect_of(WlrCanvas *c)
{
    GList *it;

    for (it = effects; it; it = g_list_next(it))
        if (((Effect*)it->data)->canvas == c) return it->data;
    return NULL;
}

void lw_silk_stop(WlrCanvas *c)
{
    Effect *e = effects ? effect_of(c) : NULL;

    if (e) effect_free(e);
}

void lw_silk_moved(WlrCanvas *c, gint from_x, gint from_y)
{
    WlrSurface *s = c->owner ? c->owner : c->dialog;
    Effect *e;

    if (!silk || !c->shown || c->parent || !s || !plays(s) ||
        lw_canvas_layer(c->layer) != WLR_LAYER_WINDOWS)
        return;
    if ((e = effect_of(c))) {
        /* the hand comes first */
        if (e->kind == SILK || !moveresize_in_progress) return;
        effect_free(e);
    }
    e = effect_new(c, SILK);
    e->cloth.strength = silk;
    e->cloth.last_pos.x = from_x;
    e->cloth.last_pos.y = from_y;
}

void lw_dust_cut(WlrCanvas *c)
{
    const gint64 now = g_get_monotonic_time();
    const struct wlr_box b = {
        c->tree->node.x, c->tree->node.y, c->width, c->height
    };
    GList *it;

    if (c->parent || !c->owner) return;
    for (it = effects; it; it = g_list_next(it)) {
        Effect *e = it->data;
        const struct wlr_box d = {
            e->node->node.x, e->node->node.y,
            e->node->dst_width, e->node->dst_height
        };
        struct wlr_box both;

        if (e->kind == DUST && !e->cut && wlr_box_intersection(&both, &b, &d))
            e->cut = now;
    }
}

/*! As CSS has it: how far it is at t of its time. */
static gdouble bezier(gdouble x1, gdouble y1, gdouble x2, gdouble y2,
                      gdouble t)
{
    gdouble low = 0, high = 1, k = t;
    gint i;

    if (t <= 0 || t >= 1) return CLAMP(t, 0, 1);
    for (i = 0; i < 20; ++i) {
        const gdouble x = 3 * k * (1 - k) * (1 - k) * x1 +
            3 * k * k * (1 - k) * x2 + k * k * k;

        if (x < t) low = k;
        else high = k;
        k = (low + high) / 2;
    }
    return 3 * k * (1 - k) * (1 - k) * y1 + 3 * k * k * (1 - k) * y2 +
        k * k * k;
}

/*! Some of the way to the taskbar, at the bottom middle of its monitor. */
static void to_taskbar(Effect *e)
{
    struct wlr_output *o = wlr_output_layout_output_at(lw_layout,
        e->x + e->width / 2, e->y + e->height / 2);
    struct wlr_box m = { e->x, e->y, e->width, e->height };
    const gdouble p = e->far;

    if (o) wlr_output_layout_get_box(lw_layout, o, &m);
    e->at.width = e->width * (1 - 0.6 * p);
    e->at.height = e->height * (1 - 0.6 * p);
    e->at.x = e->x + (m.x + m.width / 2.0 - e->x - e->width * 0.2) * p;
    e->at.y = e->y + (m.y + m.height - e->y - e->height * 0.4) * p;
}

/*! Where it is, but as large as that, and so many pixels lower. */
static void in_place(Effect *e, gdouble size, gdouble lower)
{
    e->at.width = e->width * size;
    e->at.height = e->height * size;
    e->at.x = e->x + (e->width - e->at.width) / 2;
    e->at.y = e->y + (e->height - e->at.height) / 2 + lower;
}

/*! Those that come, whose window is there already. */
static gboolean comes(const Effect *e)
{
    return e->kind == SHOW || e->kind == OPEN || e->kind == RISE;
}

/*! Moves SIZE on; FALSE once it is over. */
static gboolean size_step(Effect *e, WlrSurface *s, gint64 now)
{
    const gdouble t = (gdouble)(now - e->since) / e->time;
    gdouble p = bezier(0.2, 0.7, 0.2, 1, t);

    e->at.x = e->from.x + (e->x - e->from.x) * p;
    e->at.y = e->from.y + (e->y - e->from.y) * p;
    e->at.width = e->from.width + (e->width - e->from.width) * p;
    e->at.height = e->from.height + (e->height - e->from.height) * p;
    e->seen = 1;
    if (!e->drawn && (lw_surface_caught_up(s) || now - e->since > SIZE_WAIT))
        e->drawn = now;
    p = e->drawn ? (gdouble)(now - e->drawn) / e->time : 0;
    e->mixing = 1 - bezier(0.2, 0.7, 0.2, 1, p);
    if (!e->drawn && e->glass) {
        /* the glass is still that of the old size */
        const gdouble sx = (gdouble)e->width / e->was_width;
        const gdouble sy = (gdouble)e->height / e->was_height;

        e->lens.x = round(e->was_lens.x * sx);
        e->lens.y = round(e->was_lens.y * sy);
        e->lens.width = round(e->was_lens.width * sx);
        e->lens.height = round(e->was_lens.height * sy);
    }
    return MIN(t, p) < 1;
}

/*! Moves those that come and go on; FALSE once they are over. */
static gboolean flat_step(Effect *e, gint64 now)
{
    static const struct { gdouble time, x1, y1, x2, y2; } how[] = {
        [HIDE] = { FLY_TIME, 0.4, 0, 0.8, 0.6 },
        [SHOW] = { FLY_TIME, 0.2, 0.4, 0.2, 1 },
        [OPEN] = { OPEN_TIME, 0.2, 0.6, 0.3, 1 },
        [LEAVE] = { LEAVE_TIME, 0.21, 0.02, 0.76, 0.36 },
        [RISE] = { RISE_TIME, 0.16, 1, 0.3, 1 },
        [SINK] = { SINK_TIME, 0.4, 0, 1, 1 }
    };
    gdouble t, p;

    if (!e->since) e->since = now;
    t = (now - e->since) / how[e->kind].time;
    p = bezier(how[e->kind].x1, how[e->kind].y1, how[e->kind].x2,
               how[e->kind].y2, t);
    e->far = comes(e) ? e->start * (1 - p) : e->start + (1 - e->start) * p;
    e->seen = 1 - e->far;
    switch (e->kind) {
    case OPEN:
        in_place(e, 1, 0);
        break;
    case LEAVE:
        in_place(e, 1 - 0.06 * e->far, 0);
        e->seen = (1 - e->start) * (1 - MIN(t, 1));
        break;
    case RISE:
        in_place(e, 1 - 0.08 * e->far, 36 * e->far);
        break;
    case SINK:
        in_place(e, 1 - 0.06 * e->far, 28 * e->far);
        break;
    default:
        to_taskbar(e);
    }
    return t < 1;
}

/*! It is to be drawn, for its time to pass. */
static void effect_begin(Effect *e)
{
    wlr_scene_buffer_set_dest_size(e->node, e->width, e->height);
    wlr_scene_node_set_position(&e->node->node, e->x, e->y);
}

static gdouble output_scale(WlrSurface *s)
{
    struct wlr_output *o = lw_surface_output(lw_surface_id(s));

    return o ? o->scale : 1;
}

/*! Whether it is a window's frame, whose changes may be animated. */
static gboolean animates(WlrCanvas *c)
{
    return effects_on && !c->parent && c->owner && c->owner->frame == c &&
        lw_canvas_layer(c->layer) == WLR_LAYER_WINDOWS && !lw_locked();
}

static void glass_of(Effect *e, const WlrCanvas *c, WlrSurface *s)
{
    /* the frame's, or else the client's */
    const WlrGlass *g = c->glass ? c->glass : s->glass;

    e->glass = g != NULL;
    if (!g) return;
    wlr_scene_node_coords(&g->node->node, &e->lens.x, &e->lens.y);
    e->lens.x -= e->x;
    e->lens.y -= e->y;
    e->lens.width = g->width;
    e->lens.height = g->height;
    e->lens_radius = g->radius;
    e->whole = glass_whole(s);
    memcpy(e->seed, g->seed, sizeof(e->seed));
}

/*! Ends what a frame does, or did as it was hidden: how far it was from its
  place, or OTHERWISE if it was nothing of that. The start menu's frame is
  another each time. */
static gdouble effect_drop(const WlrCanvas *c, gboolean start,
                           gdouble otherwise)
{
    GList *it, *next;

    for (it = effects; it; it = next) {
        Effect *e = it->data;

        next = g_list_next(it);
        if (e->canvas != c && e->gone != c && !(start && e->kind == SINK))
            continue;
        if (e->canvas != c || comes(e)) otherwise = e->far;
        effect_free(e);
    }
    return otherwise;
}

/*! A frame that is about to be hidden goes, as a picture. */
static void leave(WlrCanvas *c, EffectKind kind,
                  const struct wlr_scene_node *force)
{
    const gdouble start = effect_drop(c, FALSE, 0);
    Effect *e = effect_new(c, kind);

    e->start = start;
    glass_of(e, c, c->owner);
    e->canvas = NULL;
    e->gone = c;
    if (picture_take(e, c, force, output_scale(c->owner)))
        effect_begin(e);
    else
        effect_free(e);
}

void lw_dust_closing(WlrSurface *s)
{
    WlrCanvas *c = s->frame;
    struct wlr_output *o;
    Effect *e, *oldest = NULL;
    GList *it;
    gint n = 0;

    if (!c || !c->shown || lw_locked()) return;
    if (sinks && is_start(s)) {
        /* the client's part is hidden already, but still there */
        leave(c, SINK, s->tree ? &s->tree->node : NULL);
        return;
    }
    if (!dust_time || !plays(s)) return;
    lw_silk_stop(c);
    for (it = effects; it; it = g_list_next(it)) {
        e = it->data;
        if (e->kind != DUST) continue;
        if (!oldest) oldest = e;
        ++n;
    }
    if (n >= MAX_DUST) effect_free(oldest);
    o = lw_surface_output(lw_surface_id(s));
    e = effect_new(c, DUST);
    e->canvas = NULL;
    /* the client's part is hidden already, but still there */
    if (!picture_take(e, c, s->tree ? &s->tree->node : NULL,
                      o ? o->scale : 1)) {
        effect_free(e);
        return;
    }
    glass_of(e, c, s);
    e->dust.size.width = e->width;
    e->dust.size.height = e->height;
    e->dust.seed = g_random_int();
    /* it is to be drawn, for its time to pass */
    wlr_scene_buffer_set_dest_size(e->node, e->width, e->height);
    wlr_scene_node_set_position(&e->node->node, e->x, e->y);
}

/* popups */

/*! Less of it shows, until the output is drawn. */
static void leaf_fade(struct wlr_scene_node *n, gint x, gint y, gpointer data)
{
    const gfloat k = *(gfloat*)data;
    Hidden h = { .node = n };
    gint i;

    if (n->type == WLR_SCENE_NODE_RECT) {
        struct wlr_scene_rect *r = wlr_scene_rect_from_node(n);
        gfloat less[4];

        memcpy(h.color, r->color, sizeof(h.color));
        /* they are premultiplied */
        for (i = 0; i < 4; ++i) less[i] = r->color[i] * k;
        wlr_scene_rect_set_color(r, less);
    } else {
        struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(n);

        h.opacity = b->opacity;
        wlr_scene_buffer_set_opacity(b, h.opacity * k);
    }
    g_array_append_val(hidden, h);
}

static void fade_destroyed(struct wl_listener *l, void *data)
{
    Fade *f = wl_container_of(l, f, destroy);

    wl_list_remove(&f->destroy.link);
    glass_free(f->glass);
    fades = g_list_remove(fades, f);
    g_free(f);
}

static void fade_free(Fade *f)
{
    if (f->gone) wlr_scene_node_destroy(&f->tree->node);
    else fade_destroyed(&f->destroy, NULL);
}

static Fade *fade_new(struct wlr_scene_tree *tree, gconstpointer who,
                      gboolean gone, gfloat from)
{
    Fade *f = g_new0(Fade, 1);

    f->tree = tree;
    f->who = who;
    f->gone = gone;
    f->from = f->seen = from;
    f->made = g_get_monotonic_time();
    f->destroy.notify = fade_destroyed;
    wl_signal_add(&tree->node.events.destroy, &f->destroy);
    fades = g_list_prepend(fades, f);
    return f;
}

/*! Ends what a popup does: how much of it showed, or OTHERWISE. */
static gfloat fade_drop(gconstpointer who, gfloat otherwise)
{
    GList *it, *next;

    for (it = fades; it; it = next) {
        Fade *f = it->data;

        next = g_list_next(it);
        if (f->who != who) continue;
        otherwise = f->seen;
        fade_free(f);
    }
    return otherwise;
}

/*! Where a tree shows, with force taken as shown. */
static struct wlr_box tree_box(struct wlr_scene_tree *t,
                               const struct wlr_scene_node *force)
{
    struct wlr_box b = { 0 };
    gint x, y;

    each_leaf(&t->node, -t->node.x, -t->node.y, force, leaf_bounds, &b);
    wlr_scene_node_coords(&t->node, &x, &y);
    b.x += x;
    b.y += y;
    return b;
}

/*! The output a popup is on, NULL if it is not to fade: what covers all of it
  is no popup, but as what a part of the screen is chosen with. */
static struct wlr_output *fade_output(const struct wlr_box *b)
{
    struct wlr_output *o = wlr_output_layout_output_at(lw_layout,
        b->x + b->width / 2.0, b->y + b->height / 2.0);
    struct wlr_box all, both;

    if (!o || wlr_box_empty(b)) return NULL;
    wlr_output_layout_get_box(lw_layout, o, &all);
    return wlr_box_intersection(&both, b, &all) && wlr_box_equal(&both, &all) ?
        NULL : o;
}

void lw_fade_in(struct wlr_scene_tree *tree, gconstpointer who,
                const gchar *app)
{
    const gfloat from = fade_drop(who, 0);

    if (effects_on && fades_in && !lw_locked() && !apart(NULL, app))
        fade_new(tree, who, FALSE, from);
}

void lw_fade_out(struct wlr_scene_tree *tree, gconstpointer who,
                 const gchar *app)
{
    const gfloat from = fade_drop(who, 1);
    struct wlr_scene_node *n = &tree->node;
    /* a client's is hidden already; one of the core's isn't, and what the core
       hides inside of it is to stay so */
    const struct wlr_scene_node *const force =
        lw_canvas_alive((guintptr)who) ? NULL : n;
    struct wlr_scene_tree *to;
    struct wlr_scene_buffer *node;
    struct wlr_buffer *buffer;
    struct wlr_output *o;
    struct wlr_box b, pic;
    gint x, y;
    GList *it;
    Fade *f;

    if (!effects_on || !fades_out || lw_locked() || apart(NULL, app) ||
        !wlr_scene_node_coords(&n->parent->node, &x, &y))
        return;
    b = tree_box(tree, force);
    if (!(o = fade_output(&b))) return;
    wlr_scene_node_coords(n, &x, &y);
    pic = b;
    pic.x -= x;
    pic.y -= y;
    if (!(buffer = picture_buffer(ceil(b.width * o->scale),
                                  ceil(b.height * o->scale))))
        return;
    if (!picture_draw(tree, force, &pic, o->scale, buffer)) {
        wlr_buffer_drop(buffer);
        return;
    }
    /* over it, or the window it is of, which may go as well */
    while (n->parent->node.parent != &lw_scene->tree) n = &n->parent->node;
    to = wlr_scene_tree_create(n->parent);
    wlr_scene_node_place_above(&to->node, n);
    wlr_scene_node_set_position(&to->node, x, y);
    node = wlr_scene_buffer_create(to, buffer);
    wlr_buffer_drop(buffer);
    node->point_accepts_input = takes_no_input;
    wlr_scene_node_set_position(&node->node, pic.x, pic.y);
    wlr_scene_buffer_set_dest_size(node, pic.width, pic.height);
    f = fade_new(to, who, TRUE, from);
    for (it = glasses; it; it = g_list_next(it)) {
        const WlrGlass *g = it->data;
        const struct wlr_box at = {
            g->node->node.x, g->node->node.y, g->width, g->height
        };

        if (g->node->node.parent != tree) continue;
        glass_put(to, &f->glass, &at, g->radius);
        if (f->glass) memcpy(f->glass->seed, g->seed, sizeof(g->seed));
        break;
    }
}

/*! Moves a popup on; FALSE once it is over. */
static gboolean fade_step(Fade *f, struct wlr_scene_output *so, gint64 now)
{
    const struct wlr_box b = tree_box(f->tree, NULL);
    struct wlr_box o = { so->x, so->y, 0, 0 }, both;
    gdouble t;

    if (lw_locked()) return FALSE;
    wlr_output_effective_resolution(so->output, &o.width, &o.height);
    if (!wlr_box_intersection(&both, &b, &o))
        /* nobody sees it end */
        return now - f->made < G_USEC_PER_SEC;
    if (!f->since) {
        if (!f->gone && !fade_output(&b)) return FALSE;
        f->since = now;
    }
    t = (gdouble)(now - f->since) / (f->gone ? FADE_OUT_TIME : FADE_IN_TIME);
    if (t >= 1) return FALSE;
    if (f->gone)
        f->seen = f->from * (1 - t);
    else {
        f->seen = f->from + (1 - f->from) * bezier(0.2, 0.7, 0.2, 1, t);
        f->slid = round(FADE_SLIDE * (1 - f->seen));
        wlr_scene_node_set_position(&f->tree->node, f->tree->node.x,
                                    f->tree->node.y - f->slid);
    }
    each_leaf(&f->tree->node, 0, 0, NULL, leaf_fade, &f->seen);
    wlr_output_schedule_frame(so->output);
    return TRUE;
}

/*! What the core shows over the windows for a moment. */
static gboolean is_popup(const WlrCanvas *c)
{
    return !c->parent && lw_canvas_layer(c->layer) >= WLR_LAYER_POPUP;
}

void lw_fly_hiding(WlrCanvas *c)
{
    WlrSurface *s = c->owner;

    if (!c->shown || !effects_on) return;
    if (is_popup(c)) lw_fade_out(c->tree, c, NULL);
    if (!s) return;
    c->minimized = (s->states & OB_SURFACE_STATE_ICONIC) != 0;
    /* one that closes went already (lw_dust_closing) */
    if ((s->dialog ? !s->dialog->shown : !s->mapped) || !animates(c)) return;
    /* the core has one of its own */
    if (c->minimized && config_animate_iconify) return;
    if (is_start(s)) {
        if (sinks) leave(c, SINK, NULL);
    } else if (plays(s)) {
        if (c->minimized && flies) leave(c, HIDE, NULL);
        else if (leaves) leave(c, LEAVE, NULL);
    }
}

void lw_fly_showing(WlrCanvas *c)
{
    WlrSurface *s = c->owner;
    const gboolean was = c->minimized, again = c->opened;
    EffectKind kind;
    gboolean start;
    gdouble far;

    if (c->shown || !effects_on) return;
    if (is_popup(c)) lw_fade_in(c->tree, c, NULL);
    if (!s) return;
    c->minimized = FALSE;
    c->opened = TRUE;
    /* the focus may have gone elsewhere since */
    lw_dress(c);
    start = is_start(s);
    far = effect_drop(c, start, 1);
    if (!animates(c) || (was && config_animate_iconify)) return;
    if (start ? !rises : !plays(s) || !(again ? returns : opens)) return;
    kind = start ? RISE : again ? SHOW : OPEN;
    effect_new(c, kind)->start = far;
}

void lw_size_changing(WlrCanvas *c)
{
    const gboolean part = c->parent != NULL;
    Effect *e;

    while (c->parent) c = c->parent;
    if (!resizes || !c->shown || moveresize_in_progress || !animates(c) ||
        !plays(c->owner))
        return;
    /* parts are also resized by themselves */
    if ((e = effect_of(c)) && (part || comes(e) || e->waiting)) return;
    if (e && e->kind != SIZE) {
        effect_free(e);
        e = NULL;
    }
    if (!e) {
        e = effect_new(c, SIZE);
        e->at.x = e->x;
        e->at.y = e->y;
        e->at.width = c->width + 2 * c->border_width;
        e->at.height = c->height + 2 * c->border_width;
    }
    /* what it looks like, before any of it changes */
    picture_free(e);
    was_free(e);
    e->from = e->at;
    if (!picture_take(e, c, NULL, output_scale(c->owner))) {
        effect_free(e);
        return;
    }
    e->was = e->texture;
    e->was_buffer = e->buffer;
    glass_of(e, c, c->owner);
    e->was_lens = e->lens;
    e->was_pic = e->pic;
    e->was_width = e->width;
    e->was_height = e->height;
    e->texture = NULL;
    e->buffer = NULL;
    e->waiting = TRUE;
}

void lw_size_changed(WlrCanvas *c)
{
    Effect *e = effects ? effect_of(c) : NULL;
    gdouble w, h, d;

    if (!e || comes(e)) return;
    if (e->kind == SIZE && e->waiting) {
        w = c->width + 2 * c->border_width - e->from.width;
        h = c->height + 2 * c->border_width - e->from.height;
        d = w * w + h * h;
        /* the less it changes, the shorter */
        e->time = SIZE_TIME * d / (d + 60000);
        if (e->time > 20000) {
            e->waiting = FALSE;
            e->since = g_get_monotonic_time();
            e->drawn = 0;
            return;
        }
    }
    effect_free(e);
}

/*! Moves e on; FALSE once it is over. */
static gboolean effect_step(Effect *e, struct wlr_scene_output *so,
                            gint64 now)
{
    gdouble left = 0, right = 0, up = 0, down = 0;

    /* it wasn't resized after all */
    if (e->waiting) return FALSE;
    if (e->canvas) {
        WlrCanvas *c = e->canvas;
        WlrSurface *s = c->owner ? c->owner : c->dialog;
        const ivec2 pos = { .x = c->tree->node.x, .y = c->tree->node.y };
        ivec2 size;

        if (!c->shown || lw_locked() ||
            !(e->kind == RISE ? is_start(s) : plays(s)) ||
            !picture_take(e, c, NULL, so->output->scale))
            return FALSE;
        size.width = e->width;
        size.height = e->height;
        e->x = pos.x;
        e->y = pos.y;
        glass_of(e, c, s);
        wlr_scene_node_place_above(&e->node->node, &c->tree->node);
        if (e->kind == SILK) {
            if (lw_cloth_update(&e->cloth, pos, size,
                                MIN((now - e->last) / 1e6, 0.05)))
                return FALSE;
            e->cloth.active = true;
            e->cloth.last_pos = pos;
            left = right = up = down = lw_cloth_reach(&e->cloth);
        } else if (!(e->kind == SIZE ? size_step(e, s, now) :
                     flat_step(e, now)))
            return FALSE;
    } else if (e->kind != DUST) {
        if (lw_locked() || !flat_step(e, now)) return FALSE;
    } else {
        e->dust.progress = (now - e->since) / 1e6 / dust_time;
        e->fade = e->cut ? 1 - (gdouble)(now - e->cut) / DUST_CUT : 1;
        if (e->dust.progress >= 1 || e->fade <= 0) return FALSE;
        lw_dust_reach(e->dust.progress, &left, &right, &up, &down);
    }
    e->last = now;
    if (e->kind != SILK && e->kind != DUST) {
        const gdouble sx = e->at.width / e->width;
        const gdouble sy = e->at.height / e->height;
        const gint x = floor(e->at.x + e->pic.x * sx) - 1;
        const gint y = floor(e->at.y + e->pic.y * sy) - 1;

        wlr_scene_node_set_position(&e->node->node, x, y);
        wlr_scene_buffer_set_dest_size(e->node,
            ceil(e->at.x + (e->pic.x + e->pic.width) * sx) + 1 - x,
            ceil(e->at.y + (e->pic.y + e->pic.height) * sy) + 1 - y);
        wlr_scene_buffer_set_buffer_with_damage(e->node, pixel(), NULL);
        return TRUE;
    }
    /* a pixel more for rounding and for smooth edges */
    left = ceil(left) + 2;
    up = ceil(up) + 2;
    wlr_scene_node_set_position(&e->node->node, e->x + e->pic.x - left,
                                e->y + e->pic.y - up);
    wlr_scene_buffer_set_dest_size(e->node,
                                   e->pic.width + left + ceil(right) + 2,
                                   e->pic.height + up + ceil(down) + 2);
    wlr_scene_buffer_set_buffer_with_damage(e->node, pixel(), NULL);
    return TRUE;
}

/*! Whether the output shows any of where e is, or was. */
static gboolean effect_on(const Effect *e, struct wlr_scene_output *so)
{
    const struct wlr_box n = {
        e->node->node.x, e->node->node.y,
        e->node->dst_width, e->node->dst_height
    };
    struct wlr_box o = { so->x, so->y, 0, 0 }, w = { 0, 0, 0, 0 }, both;

    wlr_output_effective_resolution(so->output, &o.width, &o.height);
    if (e->canvas) {
        w.x = e->canvas->tree->node.x;
        w.y = e->canvas->tree->node.y;
        w.width = e->canvas->width;
        w.height = e->canvas->height;
    }
    return wlr_box_intersection(&both, &n, &o) ||
        wlr_box_intersection(&both, &w, &o);
}

static void corners_ready(WlrCanvas *c)
{
    /* its colours and pictures may be new */
    if (c->corners && c->shown)
        each_leaf(&c->tree->node, 0, 0, NULL, leaf_solid,
                  GINT_TO_POINTER(TRUE));
}

void lw_effects_before(struct wlr_scene_output *so)
{
    const gint64 now = g_get_monotonic_time();
    gfloat none = 0;
    GList *it, *next;

    memset(copied, 0, sizeof(copied));
    if (ripple_id) {
        /* it goes on where it was, at any speed and after a pause */
        ripple_phase = fmod(ripple_phase + ripple_speed *
                            MIN((now - ripple_last) / 1e6, 0.1),
                            RIPPLE_AGAIN);
        ripple_last = now;
    }
    if (corner_radius) lw_canvas_each(corners_ready);
    /* first, as those of clients are in the pictures of their windows */
    for (it = fades; it; it = next) {
        next = g_list_next(it);
        if (!fade_step(it->data, so, now)) fade_free(it->data);
    }
    for (it = effects; it; it = next) {
        Effect *e = it->data;

        next = g_list_next(it);
        if (!effect_on(e, so)) {
            /* the wind took it, or nobody sees it end */
            if ((now - e->last) / 1e6 > dust_time + 1) effect_free(e);
        } else if (!effect_step(e, so, now))
            effect_free(e);
        else if (e->canvas)
            each_leaf(&e->canvas->tree->node, 0, 0, NULL, leaf_fade, &none);
    }
    damage_glass(so);
}

void lw_effects_after(struct wlr_scene_output *so)
{
    GList *it;
    gint i;

    for (i = (gint)(hidden ? hidden->len : 0) - 1; i >= 0; --i) {
        const Hidden *h = &g_array_index(hidden, Hidden, i);

        if (h->node->type == WLR_SCENE_NODE_RECT)
            wlr_scene_rect_set_color(wlr_scene_rect_from_node(h->node),
                                     h->color);
        else
            wlr_scene_buffer_set_opacity(wlr_scene_buffer_from_node(h->node),
                                         h->opacity);
    }
    if (hidden) g_array_set_size(hidden, 0);
    for (it = fades; it; it = g_list_next(it)) {
        Fade *f = it->data;

        if (!f->slid) continue;
        wlr_scene_node_set_position(&f->tree->node, f->tree->node.x,
                                    f->tree->node.y + f->slid);
        f->slid = 0;
    }
    for (it = effects; it; it = g_list_next(it))
        if (effect_on(it->data, so)) {
            wlr_output_schedule_frame(so->output);
            break;
        }
}

void lw_effects_startup(struct wlr_renderer *r, struct wlr_allocator *a)
{
    renderer = r;
    allocator = a;
    iterations = 0;
    silk = dust_time = 0;
    if (!wlr_renderer_is_gles2(r)) return;
    hidden = g_array_new(FALSE, FALSE, sizeof(Hidden));
    effects_on = TRUE;
    read_settings();
    ripple_update();
    watch_settings();
}

void lw_effects_shutdown(void)
{
    /* their pictures are the renderer's */
    while (effects) effect_free(effects->data);
    while (fades) fade_free(fades->data);
    if (effects_on) lw_canvas_each(lw_undress);
    effects_on = FALSE;
    if (reload_id) g_source_remove(reload_id);
    reload_id = 0;
    ripple = 0;
    ripple_update();
    g_clear_object(&monitor);
    g_clear_pointer(&shadows, g_hash_table_destroy);
    iterations = 0;
    silk = dust_time = 0;
    if (hidden) g_array_free(hidden, TRUE);
    hidden = NULL;
}

#else /* !HAVE_GLES2 */

void lw_effects_startup(struct wlr_renderer *r, struct wlr_allocator *a) {}
void lw_effects_shutdown(void) {}
void lw_effects_before(struct wlr_scene_output *so) {}
void lw_effects_after(struct wlr_scene_output *so) {}
void lw_dress(WlrCanvas *c) {}
void lw_dress_client(WlrSurface *s) {}
void lw_undress(WlrCanvas *c) {}
void lw_glass_popup(struct wlr_scene_tree *tree, WlrGlass **glass, gint width,
                    gint height) {}
gboolean lw_canvas_set_effects(ObCanvasId c, const Rect *body, gint radius)
{
    return FALSE;
}
void lw_silk_moved(WlrCanvas *c, gint from_x, gint from_y) {}
void lw_silk_stop(WlrCanvas *c) {}
void lw_dust_closing(WlrSurface *s) {}
void lw_fade_in(struct wlr_scene_tree *tree, gconstpointer who,
                const gchar *app) {}
void lw_fade_out(struct wlr_scene_tree *tree, gconstpointer who,
                 const gchar *app) {}
void lw_dust_cut(WlrCanvas *c) {}
void lw_fly_hiding(WlrCanvas *c) {}
void lw_fly_showing(WlrCanvas *c) {}
void lw_size_changing(WlrCanvas *c) {}
void lw_size_changed(WlrCanvas *c) {}

#endif
