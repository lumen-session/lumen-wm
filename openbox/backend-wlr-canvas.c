/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-canvas.c for the Lumen window manager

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

/* Canvases as scene trees. A canvas is placed like an X window: x, y is
   the outside corner of its border, and what it shows (and its children,
   and a decoration's client) sits inside the border. */

#include "backend-wlr-int.h"

#include <string.h>
#include <drm_fourcc.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xdg_shell.h>
#ifdef USE_XWAYLAND
#include <wlr/xwayland.h>
#endif

/* a picture the core drew, as a buffer the scene can show */

typedef struct {
    struct wlr_buffer base;
    guint8 *data;
    gsize stride;
} ImageBuffer;

static void image_destroy(struct wlr_buffer *b)
{
    ImageBuffer *ib = wl_container_of(b, ib, base);

    g_free(ib->data);
    g_free(ib);
}

static bool image_begin_access(struct wlr_buffer *b, uint32_t flags,
                               void **data, uint32_t *format, size_t *stride)
{
    ImageBuffer *ib = wl_container_of(b, ib, base);

    if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) return false;
    *data = ib->data;
    /* cairo's premultiplied ARGB32 */
    *format = DRM_FORMAT_ARGB8888;
    *stride = ib->stride;
    return true;
}

static void image_end_access(struct wlr_buffer *b)
{
}

static const struct wlr_buffer_impl image_impl = {
    .destroy = image_destroy,
    .begin_data_ptr_access = image_begin_access,
    .end_data_ptr_access = image_end_access,
};

struct wlr_buffer *lw_image_buffer(const ObImage *img)
{
    ImageBuffer *ib = g_new0(ImageBuffer, 1);
    gint y;

    wlr_buffer_init(&ib->base, &image_impl, img->width, img->height);
    ib->stride = img->width * 4;
    ib->data = g_malloc(ib->stride * img->height);
    for (y = 0; y < img->height; ++y)
        memcpy(ib->data + y * ib->stride,
               (const guint8*)img->data + y * img->stride, ib->stride);
    return &ib->base;
}

/* canvases */

static WlrCanvas *canvas(ObCanvasId c)
{
    WlrCanvas *w = (WlrCanvas*)c;

    g_assert(w && w->node.kind == WLR_NODE_CANVAS);
    return w;
}

WlrLayer lw_canvas_layer(ObCanvasLayer layer)
{
    switch (layer) {
    case OB_CANVAS_DECOR:
    case OB_CANVAS_GRIP:
    case OB_CANVAS_DIALOG:
        return WLR_LAYER_WINDOWS;
    case OB_CANVAS_PANEL:
    case OB_CANVAS_BACKDROP:
        return WLR_LAYER_PANEL;
    case OB_CANVAS_POPUP:
        return WLR_LAYER_POPUP;
    case OB_CANVAS_MENU:
        return WLR_LAYER_MENU;
    case OB_CANVAS_OVERLAY:
        return WLR_LAYER_OVERLAY;
    }
    g_assert_not_reached();
    return WLR_LAYER_OVERLAY;
}

/*! Where what it shows begins: inside its border. */
static struct wlr_scene_tree *content(WlrCanvas *c)
{
    return c->content;
}

/* the canvases alive: freeing one frees its children, as destroying an X
   window does, and the core may free those again after */
static GHashTable *alive;

static WlrCanvas *canvas_make(struct wlr_scene_tree *parent,
                              ObCanvasLayer layer, ObCanvasFlags flags)
{
    WlrCanvas *c = g_new0(WlrCanvas, 1);

    if (!alive) alive = g_hash_table_new(g_direct_hash, g_direct_equal);
    g_hash_table_add(alive, c);

    c->node.kind = WLR_NODE_CANVAS;
    c->layer = layer;
    c->flags = flags;
    c->tree = wlr_scene_tree_create(parent);
    c->tree->node.data = c;
    c->content = wlr_scene_tree_create(c->tree);
    c->content->node.data = c;
    c->width = c->height = 1;
    pixman_region32_init(&c->cut);
    c->cursor = OB_CURSOR_NONE;
    if (layer == OB_CANVAS_GRIP) {
        /* the scene finds what is under the pointer by what it shows */
        static const float clear[4] = { 0, 0, 0, 0 };

        c->fill = wlr_scene_rect_create(c->content, 1, 1, clear);
        c->fill->node.data = c;
    }
    /* like an X window, it shows once it is asked to */
    wlr_scene_node_set_enabled(&c->tree->node, FALSE);
    return c;
}

