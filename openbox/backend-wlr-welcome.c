/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-welcome.c for the Lumen window manager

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

/* From the login screen to the desktop without a black screen in between:
   the monitors come on with the login screen's picture, which fades away
   once the wallpaper is there under it.

   LUMEN_LOGIN_PICTURE has the picture, a PNG, or several with colons between
   them: each monitor gets the one that is for its connector, as in
   DP-1=/a.png, or else the one whose shape is the most like its own, as the
   login screen may have one for those on their side. Without it there is none
   of this.

   In a session that starts locked it shows until it is unlocked. */

#include "backend-wlr-int.h"

#include <cairo.h>
#include <math.h>
#include <string.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>

/* ms it waits for the wallpapers, as there may be none */
#define PATIENCE 4000
/* ms it takes to go */
#define FADE 500
/* ms after which it is gone, if no monitor draws */
#define STALLED (FADE + 1000)
/* its opacity as it starts to go: not what it had */
#define SEEN_THROUGH 0.99

typedef struct {
    gchar *output;                      /* the connector it is for, or NULL */
    struct wlr_buffer *buffer;
} Picture;

typedef struct {
    const struct wlr_output *output;    /* only to tell them apart */
    struct wlr_scene_buffer *node;
} Cover;

static struct wlr_scene_tree *tree;     /* NULL: there is nothing to do */
static GSList *pictures;                /* Picture */
static GSList *covers;                  /* Cover */
static struct wl_event_source *timer;
static gboolean fading;
static gboolean waited;                 /* PATIENCE is over */
static gboolean held;                   /* until it is unlocked */
static guint32 since;                   /* its first frame; 0 before it */

static struct wlr_buffer *load(const gchar *path)
{
    cairo_surface_t *png = cairo_image_surface_create_from_png(path), *s;
    struct wlr_buffer *b = NULL;
    cairo_t *cr;
    ObImage img;

    if (cairo_surface_status(png) != CAIRO_STATUS_SUCCESS) {
        g_message("Could not read the login picture %s: %s", path,
                  cairo_status_to_string(cairo_surface_status(png)));
        cairo_surface_destroy(png);
        return NULL;
    }
    img.width = cairo_image_surface_get_width(png);
    img.height = cairo_image_surface_get_height(png);
    /* whatever the file has, in the one format the scene takes; nothing under
       it is to be seen through it */
    s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, img.width, img.height);
    cr = cairo_create(s);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_source_surface(cr, png, 0, 0);
    cairo_paint(cr);
    if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
        cairo_surface_flush(s);
        img.data = (const guint32*)cairo_image_surface_get_data(s);
        img.stride = cairo_image_surface_get_stride(s);
        b = lw_image_buffer(&img);
    }
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    cairo_surface_destroy(png);
    return b;
}

static bool takes_no_input(struct wlr_scene_buffer *b, double *x, double *y)
{
    return false;
}

static void picture_free(gpointer data)
{
    Picture *p = data;

    wlr_buffer_drop(p->buffer);
    g_free(p->output);
    g_free(p);
}

static void end(void)
{
    if (!tree) return;
    wlr_scene_node_destroy(&tree->node);
    tree = NULL;
    g_slist_free_full(covers, g_free);
    covers = NULL;
    g_slist_free_full(pictures, picture_free);
    pictures = NULL;
    wl_event_source_remove(timer);
    timer = NULL;
}

static void set_opacity(gfloat opacity)
{
    GSList *it;

    for (it = covers; it; it = g_slist_next(it))
        wlr_scene_buffer_set_opacity(((Cover*)it->data)->node, opacity);
}

static void go(void)
{
    if (fading) return;
    fading = TRUE;
    since = 0;
    /* something to draw, for lw_welcome_frame() to come */
    set_opacity(SEEN_THROUGH);
    wl_event_source_timer_update(timer, STALLED);
}

static int timed_out(void *data)
{
    waited = TRUE;
    if (held) return 0;
    if (fading) end();
    else go();
    return 0;
}

void lw_welcome_frame(void)
{
    const guint32 now = lw_now();
    gfloat left;

    if (!tree || !fading) return;
    if (!since) since = now;
    if (now - since >= FADE) {
        end();
        return;
    }
    /* slow at both ends; another one each time, as the next frame only comes
       if there was something to draw in this one */
    left = 1 - (gfloat)(now - since) / FADE;
    set_opacity(SEEN_THROUGH * left * left * (3 - 2 * left));
}