ObCanvasId lw_canvas_new(ObCanvasLayer layer, ObSurfaceId owner,
                          ObCanvasFlags flags)
{
    WlrCanvas *c;

    /* a client's frame hears the pointer come and go, as on X11 */
    if (layer == OB_CANVAS_DECOR) flags |= OB_CANVAS_INPUT_CROSSING;
    c = canvas_make(lw_layers[lw_canvas_layer(layer)], layer, flags);

    /* a dialog's id is its canvas, not its surface */
    if (owner)
        c->owner = lw_surface_lookup(owner);
    if (layer == OB_CANVAS_DIALOG)
        c->dialog = lw_surface_new_dialog(c);
    /* what it is behind of may be there already */
    if (layer == OB_CANVAS_BACKDROP)
        wlr_scene_node_lower_to_bottom(&c->tree->node);
    return (ObCanvasId)c;
}

ObCanvasId lw_canvas_new_child(ObCanvasId parent, ObCanvasFlags flags)
{
    WlrCanvas *p = canvas(parent);
    WlrCanvas *c = canvas_make(content(p), p->layer, flags);

    c->parent = p;
    p->children = g_slist_append(p->children, c);
    return (ObCanvasId)c;
}

gboolean lw_canvas_alive(guintptr c)
{
    return c && alive && g_hash_table_contains(alive, (gpointer)c);
}

void lw_canvas_each(void (*f)(WlrCanvas *c))
{
    GHashTableIter it;
    gpointer c;

    if (!alive) return;
    g_hash_table_iter_init(&it, alive);
    while (g_hash_table_iter_next(&it, &c, NULL)) f(c);
}

void lw_canvas_free(ObCanvasId id)
{
    WlrCanvas *c;

    if (!lw_canvas_alive(id)) return;
    c = canvas(id);
    /* first, while the core can still ask about it */
    if (c->dialog) lw_surface_free_dialog(c->dialog);
    c->dialog = NULL;
    /* a popup may go without being hidden first */
    if (!c->owner) lw_fly_hiding(c);
    lw_silk_stop(c);
    lw_undress(c);
    g_hash_table_remove(alive, c);

    while (c->children)
        lw_canvas_free((ObCanvasId)c->children->data);
    if (c->parent)
        c->parent->children = g_slist_remove(c->parent->children, c);
    lw_input_forget(id);
    /* a client still inside a decoration being freed is moved out first by
       surface_unframe(); destroying the tree destroys what is left */
    wlr_scene_node_destroy(&c->tree->node);
    if (c->image) wlr_buffer_drop(c->image);
    pixman_region32_fini(&c->cut);
    if (c->input) g_array_free(c->input, TRUE);
    g_free(c->title);
    c->node.kind = 0;
    g_free(c);
}

gboolean lw_canvas_has_alpha(ObCanvasId c)
{
    /* everything composites */
    return !!(canvas(c)->flags & OB_CANVAS_ALPHA);
}

static void color_of(guint32 argb, float color[4])
{
    gfloat a = ((argb >> 24) & 0xff) / 255.0;

    /* the scene takes premultiplied colors */
    color[0] = ((argb >> 16) & 0xff) / 255.0 * a;
    color[1] = ((argb >> 8) & 0xff) / 255.0 * a;
    color[2] = (argb & 0xff) / 255.0 * a;
    color[3] = a;
}

/*! What is shown in a canvas is as opaque as its frame: the nearest canvas
  above it that was given an opacity, a dialog's being that of the frame it is
  in. */
static gfloat opacity_of(const WlrCanvas *c)
{
    while (c && !c->opacity_set)
        c = c->parent ? c->parent :
            c->dialog && c->dialog->frame != c ? c->dialog->frame : NULL;
    return c ? c->opacity : 1.0f;
}

/*! Writes only what differs, as each write draws it again; and opaque leaves
  SOLID alone, or round corners and this would take turns for ever. */
static void buffer_opacity(struct wlr_scene_buffer *b, gfloat opacity)
{
    if (opacity >= 1 ? b->opacity == 1 || b->opacity == SOLID :
        b->opacity == opacity)
        return;
    wlr_scene_buffer_set_opacity(b, opacity);
}

static void rect_color(const WlrCanvas *c, struct wlr_scene_rect *r,
                       guint32 argb)
{
    const gfloat opacity = opacity_of(c);
    float color[4];
    gint i;

    if (!r) return;
    color_of(argb, color);
    for (i = 0; i < 4; ++i) color[i] *= opacity;
    if (color[3] == 1 && r->color[3] == SOLID) color[3] = SOLID;
    wlr_scene_rect_set_color(r, color);
}

/*! Clears, in a picture, a box of it. */
static void cut_box(ImageBuffer *ib, gint x, gint y, gint w, gint h)
{
    const gint right = MIN(x + w, ib->base.width);
    const gint bottom = MIN(y + h, ib->base.height);

    x = MAX(x, 0);
    if (x >= right) return;
    for (y = MAX(y, 0); y < bottom; ++y)
        memset(ib->data + y * ib->stride + x * 4, 0, (right - x) * 4);
}

/* a canvas drawn over another, and where its outside corner is in what that
   one shows */
typedef struct {
    const WlrCanvas *k;
    gint x, y;
} Cover;

static void cover_add(GArray *covers, const WlrCanvas *k, gint dx, gint dy)
{
    const Cover v = { k, k->x - dx, k->y - dy };

    if (k->shown && ((k->picture && k->picture->node.enabled) ||
                     (k->fill && k->fill->node.enabled)))
        g_array_append_val(covers, v);
}

/*! What is drawn over a canvas's picture: its children, and what is stacked
  above it, or above a canvas it is in. */
static GArray *covers_of(const WlrCanvas *c)
{
    GArray *covers = g_array_new(FALSE, FALSE, sizeof(Cover));
    const WlrCanvas *a;
    GSList *it;
    /* where what it shows begins, in the parent reached */
    gint dx = 0, dy = 0;

    for (it = c->children; it; it = g_slist_next(it))
        cover_add(covers, it->data, 0, 0);
    for (a = c; a->parent; a = a->parent) {
        const struct wl_list *end = &a->tree->node.parent->children;
        struct wl_list *l;

        dx += a->x + a->border_width;
        dy += a->y + a->border_width;
        for (l = a->tree->node.link.next; l != end; l = l->next) {
            struct wlr_scene_node *n = wl_container_of(l, n, link);
            const WlrCanvas *k = n->data;

            /* not a client, nor what a canvas is made of */
            if (k && k->node.kind == WLR_NODE_CANVAS && &k->tree->node == n)
                cover_add(covers, k, dx, dy);
        }
    }
    return covers;
}

/*! Clears, in a picture, what a canvas over it covers with what is opaque. */
static void cut_cover(ImageBuffer *ib, const Cover *v)
{
    const WlrCanvas *k = v->k;
    const gint b = k->border_width;
    const gint w = k->width + 2 * b, h = k->height + 2 * b;
    const gint left = v->x + b, top = v->y + b;

    if (b && k->border_argb >> 24 == 0xff) {
        cut_box(ib, v->x, v->y, w, b);
        cut_box(ib, v->x, v->y + h - b, w, b);
        cut_box(ib, v->x, top, b, k->height);
        cut_box(ib, v->x + w - b, top, b, k->height);
    }
    if (k->fill && k->fill->node.enabled && k->fill_argb >> 24 == 0xff)
        cut_box(ib, left, top, k->width, k->height);
    if (k->picture && k->picture->node.enabled && k->image) {
        const ImageBuffer *over = wl_container_of(k->image, over, base);
        gint x, y;

        for (y = MAX(-top, 0);
             y < MIN(over->base.height, ib->base.height - top); ++y)
            for (x = MAX(-left, 0);
                 x < MIN(over->base.width, ib->base.width - left); ++x)
                if (((const guint32*)(over->data + y * over->stride))[x] >> 24
                    == 0xff)
                    memset(ib->data + (top + y) * ib->stride + (left + x) * 4,
                           0, 4);
    }
}