void lw_welcome_wallpaper(void)
{
    if (tree && covers && !held && lw_layers_wallpapers()) go();
}

void lw_welcome_cover(struct wlr_scene_tree *over)
{
    if (!tree) return;
    wlr_scene_node_reparent(&tree->node, over);
    held = TRUE;
}

void lw_welcome_uncover(void)
{
    if (!tree || !held) return;
    wlr_scene_node_reparent(&tree->node, &lw_scene->tree);
    held = FALSE;
    /* windows have the keyboard already */
    if (waited) go();
    else lw_welcome_wallpaper();
}

static Cover *cover(const struct wlr_output *output)
{
    GSList *it;

    for (it = covers; it; it = g_slist_next(it))
        if (((Cover*)it->data)->output == output) return it->data;
    return NULL;
}

void lw_welcome_forget(const struct wlr_output *output)
{
    Cover *c = tree ? cover(output) : NULL;

    if (!c) return;
    wlr_scene_node_destroy(&c->node->node);
    covers = g_slist_remove(covers, c);
    g_free(c);
}

void lw_welcome_place(struct wlr_output *output, const Rect *area)
{
    const gdouble shape = (gdouble)area->width / area->height;
    struct wlr_scene_output *so;
    struct wlr_buffer *best = NULL;
    struct wlr_fbox part;
    gdouble off = 0;
    GSList *it;
    Cover *c;

    /* one that comes while it fades is too late */
    if (!tree || (!(c = cover(output)) && fading)) return;
    /* one that is on is drawn as it changes, and has to look there already */
    if ((so = wlr_scene_get_scene_output(lw_scene, output)))
        wlr_scene_output_set_position(so, area->x, area->y);
    for (it = pictures; it; it = g_slist_next(it)) {
        const Picture *p = it->data;
        const gdouble d =
            fabs(log(shape * p->buffer->height / p->buffer->width));

        if (!g_strcmp0(p->output, output->name)) {
            best = p->buffer;
            break;
        }
        if (best && d >= off) continue;
        best = p->buffer;
        off = d;
    }
    if (!c) {
        c = g_new0(Cover, 1);
        c->output = output;
        c->node = wlr_scene_buffer_create(tree, best);
        c->node->point_accepts_input = takes_no_input;
        covers = g_slist_prepend(covers, c);
    } else if (c->node->buffer != best)
        wlr_scene_buffer_set_buffer(c->node, best);

    /* it fills the monitor, and what is too much on two sides is cut off */
    part.width = MIN(best->width, best->height * shape);
    part.height = MIN(best->height, best->width / shape);
    part.x = (best->width - part.width) / 2;
    part.y = (best->height - part.height) / 2;
    wlr_scene_buffer_set_source_box(c->node, &part);
    wlr_scene_buffer_set_dest_size(c->node, area->width, area->height);
    wlr_scene_node_set_position(&c->node->node, area->x, area->y);
}

void lw_welcome_startup(void)
{
    const gchar *paths = g_getenv("LUMEN_LOGIN_PICTURE");
    gchar **path;
    gint i;

    if (!paths) return;
    path = g_strsplit(paths, ":", -1);
    /* not for a Lumen started from this one, nor for it when it restarts */
    g_unsetenv("LUMEN_LOGIN_PICTURE");
    for (i = 0; path[i]; ++i) {
        /* a path starts with a slash, and no connector has one */
        const gchar *file = strchr(path[i], '/');
        struct wlr_buffer *b = file ? load(file) : NULL;
        Picture *p;

        if (!b) continue;
        p = g_new0(Picture, 1);
        p->buffer = b;
        if (file > path[i] + 1 && file[-1] == '=')
            p->output = g_strndup(path[i], file - path[i] - 1);
        pictures = g_slist_append(pictures, p);
    }
    g_strfreev(path);
    if (!pictures) return;

    fading = held = waited = FALSE;
    tree = wlr_scene_tree_create(&lw_scene->tree);
    timer = wl_event_loop_add_timer(wl_display_get_event_loop(lw_display),
                                    timed_out, NULL);
    wl_event_source_timer_update(timer, PATIENCE);
}

void lw_welcome_shutdown(void)
{
    end();
}