static WlrCanvas *outermost(WlrCanvas *c)
{
    while (c->parent) c = c->parent;
    return c;
}

/*! A see-through frame's decoration is one translucent layer: its parts are
  drawn over one another, so each picture is cut out under those above it. */
static void canvas_cut(WlrCanvas *c, gboolean through)
{
    const guint drawn = outermost(c)->drawn;
    const ImageBuffer *whole;
    ImageBuffer *ib;
    pixman_region32_t cut;
    GArray *covers;
    guint i;

    if (!c->picture || !c->image) return;
    covers = through ? covers_of(c) : NULL;
    pixman_region32_init(&cut);
    for (i = 0; covers && i < covers->len; ++i) {
        const Cover *v = &g_array_index(covers, Cover, i);
        const gint b = v->k->border_width;

        pixman_region32_union_rect(&cut, &cut, v->x, v->y,
                                   v->k->width + 2 * b,
                                   v->k->height + 2 * b);
    }
    pixman_region32_intersect_rect(&cut, &cut, 0, 0, c->image->width,
                                   c->image->height);
    if (pixman_region32_equal(&cut, &c->cut) &&
        (c->cut_at == drawn || !pixman_region32_not_empty(&cut)))
        goto out;
    pixman_region32_copy(&c->cut, &cut);
    c->cut_at = drawn;
    if (!pixman_region32_not_empty(&cut)) {
        wlr_scene_buffer_set_buffer(c->picture, c->image);
        goto out;
    }

    whole = wl_container_of(c->image, whole, base);
    ib = g_new0(ImageBuffer, 1);
    wlr_buffer_init(&ib->base, &image_impl, c->image->width,
                    c->image->height);
    ib->stride = whole->stride;
    ib->data = g_malloc(ib->stride * ib->base.height);
    memcpy(ib->data, whole->data, ib->stride * ib->base.height);
    for (i = 0; i < covers->len; ++i)
        cut_cover(ib, &g_array_index(covers, Cover, i));
    wlr_scene_buffer_set_buffer(c->picture, &ib->base);
    wlr_buffer_drop(&ib->base);
out:
    pixman_region32_fini(&cut);
    if (covers) g_array_free(covers, TRUE);
}

/*! Whether what a canvas fills in for a client, a child of it does too. */
static gboolean filled_over(const WlrCanvas *c)
{
    GSList *it;

    for (it = c->children; it; it = g_slist_next(it)) {
        const WlrCanvas *k = it->data;

        if (k->shown && k->beside[0]) return TRUE;
    }
    return FALSE;
}

/*! The pictures and fills of a canvas and of those in it. */
static void canvas_opacity(WlrCanvas *c)
{
    GSList *it;
    gint i;

    if (c->picture) buffer_opacity(c->picture, opacity_of(c));
    rect_color(c, c->fill, c->fill_argb);
    /* one layer of these too */
    for (i = 0; i < 2; ++i)
        rect_color(c, c->beside[i], opacity_of(c) < 1 && filled_over(c) ?
                   0 : c->fill_argb);
    for (i = 0; i < 4; ++i) rect_color(c, c->border[i], c->border_argb);
    for (it = c->children; it; it = g_slist_next(it))
        canvas_opacity(it->data);
    canvas_cut(c, opacity_of(c) < 1);
}

/*! The buffers of a client's surface and of its subsurfaces; a popup, and
  what is in it, has a root of its own. */
static void surface_opacity(struct wlr_scene_node *n,
                            const struct wlr_surface *main, gfloat opacity)
{
    if (n->type == WLR_SCENE_NODE_TREE) {
        struct wlr_scene_node *child;

        wl_list_for_each(child, &wlr_scene_tree_from_node(n)->children, link)
            surface_opacity(child, main, opacity);
    } else if (n->type == WLR_SCENE_NODE_BUFFER) {
        struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(n);
        struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);

        if (s && wlr_surface_get_root_surface(s->surface) == main)
            buffer_opacity(b, opacity);
    }
}

/* Each commit, wlroots' scene makes a surface's buffer opaque again, and
   hides what is under it before anything of ours can say otherwise: those
   clients would be told they left the screen, and then that they are back. */

typedef struct {
    WlrSurface *s;
    struct wlr_surface *surface;
    struct wl_listener before, after, sub, destroy;
} Watch;

static struct wlr_scene_buffer *buffer_of(struct wlr_scene_node *n,
                                          const struct wlr_surface *surface)
{
    if (n->type == WLR_SCENE_NODE_TREE) {
        struct wlr_scene_node *child;

        wl_list_for_each(child, &wlr_scene_tree_from_node(n)->children, link) {
            struct wlr_scene_buffer *b = buffer_of(child, surface);

            if (b) return b;
        }
    } else if (n->type == WLR_SCENE_NODE_BUFFER) {
        struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(n);
        struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);

        if (s && s->surface == surface) return b;
    }
    return NULL;
}

/*! Before the scene hears of a commit: as far as it can tell, nothing of a
  see-through surface is opaque. It finds out again what the new buffer is. */
static void watch_before(struct wl_listener *l, void *data)
{
    Watch *w = wl_container_of(l, w, before);
    struct wlr_scene_buffer *b;

    if (!w->s->tree || !w->s->frame || opacity_of(w->s->frame) >= 1) return;
    pixman_region32_clear(&w->surface->opaque_region);
    if ((b = buffer_of(&w->s->tree->node, w->surface)))
        b->buffer_is_opaque = false;
}

/*! After it has: see-through again, at once. */
static void watch_after(struct wl_listener *l, void *data)
{
    Watch *w = wl_container_of(l, w, after);

    if (w->s->frame) lw_frame_apply_opacity(w->s->frame);
}

static void watch_free(Watch *w)
{
    wl_list_remove(&w->before.link);
    wl_list_remove(&w->after.link);
    wl_list_remove(&w->sub.link);
    wl_list_remove(&w->destroy.link);
    w->s->watches = g_slist_remove(w->s->watches, w);
    g_free(w);
}

static void watch_destroyed(struct wl_listener *l, void *data)
{
    Watch *w = wl_container_of(l, w, destroy);

    watch_free(w);
}

static void watch_sub(struct wl_listener *l, void *data)
{
    Watch *w = wl_container_of(l, w, sub);
    struct wlr_subsurface *sub = data;

    lw_commits_watch(w->s, sub->surface);
}

void lw_commits_watch(WlrSurface *s, struct wlr_surface *surface)
{
    Watch *w = g_new0(Watch, 1);
    struct wlr_subsurface *sub;

    w->s = s;
    w->surface = surface;
    s->watches = g_slist_prepend(s->watches, w);
    /* first of all, so before the scene's */
    w->before.notify = watch_before;
    wl_list_insert(&surface->events.commit.listener_list, &w->before.link);
    /* last, so after it */
    w->after.notify = watch_after;
    wl_signal_add(&surface->events.commit, &w->after);
    w->sub.notify = watch_sub;
    wl_signal_add(&surface->events.new_subsurface, &w->sub);
    w->destroy.notify = watch_destroyed;
    wl_signal_add(&surface->events.destroy, &w->destroy);

    wl_list_for_each(sub, &surface->current.subsurfaces_below, current.link)
        lw_commits_watch(s, sub->surface);
    wl_list_for_each(sub, &surface->current.subsurfaces_above, current.link)
        lw_commits_watch(s, sub->surface);
}

void lw_commits_unwatch(WlrSurface *s)
{
    while (s->watches) watch_free(s->watches->data);
}

void lw_frame_apply_opacity(WlrCanvas *frame)
{
    WlrSurface *s = frame->owner;

    canvas_opacity(frame);
    if (!s || s->frame != frame) return;
    if (s->dialog)
        canvas_opacity(s->dialog);
    else if (s->tree) {
        struct wlr_surface *main = s->toplevel ? s->toplevel->base->surface :
#ifdef USE_XWAYLAND
            s->xw ? s->xw->surface :
#endif
            NULL;

        if (main)
            surface_opacity(&s->tree->node, main, opacity_of(frame));
    }
}

/*! Leaves what fills in for a client only where the client isn't. */
static void place_beside(WlrCanvas *c)
{
    WlrCanvas *f = c->parent;
    WlrSurface *s;
    struct wlr_box client = { 0, 0, 0, 0 };
    gint w, h;

    if (!c->beside[0]) return;
    /* the frame, whose client it is */
    while (f && f->parent) f = f->parent;
    if (f && (s = f->owner) && s->frame == f) {
        if (s->xw) {
            /* it is told its size at once, and nobody says when it drew */
            client.width = s->width;
            client.height = s->height;
        } else if (s->dialog) {
            /* Lumen draws it itself, all of it */
            client.width = s->dialog->width;
            client.height = s->dialog->height;
        } else if (!lw_surface_visible_box(s, &client))
            client.width = client.height = 0;
    }
    w = CLAMP(client.width, 0, c->width);
    h = CLAMP(client.height, 0, c->height);
    wlr_scene_rect_set_size(c->beside[0], c->width - w, c->height);
    wlr_scene_node_set_position(&c->beside[0]->node, w, 0);
    wlr_scene_node_set_enabled(&c->beside[0]->node, w < c->width);
    wlr_scene_rect_set_size(c->beside[1], w, c->height - h);
    wlr_scene_node_set_position(&c->beside[1]->node, 0, h);
    wlr_scene_node_set_enabled(&c->beside[1]->node, w && h < c->height);
}

void lw_canvas_client_sized(WlrCanvas *frame)
{
    GSList *it;

    for (it = frame->children; it; it = g_slist_next(it)) {
        WlrCanvas *c = it->data;

        if (!(c->flags & OB_CANVAS_UNDER_CLIENT)) continue;
        place_beside(c);
        lw_canvas_client_sized(c);
    }
}

static void place_border(WlrCanvas *c)
{
    gint b = c->border_width;
    gint w = c->width + 2 * b, h = c->height + 2 * b;
    float color[4];
    gint i;

    if (!b) {
        for (i = 0; i < 4; ++i)
            if (c->border[i]) {
                wlr_scene_node_destroy(&c->border[i]->node);
                c->border[i] = NULL;
            }
        wlr_scene_node_set_position(&c->content->node, 0, 0);
        return;
    }

    color_of(c->border_argb, color);
    for (i = 0; i < 4; ++i) {
        if (!c->border[i]) {
            c->border[i] = wlr_scene_rect_create(c->tree, 1, 1, color);
            c->border[i]->node.data = c;
            /* below what it shows */
            wlr_scene_node_lower_to_bottom(&c->border[i]->node);
        }
        rect_color(c, c->border[i], c->border_argb);
    }
    /* top, bottom, left, right */
    wlr_scene_rect_set_size(c->border[0], w, b);
    wlr_scene_node_set_position(&c->border[0]->node, 0, 0);
    wlr_scene_rect_set_size(c->border[1], w, b);
    wlr_scene_node_set_position(&c->border[1]->node, 0, h - b);
    wlr_scene_rect_set_size(c->border[2], b, h - 2 * b);
    wlr_scene_node_set_position(&c->border[2]->node, 0, b);
    wlr_scene_rect_set_size(c->border[3], b, h - 2 * b);
    wlr_scene_node_set_position(&c->border[3]->node, w - b, b);
    wlr_scene_node_set_position(&c->content->node, b, b);
}

void lw_canvas_place(ObCanvasId id, const Rect *outer, const Rect *inner)
{
    WlrCanvas *c = canvas(id);

    if (outer) {
        const gint x = c->x, y = c->y;
        const gboolean same = c->width == MAX(outer->width, 1) &&
            c->height == MAX(outer->height, 1);

        if (!same) lw_size_changing(c);
        lw_canvas_move(id, outer->x, outer->y);
        lw_canvas_resize(id, outer->width, outer->height);
        if (!same)
            lw_size_changed(c);
        else if (x != c->x || y != c->y)
            lw_silk_moved(c, x, y);
    }
    if (inner && c->owner && c->owner->frame == c) {
        c->owner->x = inner->x;
        c->owner->y = inner->y;
        lw_surface_configure((ObSurfaceId)c->owner, NULL);
    }
}

void lw_canvas_move(ObCanvasId id, gint x, gint y)
{
    WlrCanvas *c = canvas(id);

    c->x = x;
    c->y = y;
    wlr_scene_node_set_position(&c->tree->node, x, y);
    /* its shadow stays on its monitor */
    if (c->shadow) lw_dress(c);
    lw_pointer_refresh(0);
}

void lw_canvas_resize(ObCanvasId id, gint width, gint height)
{
    WlrCanvas *c = canvas(id);

    /* the parts of a frame are resized before it is */
    if (c->parent && c->shown &&
        (c->width != MAX(width, 1) || c->height != MAX(height, 1)))
        lw_size_changing(c);
    c->width = MAX(width, 1);
    c->height = MAX(height, 1);
    if (c->fill)
        wlr_scene_rect_set_size(c->fill, c->width, c->height);
    place_beside(c);
    place_border(c);
    lw_dress(c);
    lw_pointer_refresh(0);
}

void lw_canvas_show(ObCanvasId id, gboolean show)
{
    WlrCanvas *c;

    /* a menu entry hides the icon it does not have */
    if (!id) return;
    c = canvas(id);
    if (show && !c->shown) lw_dust_cut(c);
    if (show) lw_fly_showing(c);
    else lw_fly_hiding(c);
    c->shown = show;
    wlr_scene_node_set_enabled(&c->tree->node, show);
    lw_pointer_refresh(0);
}

void lw_canvas_present(ObCanvasId id, const ObImage *img, const Rect *damage)
{
    WlrCanvas *c = canvas(id);
    struct wlr_buffer *b;

    if (c->flags & OB_CANVAS_INVISIBLE) return;
    if (c->fill)
        wlr_scene_node_set_enabled(&c->fill->node, FALSE);
    b = lw_image_buffer(img);
    if (!c->picture) {
        c->picture = wlr_scene_buffer_create(content(c), b);
        c->picture->node.data = c;
        /* above the fill, below the children */
        wlr_scene_node_lower_to_bottom(&c->picture->node);
        if (c->fill)
            wlr_scene_node_lower_to_bottom(&c->fill->node);
        /* a frame's is set before its parts are painted */
        buffer_opacity(c->picture, opacity_of(c));
    } else if (damage) {
        pixman_region32_t region;

        pixman_region32_init_rect(&region, damage->x, damage->y,
                                  damage->width, damage->height);
        wlr_scene_buffer_set_buffer_with_damage(c->picture, b, &region);
        pixman_region32_fini(&region);
    } else
        wlr_scene_buffer_set_buffer(c->picture, b);
    wlr_scene_node_set_enabled(&c->picture->node, TRUE);
    /* kept, to be cut */
    if (c->image) wlr_buffer_drop(c->image);
    c->image = b;
    pixman_region32_clear(&c->cut);
    ++outermost(c)->drawn;
}

void lw_canvas_fill(ObCanvasId id, guint32 argb)
{
    WlrCanvas *c = canvas(id);
    float color[4];

    if (c->flags & OB_CANVAS_INVISIBLE) return;
    if (c->picture)
        wlr_scene_node_set_enabled(&c->picture->node, FALSE);
    color_of(argb, color);
    c->fill_argb = argb;
    ++outermost(c)->drawn;
    if (c->flags & OB_CANVAS_UNDER_CLIENT) {
        gint i;

        for (i = 0; i < 2; ++i)
            if (!c->beside[i]) {
                c->beside[i] = wlr_scene_rect_create(content(c), 0, 0, color);
                c->beside[i]->node.data = c;
                wlr_scene_node_lower_to_bottom(&c->beside[i]->node);
            }
        for (i = 0; i < 2; ++i) rect_color(c, c->beside[i], argb);
        place_beside(c);
        return;
    }
    if (!c->fill) {
        c->fill = wlr_scene_rect_create(content(c), c->width, c->height,
                                        color);
        c->fill->node.data = c;
        wlr_scene_node_lower_to_bottom(&c->fill->node);
    }
    rect_color(c, c->fill, argb);
    wlr_scene_node_set_enabled(&c->fill->node, TRUE);
}

void lw_canvas_set_border(ObCanvasId id, gint width, guint32 argb)
{
    WlrCanvas *c = canvas(id);

    c->border_width = MAX(width, 0);
    c->border_argb = argb;
    place_border(c);
    lw_dress(c);
}

void lw_canvas_set_edge(ObCanvasId id, gint width, guint32 argb)
{
    WlrCanvas *c = canvas(id);

    /* the corners are drawn again with what the core paints of it */
    c->edge_width = MAX(width, 0);
    c->edge_argb = argb;
}

void lw_canvas_set_outline(ObCanvasId c, const ObImage *mask)
{
    /* every canvas can show transparency here, so the core draws its
       outline into the picture instead (OB_CANVAS_ALPHA) */
}

void lw_canvas_set_input(ObCanvasId id, const Rect *rects, guint n)
{
    WlrCanvas *c = canvas(id);

    if (c->input) g_array_free(c->input, TRUE);
    c->input = NULL;
    if (rects) {
        c->input = g_array_sized_new(FALSE, FALSE, sizeof(Rect), n);
        g_array_append_vals(c->input, rects, n);
    }
    lw_pointer_refresh(0);
}

gboolean lw_canvas_accepts(WlrCanvas *c, gint x, gint y)
{
    guint i;

    if (!c->input) return TRUE;
    for (i = 0; i < c->input->len; ++i) {
        const Rect *r = &g_array_index(c->input, Rect, i);
        if (RECT_CONTAINS(*r, x, y)) return TRUE;
    }
    return FALSE;
}

void lw_canvas_layout_pos(WlrCanvas *c, gint *x, gint *y)
{
    int lx, ly;

    wlr_scene_node_coords(&c->content->node, &lx, &ly);
    *x = lx;
    *y = ly;
}

void lw_canvas_set_strut(ObCanvasId c, const StrutPartial *strut)
{
    /* the core reserves room for its own shelf and dock itself; other
       clients' panels come through layer-shell */
}

void lw_canvas_set_shape(ObCanvasId c, const Rect *inner, gboolean bounding,
                          gboolean input, const Rect *rects, guint n)
{
    /* Wayland clients are rectangles that draw their own transparency */
}

void lw_canvas_set_opacity(ObCanvasId id, gboolean set, guint32 opacity)
{
    WlrCanvas *c = canvas(id);

    c->opacity_set = set;
    c->opacity = set ? (gdouble)opacity / 0xffffffffu : 1.0;
    lw_frame_apply_opacity(c);
}

void lw_canvas_set_glass(ObCanvasId id, gboolean glass)
{
    WlrCanvas *c = canvas(id);

    if (c->glass_window == glass) return;
    c->glass_window = glass;
    lw_dress(c);
}

/* dialogs */

void lw_dialog_set_title(ObCanvasId id, const gchar *title)
{
    WlrCanvas *c = canvas(id);

    g_free(c->title);
    c->title = g_strdup(title);
}

void lw_dialog_set_size(ObCanvasId id, gint width, gint height,
                         gboolean managed)
{
    WlrCanvas *c = canvas(id);

    c->dialog_width = width;
    c->dialog_height = height;
    if (managed) {
        ObConfigureRequest req;

        /* ask the core for the size, as a client would */
        memset(&req, 0, sizeof(req));
        req.fields = OB_CONFIGURE_WIDTH | OB_CONFIGURE_HEIGHT;
        req.want.width = width;
        req.want.height = height;
        lw_begin(0);
        lw_events->request_configure(id, &req);
        lw_end();
    } else
        lw_canvas_resize(id, width, height);
}

void lw_dialog_set_parent(ObCanvasId id, ObSurfaceId parent,
                           ObSurfaceId group, gboolean modal)
{
    WlrCanvas *c = canvas(id);

    c->dialog_parent = parent;
    c->dialog_modal = modal;
}
