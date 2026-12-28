/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-xwayland.c for the Lumen window manager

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

/* X11 clients through Xwayland. wlroots' own X window manager speaks X to
   them; here they become surfaces the core manages like xdg toplevels,
   reading what they say about themselves from the properties the xwm
   keeps. Override-redirect windows (menus, tooltips) aren't managed: they
   show where they ask, above the windows. Xwayland starts the first time
   an X11 client connects. */

#include "backend-wlr-int.h"

#ifdef USE_XWAYLAND

#include "openbox/config.h"
#include "openbox/screen.h"

#include <signal.h>
#include <string.h>
#include <stdlib.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/xcursor.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/edges.h>
#include <wlr/xwayland.h>
#ifdef USE_XCB_RANDR
#include <xcb/randr.h>
#endif

static struct wlr_xwayland *xwayland;
static struct wl_listener new_surface, ready;
/* Xwayland starting, and its connection's end */
static struct wl_listener server_start, client_destroy;

/* the atoms the xwm doesn't name for us */
enum {
    ATOM_TYPE_DESKTOP, ATOM_TYPE_DOCK, ATOM_TYPE_TOOLBAR, ATOM_TYPE_MENU,
    ATOM_TYPE_UTILITY, ATOM_TYPE_SPLASH, ATOM_TYPE_DIALOG, ATOM_TYPE_NORMAL,
    ATOM_TAKE_FOCUS, ATOM_DELETE_WINDOW, ATOM_PING, ATOM_STATE,
    /* the states that the xwm passes over */
    ATOM_STATE_SKIP_TASKBAR, ATOM_STATE_SKIP_PAGER, ATOM_STATE_ABOVE,
    ATOM_STATE_BELOW, ATOM_STATE_SHADED,
    ATOM_STATE_ATTENTION,
    ATOM_ICON, ATOM_TYPE_DND, ATOM_AROUND,
    NUM_ATOMS
};
static const gchar *const atom_names[NUM_ATOMS] = {
    "_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_DOCK",
    "_NET_WM_WINDOW_TYPE_TOOLBAR", "_NET_WM_WINDOW_TYPE_MENU",
    "_NET_WM_WINDOW_TYPE_UTILITY", "_NET_WM_WINDOW_TYPE_SPLASH",
    "_NET_WM_WINDOW_TYPE_DIALOG", "_NET_WM_WINDOW_TYPE_NORMAL",
    "WM_TAKE_FOCUS", "WM_DELETE_WINDOW", "_NET_WM_PING", "_NET_WM_STATE",
    "_NET_WM_STATE_SKIP_TASKBAR", "_NET_WM_STATE_SKIP_PAGER",
    "_NET_WM_STATE_ABOVE", "_NET_WM_STATE_BELOW",
    "_NET_WM_STATE_SHADED", "_NET_WM_STATE_DEMANDS_ATTENTION",
    "_NET_WM_ICON",
    "_NET_WM_WINDOW_TYPE_DND", "_GTK_FRAME_EXTENTS"
};
static xcb_atom_t atoms[NUM_ATOMS];

/*! An override-redirect window: no frame, where it asks. */
typedef struct {
    WlrNodeData node;           /* first: its tree's node data */
    struct wlr_xwayland_surface *xw;
    struct wlr_scene_tree *tree;
    struct wl_listener associate, dissociate, map, unmap, destroy;
    struct wl_listener set_geometry, set_override_redirect;
    WlrGlass *glass;            /* Lumen's own popups ask for it */
} Unmanaged;

static GList *unmanaged;        /* that show */
static xcb_window_t told;       /* the popup that heard of the last click */
static GList *managed;          /* WlrSurfaces, showing or not */

static void adopt(struct wlr_xwayland_surface *xw);

/*! wlroots maps a surface as a picture comes, but only once it knows which
  window it is of. The first one may come before, and Xwayland sends no more
  until that one shows: the window never would. */
static void show_if_drawn(struct wlr_xwayland_surface *xw)
{
    if (!xw->surface->mapped && wlr_surface_has_buffer(xw->surface))
        wlr_surface_map(xw->surface);
}

static gboolean has_atom(const xcb_atom_t *list, size_t n, guint which)
{
    xcb_atom_t a = g_atomic_int_get((gint*)&atoms[which]);
    size_t i;

    if (!a) return FALSE;
    for (i = 0; i < n; ++i)
        if (list[i] == a) return TRUE;
    return FALSE;
}

static WlrSurface *managed_of(xcb_window_t w)
{
    GList *it;

    for (it = managed; it; it = g_list_next(it))
        if (((WlrSurface*)it->data)->xw->window_id == w) return it->data;
    return NULL;
}

/*! The state an atom names, of those that the xwm passes over. */
static ObSurfaceStates state_of(xcb_atom_t a)
{
    static const ObSurfaceStates states[] = {
        OB_SURFACE_STATE_SKIP_TASKBAR, OB_SURFACE_STATE_SKIP_PAGER,
        OB_SURFACE_STATE_ABOVE, OB_SURFACE_STATE_BELOW,
        OB_SURFACE_STATE_SHADED,
        OB_SURFACE_STATE_URGENT
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(states); ++i)
        if (has_atom(&a, 1, ATOM_STATE_SKIP_TASKBAR + i)) return states[i];
    return 0;
}

/*! What a window's _NET_WM_STATE says of them. Read on the xwm's connection,
  which waits for its answers just so. */
static ObSurfaceStates asked_states(const struct wlr_xwayland_surface *xw)
{
    xcb_connection_t *c = wlr_xwayland_get_xwm_connection(xwayland);
    const xcb_atom_t state = g_atomic_int_get((gint*)&atoms[ATOM_STATE]);
    xcb_get_property_reply_t *r;
    ObSurfaceStates s = 0;
    gint i, n;

    if (!c || !state) return 0;
    r = xcb_get_property_reply(c, xcb_get_property(c, FALSE, xw->window_id,
                                                   state, XCB_ATOM_ATOM, 0,
                                                   64), NULL);
    if (!r) return 0;
    if (r->type == XCB_ATOM_ATOM && r->format == 32) {
        const xcb_atom_t *a = xcb_get_property_value(r);

        n = xcb_get_property_value_length(r) / sizeof(*a);
        for (i = 0; i < n; ++i) s |= state_of(a[i]);
    }
    free(r);
    return s;
}

/*! Reads how much of a window is around its body, as asked_states() does. */
static void read_around(WlrSurface *s)
{
    xcb_connection_t *c = wlr_xwayland_get_xwm_connection(xwayland);
    const xcb_atom_t a = g_atomic_int_get((gint*)&atoms[ATOM_AROUND]);
    xcb_get_property_reply_t *r;
    guint i;

    memset(s->around, 0, sizeof(s->around));
    if (!c || !a) return;
    r = xcb_get_property_reply(c, xcb_get_property(c, FALSE, s->xw->window_id,
                                                   a, XCB_ATOM_CARDINAL, 0,
                                                   4), NULL);
    if (r && r->type == XCB_ATOM_CARDINAL && r->format == 32 &&
        xcb_get_property_value_length(r) == sizeof(guint32) * 4)
        for (i = 0; i < 4; ++i)
            /* the client may say anything */
            s->around[i] = MIN(((guint32*)xcb_get_property_value(r))[i],
                               G_MAXINT16);
    free(r);
}

/* icons: they are read in a thread, on a connection of its own. Reading waits
   for Xwayland, and everything would stop with it if it hangs or is busy. */

typedef struct {
    gchar *display;
    xcb_window_t window;
    xcb_icccm_wm_hints_t hints; /* no flags if it has none */
    ObSurfaceInfo info;         /* the icons found */
} IconRead;

/* how many numbers of _NET_WM_ICON are read: several pictures of a size that
   makes sense, and not all of what a client may put there */
#define ICON_DATA_MAX (4 * 1024 * 1024)
/* and how many pictures: the image cache is slow with many, and nobody has
   more sizes */
#define ICONS_MAX 32

/*! The first window comes together with Xwayland, maybe before
  intern_atoms() is done. */
static xcb_atom_t icon_atom(xcb_connection_t *c)
{
    xcb_atom_t a = g_atomic_int_get((gint*)&atoms[ATOM_ICON]);
    xcb_intern_atom_reply_t *r;

    if (a) return a;
    r = xcb_intern_atom_reply(c, xcb_intern_atom(c, FALSE,
                                                 strlen(atom_names[ATOM_ICON]),
                                                 atom_names[ATOM_ICON]), NULL);
    if (r) a = r->atom;
    free(r);
    return a;
}

/*! The pictures in _NET_WM_ICON: each is its width, its height and its
  pixels. The client may say anything. */
static void icons_of(xcb_connection_t *c, xcb_window_t w, ObSurfaceInfo *info)
{
    xcb_get_property_reply_t *r = xcb_get_property_reply(c,
        xcb_get_property(c, FALSE, w, icon_atom(c), XCB_ATOM_CARDINAL, 0,
                         ICON_DATA_MAX), NULL);
    const guint32 *data;
    guint i = 0, n;

    if (!r) return;
    data = xcb_get_property_value(r);
    n = r->type == XCB_ATOM_CARDINAL && r->format == 32 ?
        xcb_get_property_value_length(r) / sizeof(*data) : 0;
    while (i + 2 < n && info->n_icons < ICONS_MAX) {
        const guint width = data[i], height = data[i + 1];
        const guint64 size = (guint64)width * height;

        i += 2;
        /* nothing can be found after one the data is too small for */
        if (size > n - i) break;
        if (size && width <= OB_ICON_MAX && height <= OB_ICON_MAX)
            lw_info_add_icon(info, width, height, data + i);
        i += size;
    }
    free(r);
}

/*! A pixmap's picture and its size, or NULL. Those of a depth that Xwayland
  has: one bit, or 32 for each pixel. */
static xcb_get_image_reply_t *pixmap_image(xcb_connection_t *c,
                                           xcb_pixmap_t p, gint *w, gint *h)
{
    xcb_get_geometry_reply_t *g =
        xcb_get_geometry_reply(c, xcb_get_geometry(c, p), NULL);
    xcb_get_image_reply_t *r = NULL;

    if (g && g->width <= OB_ICON_MAX && g->height <= OB_ICON_MAX &&
        (g->depth == 1 || g->depth == 24 || g->depth == 32))
    {
        *w = g->width;
        *h = g->height;
        r = xcb_get_image_reply(c, xcb_get_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP,
                                                 p, 0, 0, *w, *h, ~0u), NULL);
        /* rows end at 32 bits */
        if (r && xcb_get_image_data_length(r) <
            (r->depth == 1 ? (*w + 31) / 32 * 4 : *w * 4) * *h)
        {
            free(r);
            r = NULL;
        }
    }
    free(g);
    return r;
}

static gboolean image_bit(xcb_connection_t *c, const xcb_get_image_reply_t *r,
                          gint w, gint x, gint y)
{
    const guint8 *row = xcb_get_image_data(r) + (w + 31) / 32 * 4 * y;

    return row[x / 8] >> (xcb_get_setup(c)->bitmap_format_bit_order ==
                          XCB_IMAGE_ORDER_LSB_FIRST ? x % 8 : 7 - x % 8) & 1;
}

/*! The icon of older programs, the pixmap in WM_HINTS. */
static void icon_of_hints(xcb_connection_t *c, const xcb_icccm_wm_hints_t *h,
                          ObSurfaceInfo *info)
{
    xcb_get_image_reply_t *image, *mask = NULL;
    const gboolean masked = !!(h->flags & XCB_ICCCM_WM_HINT_ICON_MASK);
    gint w, height, mw, mh, x, y;
    guint32 *argb;

    if (!(image = pixmap_image(c, h->icon_pixmap, &w, &height))) return;
    if (masked) mask = pixmap_image(c, h->icon_mask, &mw, &mh);
    if (!masked || (mask && mask->depth == 1 && mw == w && mh == height)) {
        const guint32 *pixels = (guint32*)xcb_get_image_data(image);

        argb = g_new(guint32, w * height);
        for (y = 0; y < height; ++y)
            for (x = 0; x < w; ++x) {
                const guint32 rgb = image->depth != 1 ? pixels[y * w + x] :
                    image_bit(c, image, w, x, y) ? 0xffffff : 0;
                const gboolean clear = mask && !image_bit(c, mask, w, x, y);

                argb[y * w + x] = (clear ? 0 : 0xff000000u) |
                    (rgb & 0xffffff);
            }
        lw_info_add_icon(info, w, height, argb);
        g_free(argb);
    }
    free(mask);
    free(image);
}

/*! They have been read: the window, if it is still there, has them now. */
static gboolean icons_read(gpointer data)
{
    IconRead *r = data;
    WlrSurface *s = managed_of(r->window);

    if (s) {
        ObSurfaceInfo old = { .icons = s->icons, .n_icons = s->n_icons };

        s->icons = r->info.icons;
        s->n_icons = r->info.n_icons;
        r->info = old;
        s->icons_reading = FALSE;
        if (s->icons_changed) lw_surface_icon_changed(s);
        s->icons_changed = FALSE;
        lw_surface_changed(s, OB_SURFACE_INFO_ICON);
    }
    backend_surface_info_clear(&r->info);
    g_free(r->display);
    g_free(r);
    return G_SOURCE_REMOVE;
}

static void read_icons(gpointer data, gpointer unused)
{
    IconRead *r = data;
    xcb_connection_t *c = xcb_connect(r->display, NULL);

    if (!xcb_connection_has_error(c)) {
        icons_of(c, r->window, &r->info);
        if (!r->info.n_icons &&
            (r->hints.flags & XCB_ICCCM_WM_HINT_ICON_PIXMAP))
            icon_of_hints(c, &r->hints, &r->info);
    }
    xcb_disconnect(c);
    g_idle_add(icons_read, r);
}

void lw_xw_read_icons(WlrSurface *s)
{
    static GThreadPool *pool;
    IconRead *r;

    /* once at a time, however often a client changes them */
    if (s->icons_reading) {
        s->icons_changed = TRUE;
        return;
    }
    if (!pool) pool = g_thread_pool_new(read_icons, NULL, 1, FALSE, NULL);
    r = g_new0(IconRead, 1);
    r->display = g_strdup(xwayland->display_name);
    r->window = s->xw->window_id;
    if (s->xw->hints) r->hints = *s->xw->hints;
    s->icons_reading = TRUE;
    g_thread_pool_push(pool, r, NULL);
}

/*! A client goes over or under the others, which the xwm doesn't pass on. */
static void restack_request(WlrSurface *s,
                            const xcb_configure_request_event_t *e)
{
    /* in the order of X's */
    static const ObStackMode modes[] = {
        OB_STACK_ABOVE, OB_STACK_BELOW, OB_STACK_TOP_IF, OB_STACK_BOTTOM_IF,
        OB_STACK_OPPOSITE
    };
    ObConfigureRequest req;

    if (!s->managed || e->stack_mode >= G_N_ELEMENTS(modes)) return;
    memset(&req, 0, sizeof(req));
    req.fields = OB_CONFIGURE_STACK;
    req.stack = modes[e->stack_mode];
    if (e->value_mask & XCB_CONFIG_WINDOW_SIBLING) {
        WlrSurface *o = managed_of(e->sibling);

        /* no place is right next to one that isn't there */
        if (!o || !o->managed) return;
        req.fields |= OB_CONFIGURE_SIBLING;
        req.sibling = lw_surface_id(o);
    }
    lw_begin(0);
    lw_events->request_configure(lw_surface_id(s), &req);
    lw_end();
}

/*! What the xwm passes over: states asked for as a window shows or later,
  icons, and what goes over what. */
static int xwm_event(struct wlr_xwm *xwm, xcb_generic_event_t *event)
{
    static const ObStateAction actions[] = {
        OB_STATE_ACTION_REMOVE, OB_STATE_ACTION_ADD, OB_STATE_ACTION_TOGGLE
    };
    const guint type = event->response_type & 0x7f;
    const xcb_client_message_event_t *e = (xcb_client_message_event_t*)event;
    ObSurfaceStates first, second;
    WlrSurface *s;

    if (type == XCB_MAP_REQUEST) {
        /* now, as the xwm then writes the property without them */
        if ((s = managed_of(((xcb_map_request_event_t*)event)->window)))
            s->initial_states = asked_states(s->xw);
        return 0;
    }
    if (type == XCB_CONFIGURE_REQUEST) {
        const xcb_configure_request_event_t *r =
            (xcb_configure_request_event_t*)event;

        if ((r->value_mask & XCB_CONFIG_WINDOW_STACK_MODE) &&
            (s = managed_of(r->window)))
            restack_request(s, r);
        /* where it goes, if it says so too, comes from the xwm */
        return 0;
    }
    if (type == XCB_PROPERTY_NOTIFY) {
        const xcb_property_notify_event_t *p =
            (xcb_property_notify_event_t*)event;

        if (has_atom(&p->atom, 1, ATOM_ICON) && (s = managed_of(p->window)))
            lw_surface_icon_changed(s);
        else if (has_atom(&p->atom, 1, ATOM_AROUND) &&
                 (s = managed_of(p->window))) {
            read_around(s);
            lw_dress_client(s);
        }
        return 0;
    }
    if (type != XCB_CLIENT_MESSAGE || !has_atom(&e->type, 1, ATOM_STATE) ||
        e->data.data32[0] >= G_N_ELEMENTS(actions))
        return 0;
    first = state_of(e->data.data32[1]);
    second = state_of(e->data.data32[2]);
    if ((!first && !second) || !(s = managed_of(e->window))) return 0;
    if (!s->managed) {
        /* on its way to be: it starts with them */
        if (e->data.data32[0] == 0) s->initial_states &= ~(first | second);
        else if (e->data.data32[0] == 1) s->initial_states |= first | second;
        else s->initial_states ^= first | second;
    } else {
        lw_begin(0);
        lw_events->request_states(lw_surface_id(s),
                                  actions[e->data.data32[0]], first, second,
                                  e->data.data32[3] == 2 ?
                                  OB_REQUEST_FROM_PAGER :
                                  OB_REQUEST_FROM_APPLICATION);
        lw_end();
    }
    /* the xwm takes the ones it knows from the same message */
    return 0;
}

/* override-redirect windows */

/*! Empty windows of this class are behind what is translucent, for picom to
  blur what is under them. */
static gboolean or_behind(const Unmanaged *u)
{
    return u->xw->class && !strcmp(u->xw->class, "lumen-backdrop");
}

static void or_glass(Unmanaged *u)
{
    if (config_shelf_popup_effects && or_behind(u))
        lw_glass_popup(u->tree, &u->glass, u->xw->width, u->xw->height);
}

/*! Popups are over one another as their first pictures come, which isn't
  always as they were shown: one that goes behind goes under what its client
  has already. */
static void or_stack(Unmanaged *u)
{
    GList *it;

    if (!or_behind(u)) return;
    for (it = unmanaged; it; it = g_list_next(it)) {
        const Unmanaged *o = it->data;

        if (o != u && o->tree && o->xw->pid == u->xw->pid && !or_behind(o)) {
            wlr_scene_node_place_below(&u->tree->node, &o->tree->node);
            return;
        }
    }
}

/*! Menus, tooltips, notifications and what says no type fade. */
static gboolean or_fades(const Unmanaged *u)
{
    static const guint not[] = {
        ATOM_TYPE_DESKTOP, ATOM_TYPE_DOCK, ATOM_TYPE_TOOLBAR,
        ATOM_TYPE_SPLASH, ATOM_TYPE_DIALOG, ATOM_TYPE_DND
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(not); ++i)
        if (has_atom(u->xw->window_type, u->xw->window_type_len, not[i]))
            return FALSE;
    return TRUE;
}

static void or_set_geometry(struct wl_listener *l, void *data)
{
    Unmanaged *u = wl_container_of(l, u, set_geometry);

    if (!u->tree) return;
    wlr_scene_node_set_position(&u->tree->node, u->xw->x, u->xw->y);
    or_glass(u);
}

static void or_map(struct wl_listener *l, void *data)
{
    Unmanaged *u = wl_container_of(l, u, map);

    u->tree = wlr_scene_subsurface_tree_create(lw_layers[WLR_LAYER_POPUP],
                                               u->xw->surface);
    u->tree->node.data = &u->node;
    or_stack(u);
    /* those that show, the lowest first */
    unmanaged = g_list_append(unmanaged, u);
    or_glass(u);
    wlr_scene_node_set_position(&u->tree->node, u->xw->x, u->xw->y);
    u->set_geometry.notify = or_set_geometry;
    wl_signal_add(&u->xw->events.set_geometry, &u->set_geometry);
    if (or_fades(u)) lw_fade_in(u->tree, u, u->xw->class);
    /* a menu that types, like dmenu */
    if (wlr_xwayland_or_surface_wants_focus(u->xw))
        lw_keyboard_focus(u->xw->surface);
    lw_pointer_refresh(0);
}

static void or_unmap(struct wl_listener *l, void *data)
{
    Unmanaged *u = wl_container_of(l, u, unmap);
    WlrSurface *f;

    wl_list_remove(&u->set_geometry.link);
    unmanaged = g_list_remove(unmanaged, u);
    if (told == u->xw->window_id) told = XCB_WINDOW_NONE;
    if (u->tree && or_fades(u)) lw_fade_out(u->tree, u, u->xw->class);
    if (u->tree) wlr_scene_node_destroy(&u->tree->node);
    u->tree = NULL;
    if (lw_keyboard_given() == u->xw->surface) {
        /* back to what the core focused */
        f = lw_focused_surface();
        lw_keyboard_focus(f ? lw_surface_wl(f) : NULL);
    }
    lw_pointer_refresh(0);
}

/*! Whether an X11 client holds the pointer, which only a try can tell. */
static gboolean pointer_taken(void)
{
    xcb_connection_t *c = wlr_xwayland_get_xwm_connection(xwayland);
    xcb_grab_pointer_reply_t *r;
    gboolean taken;

    if (!c) return FALSE;
    r = xcb_grab_pointer_reply(c, xcb_grab_pointer(c, FALSE,
            xcb_setup_roots_iterator(xcb_get_setup(c)).data->root, 0,
            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, XCB_WINDOW_NONE,
            XCB_CURSOR_NONE, XCB_CURRENT_TIME), NULL);
    taken = r && r->status == XCB_GRAB_STATUS_ALREADY_GRABBED;
    if (r && r->status == XCB_GRAB_STATUS_SUCCESS) {
        xcb_ungrab_pointer(c, XCB_CURRENT_TIME);
        xcb_flush(c);
    }
    free(r);
    return taken;
}

/*! An X11 menu grabs the pointer to hear of a click anywhere and close, but
  Xwayland only hears of those on its own windows: a press at x, y on
  anything else, under, is told to it here. The pointer is left on the menu.
  Returns FALSE if no menu had to hear. only: the click was just to close it,
  as on X11; not so if the menu stayed after the last one, or a client that
  never lets go would keep the mouse from everything else. */
gboolean lw_xw_menu_click(const struct wlr_surface *under,
                          guint32 button, guint32 time,
                          gdouble x, gdouble y, gboolean *only)
{
    GList *top = g_list_last(unmanaged);
    const Unmanaged *u = top ? top->data : NULL;

    if (!u || wlr_seat_pointer_has_grab(lw_seat) ||
        (under && wlr_xwayland_surface_try_from_wlr_surface(
            wlr_surface_get_root_surface((struct wlr_surface*)under))) ||
        !pointer_taken())
        return FALSE;

    /* outside the menu's surface, which Xwayland takes as a place on the
       screen; the release too, as nobody will hear the real one */
    x -= u->xw->x;
    y -= u->xw->y;
    wlr_seat_pointer_notify_enter(lw_seat, u->xw->surface, x, y);
    wlr_seat_pointer_notify_motion(lw_seat, time, x, y);
    wlr_seat_pointer_notify_frame(lw_seat);
    wlr_seat_pointer_notify_button(lw_seat, time, button,
                                   WL_POINTER_BUTTON_STATE_PRESSED);
    wlr_seat_pointer_notify_frame(lw_seat);
    wlr_seat_pointer_notify_button(lw_seat, time, button,
                                   WL_POINTER_BUTTON_STATE_RELEASED);
    wlr_seat_pointer_notify_frame(lw_seat);
    *only = told != u->xw->window_id;
    told = u->xw->window_id;
    return TRUE;
}

static void or_associate(struct wl_listener *l, void *data)
{
    Unmanaged *u = wl_container_of(l, u, associate);

    u->map.notify = or_map;
    wl_signal_add(&u->xw->surface->events.map, &u->map);
    u->unmap.notify = or_unmap;
    wl_signal_add(&u->xw->surface->events.unmap, &u->unmap);
    show_if_drawn(u->xw);
}

static void or_dissociate(struct wl_listener *l, void *data)
{
    Unmanaged *u = wl_container_of(l, u, dissociate);

    wl_list_remove(&u->map.link);
    wl_list_remove(&u->unmap.link);
}

static void or_destroy(struct wl_listener *l, void *data)
{
    Unmanaged *u = wl_container_of(l, u, destroy);

    wl_list_remove(&u->associate.link);
    wl_list_remove(&u->dissociate.link);
    wl_list_remove(&u->destroy.link);
    wl_list_remove(&u->set_override_redirect.link);
    g_free(u);
}

/*! It is to be managed after all: it starts anew. */
static void or_set_override_redirect(struct wl_listener *l, void *data)
{
    Unmanaged *u = wl_container_of(l, u, set_override_redirect);
    struct wlr_xwayland_surface *xw = u->xw;
    WlrSurface *s;

    if (xw->surface) {
        if (xw->surface->mapped) or_unmap(&u->unmap, NULL);
        or_dissociate(&u->dissociate, NULL);
    }
    or_destroy(&u->destroy, NULL);
    adopt(xw);
    /* the map request, which reads them, came when it wasn't */
    if ((s = managed_of(xw->window_id)) && !s->managed)
        s->initial_states = asked_states(xw);
}

static void new_unmanaged(struct wlr_xwayland_surface *xw)
{
    Unmanaged *u = g_new0(Unmanaged, 1);

    /* input goes straight to it, like a layer surface's */
    u->node.kind = WLR_NODE_LAYER;
    u->xw = xw;
    u->associate.notify = or_associate;
    wl_signal_add(&xw->events.associate, &u->associate);
    u->dissociate.notify = or_dissociate;
    wl_signal_add(&xw->events.dissociate, &u->dissociate);
    u->destroy.notify = or_destroy;
    wl_signal_add(&xw->events.destroy, &u->destroy);
    u->set_override_redirect.notify = or_set_override_redirect;
    wl_signal_add(&xw->events.set_override_redirect,
                  &u->set_override_redirect);
    /* it was the other kind, and has been told already */
    if (xw->surface) {
        const gboolean shows = xw->surface->mapped;

        or_associate(&u->associate, NULL);
        if (shows) or_map(&u->map, NULL);
    }
}

/* managed X11 clients */

static void xw_tree_destroyed(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, tree_destroy);

    wl_list_remove(&s->tree_destroy.link);
    lw_commits_unwatch(s);
    s->tree = NULL;
}

static void xw_commit(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, commit);

    lw_dress_client(s);
    lw_sizing_committed(s);
}

static void xw_map(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, map);

    /* it shows once the core frames it */
    s->tree = wlr_scene_subsurface_tree_create(lw_layers[WLR_LAYER_WINDOWS],
                                               s->xw->surface);
    s->tree->node.data = s;
    lw_commits_watch(s, s->xw->surface);
    s->commit.notify = xw_commit;
    wl_signal_add(&s->xw->surface->events.commit, &s->commit);
    wlr_scene_node_set_enabled(&s->tree->node, FALSE);
    s->tree_destroy.notify = xw_tree_destroyed;
    wl_signal_add(&s->tree->node.events.destroy, &s->tree_destroy);
    /* the size it shows with, until the core configures another; without
       one it would never hear where it is */
    s->width = s->xw->width;
    s->height = s->xw->height;
    read_around(s);
    lw_surface_mapped(s);
}

static void xw_unmap(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, unmap);

    wl_list_remove(&s->commit.link);
    lw_surface_unmapped(s);
    if (s->tree) wlr_scene_node_destroy(&s->tree->node);
}

static void xw_associate(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, associate);

    s->map.notify = xw_map;
    wl_signal_add(&s->xw->surface->events.map, &s->map);
    s->unmap.notify = xw_unmap;
    wl_signal_add(&s->xw->surface->events.unmap, &s->unmap);
    /* it is about to show */
    lw_xw_read_icons(s);
    show_if_drawn(s->xw);
}

static void xw_dissociate(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, dissociate);

    wl_list_remove(&s->map.link);
    wl_list_remove(&s->unmap.link);
}

static void xw_request_configure(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, request_configure);
    struct wlr_xwayland_surface_configure_event *e = data;
    ObConfigureRequest req;

    if (!s->managed) {
        /* before it shows, it may be where it likes */
        wlr_xwayland_surface_configure(s->xw, e->x, e->y, e->width,
                                       e->height);
        return;
    }
    memset(&req, 0, sizeof(req));
    if (e->mask & XCB_CONFIG_WINDOW_X) req.fields |= OB_CONFIGURE_X;
    if (e->mask & XCB_CONFIG_WINDOW_Y) req.fields |= OB_CONFIGURE_Y;
    if (e->mask & XCB_CONFIG_WINDOW_WIDTH) req.fields |= OB_CONFIGURE_WIDTH;
    if (e->mask & XCB_CONFIG_WINDOW_HEIGHT)
        req.fields |= OB_CONFIGURE_HEIGHT;
    RECT_SET(req.want, e->x, e->y, e->width, e->height);
    lw_begin(0);
    lw_events->request_configure(lw_surface_id(s), &req);
    lw_end();
    /* it hears where it ended up, even if nothing moved */
    lw_xw_configure(s);
}

static void xw_request_move(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, request_move);

    lw_surface_request_move(s);
}

static void xw_request_resize(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, request_resize);
    struct wlr_xwayland_resize_event *e = data;
    /* _NET_WM_MOVERESIZE's directions, from the top left clockwise */
    static const guint32 edges[] = {
        WLR_EDGE_TOP | WLR_EDGE_LEFT, WLR_EDGE_TOP,
        WLR_EDGE_TOP | WLR_EDGE_RIGHT, WLR_EDGE_RIGHT,
        WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT, WLR_EDGE_BOTTOM,
        WLR_EDGE_BOTTOM | WLR_EDGE_LEFT, WLR_EDGE_LEFT
    };

    lw_surface_request_resize(s, e->edges < G_N_ELEMENTS(edges) ?
                              edges[e->edges] : e->edges);
}

static void xw_request_maximize(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, request_maximize);

    lw_surface_request_states(s, OB_SURFACE_STATE_MAXIMIZED_HORZ,
                              OB_SURFACE_STATE_MAXIMIZED_VERT,
                              s->xw->maximized_horz || s->xw->maximized_vert);
}

static void xw_request_fullscreen(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, request_fullscreen);

    lw_surface_request_states(s, OB_SURFACE_STATE_FULLSCREEN, 0,
                              s->xw->fullscreen);
}

static void xw_request_minimize(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, request_minimize);
    struct wlr_xwayland_minimize_event *e = data;

    if (!s->managed) return;
    lw_begin(0);
    lw_events->request_iconify(lw_surface_id(s), e->minimize);
    lw_end();
}

static void xw_request_activate(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, request_activate);

    if (!s->managed) {
        /* GTK asks as it maps the window, and may be heard first */
        s->asked_activation = TRUE;
        return;
    }
    lw_begin(0);
    lw_events->request_activate(lw_surface_id(s),
                                OB_REQUEST_FROM_APPLICATION, 0);
    lw_end();
}

static void xw_set_title(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, set_title);

    lw_surface_changed(s, OB_SURFACE_INFO_TITLE);
}

static void xw_set_class(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, set_app_id);

    lw_surface_changed(s, OB_SURFACE_INFO_CLASS);
    lw_toplevel_app_id(lw_surface_id(s), s->xw->class);
}

static void xw_set_parent(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, set_parent);

    lw_surface_changed(s, OB_SURFACE_INFO_PARENT);
}

static void xw_set_hints(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, set_hints);

    lw_surface_changed(s, OB_SURFACE_INFO_HINTS);
    /* they can have an icon */
    if (s->xw->hints &&
        (s->xw->hints->flags & XCB_ICCCM_WM_HINT_ICON_PIXMAP))
        lw_surface_icon_changed(s);
}

static void xw_set_decorations(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, set_decorations);

    lw_surface_changed(s, OB_SURFACE_INFO_DECOR);
}

static void xw_destroy(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, destroy);

    wl_list_remove(&s->associate.link);
    wl_list_remove(&s->dissociate.link);
    wl_list_remove(&s->destroy.link);
    wl_list_remove(&s->request_configure.link);
    wl_list_remove(&s->request_move.link);
    wl_list_remove(&s->request_resize.link);
    wl_list_remove(&s->request_maximize.link);
    wl_list_remove(&s->request_fullscreen.link);
    wl_list_remove(&s->request_minimize.link);
    wl_list_remove(&s->request_activate.link);
    wl_list_remove(&s->set_title.link);
    wl_list_remove(&s->set_app_id.link);
    wl_list_remove(&s->set_parent.link);
    wl_list_remove(&s->set_hints.link);
    wl_list_remove(&s->set_decorations.link);
    wl_list_remove(&s->set_override_redirect.link);
    s->xw->data = NULL;
    managed = g_list_remove(managed, s);
    lw_surface_free(s);
}

/*! It is not to be managed any more: it starts anew. */
static void xw_set_override_redirect(struct wl_listener *l, void *data)
{
    WlrSurface *s = wl_container_of(l, s, set_override_redirect);
    struct wlr_xwayland_surface *xw = s->xw;

    if (xw->surface) {
        if (xw->surface->mapped) xw_unmap(&s->unmap, NULL);
        xw_dissociate(&s->dissociate, NULL);
    }
    xw_destroy(&s->destroy, NULL);
    adopt(xw);
}

static void new_managed(struct wlr_xwayland_surface *xw)
{
    WlrSurface *s = lw_surface_new();

    s->xw = xw;
    xw->data = s;
    managed = g_list_prepend(managed, s);
    s->associate.notify = xw_associate;
    wl_signal_add(&xw->events.associate, &s->associate);
    s->dissociate.notify = xw_dissociate;
    wl_signal_add(&xw->events.dissociate, &s->dissociate);
    s->destroy.notify = xw_destroy;
    wl_signal_add(&xw->events.destroy, &s->destroy);
    s->request_configure.notify = xw_request_configure;
    wl_signal_add(&xw->events.request_configure, &s->request_configure);
    s->request_move.notify = xw_request_move;
    wl_signal_add(&xw->events.request_move, &s->request_move);
    s->request_resize.notify = xw_request_resize;
    wl_signal_add(&xw->events.request_resize, &s->request_resize);
    s->request_maximize.notify = xw_request_maximize;
    wl_signal_add(&xw->events.request_maximize, &s->request_maximize);
    s->request_fullscreen.notify = xw_request_fullscreen;
    wl_signal_add(&xw->events.request_fullscreen, &s->request_fullscreen);
    s->request_minimize.notify = xw_request_minimize;
    wl_signal_add(&xw->events.request_minimize, &s->request_minimize);
    s->request_activate.notify = xw_request_activate;
    wl_signal_add(&xw->events.request_activate, &s->request_activate);
    s->set_title.notify = xw_set_title;
    wl_signal_add(&xw->events.set_title, &s->set_title);
    s->set_app_id.notify = xw_set_class;
    wl_signal_add(&xw->events.set_class, &s->set_app_id);
    s->set_parent.notify = xw_set_parent;
    wl_signal_add(&xw->events.set_parent, &s->set_parent);
    s->set_hints.notify = xw_set_hints;
    wl_signal_add(&xw->events.set_hints, &s->set_hints);
    s->set_decorations.notify = xw_set_decorations;
    wl_signal_add(&xw->events.set_decorations, &s->set_decorations);
    s->set_override_redirect.notify = xw_set_override_redirect;
    wl_signal_add(&xw->events.set_override_redirect,
                  &s->set_override_redirect);
    /* it was the other kind, and has been told already */
    if (xw->surface) {
        const gboolean shows = xw->surface->mapped;

        xw_associate(&s->associate, NULL);
        if (shows) xw_map(&s->map, NULL);
    }
}

static void adopt(struct wlr_xwayland_surface *xw)
{
    if (xw->override_redirect)
        new_unmanaged(xw);
    else
        new_managed(xw);
}

static void xwayland_new_surface(struct wl_listener *l, void *data)
{
    adopt(data);
}

/*! Atoms are the server's: look them up once, on a connection of our own.
  In a thread, as Xwayland answers only while the compositor runs. */
static gpointer intern_atoms(gpointer display)
{
    xcb_connection_t *c;
    xcb_intern_atom_cookie_t cookies[NUM_ATOMS];
    guint i;

    c = xcb_connect(display, NULL);
    if (!xcb_connection_has_error(c)) {
        for (i = 0; i < NUM_ATOMS; ++i)
            cookies[i] = xcb_intern_atom(c, FALSE, strlen(atom_names[i]),
                                         atom_names[i]);
        for (i = 0; i < NUM_ATOMS; ++i) {
            xcb_intern_atom_reply_t *r =
                xcb_intern_atom_reply(c, cookies[i], NULL);
            g_atomic_int_set((gint*)&atoms[i], r ? r->atom : XCB_ATOM_NONE);
            free(r);
        }
    }
    xcb_disconnect(c);
    g_free(display);
    return NULL;
}

/*! wlroots 0.18 leaves the end of an Xwayland that hangs up while it starts
  for later, and then destroys its client again. */
static void xwayland_client_destroy(struct wl_listener *l, void *data)
{
    if (xwayland->server->pipe_source) xwayland->server->client = NULL;
}

static void xwayland_start(struct wl_listener *l, void *data)
{
    client_destroy.notify = xwayland_client_destroy;
    wl_client_add_destroy_listener(xwayland->server->client, &client_destroy);
}

#ifdef USE_XCB_RANDR
typedef struct { gchar *display, *name; } MainMonitor;

/*! Makes it X11's primary monitor. In a thread, on a connection of its own, as
  Xwayland hears of a new monitor later than this, if it isn't busy. */
static void set_main_monitor(gpointer data, gpointer unused)
{
    MainMonitor *m = data;
    xcb_connection_t *c = xcb_connect(m->display, NULL);
    gboolean done = FALSE;
    gint tries, i;

    for (tries = 0; tries < 20 && !done && !xcb_connection_has_error(c);
         ++tries) {
        const xcb_window_t root =
            xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
        xcb_randr_get_screen_resources_current_reply_t *r;

        if (tries) g_usleep(150000);
        r = xcb_randr_get_screen_resources_current_reply(
            c, xcb_randr_get_screen_resources_current(c, root), NULL);
        if (!r) break;
        for (i = 0; !done && i < r->num_outputs; ++i) {
            const xcb_randr_output_t o =
                xcb_randr_get_screen_resources_current_outputs(r)[i];
            xcb_randr_get_output_info_reply_t *info =
                xcb_randr_get_output_info_reply(
                    c, xcb_randr_get_output_info(c, o, r->config_timestamp),
                    NULL);

            if (!info) continue;
            if (info->crtc && info->name_len == strlen(m->name) &&
                !memcmp(xcb_randr_get_output_info_name(info), m->name,
                        info->name_len)) {
                xcb_randr_set_output_primary(c, root, o);
                /* an answer: it was heard */
                free(xcb_randr_get_output_primary_reply(
                    c, xcb_randr_get_output_primary(c, root), NULL));
                done = TRUE;
            }
            free(info);
        }
        free(r);
    }
    xcb_disconnect(c);
    g_free(m->display);
    g_free(m->name);
    g_free(m);
}
#endif

void lw_xw_main_monitor(gboolean again)
{
#ifdef USE_XCB_RANDR
    static GThreadPool *pool;
    static gchar *last;
    const gchar *name = lw_output_name(screen_monitor_primary(TRUE));
    MainMonitor *m;

    /* a connection would start it */
    if (!xwayland || !xwayland->xwm || !name || (!again && !g_strcmp0(name, last))) return;
    g_free(last);
    last = g_strdup(name);
    if (!pool)
        pool = g_thread_pool_new(set_main_monitor, NULL, 1, FALSE, NULL);
    m = g_new(MainMonitor, 1);
    m->display = g_strdup(xwayland->display_name);
    m->name = g_strdup(name);
    g_thread_pool_push(pool, m, NULL);
#endif
}

static void xwayland_ready(struct wl_listener *l, void *data)
{
    struct wlr_xcursor_image *c;

    /* the xwm's connection closes it, and wlroots 0.18 would once more: by
       then it may be another's */
    xwayland->server->wm_fd[0] = -1;
    wlr_xwayland_set_seat(xwayland, lw_seat);
    /* what X windows show that don't choose one: Xwayland's own is none */
    if ((c = lw_default_cursor()))
        wlr_xwayland_set_cursor(xwayland, c->buffer, c->width * 4, c->width,
                                c->height, c->hotspot_x, c->hotspot_y);
    g_thread_unref(g_thread_new("atoms", intern_atoms,
                                g_strdup(xwayland->display_name)));
    lw_xw_main_monitor(TRUE);
}

/* what surface.c asks */

WlrSurface *lw_xw_surface_of(struct wlr_surface *ws)
{
    struct wlr_xwayland_surface *xw =
        wlr_xwayland_surface_try_from_wlr_surface(ws);

    return xw && !xw->override_redirect ? xw->data : NULL;
}

struct wlr_surface *lw_xw_wl(WlrSurface *s)
{
    return s->xw->surface;
}

gboolean lw_xw_names(WlrSurface *s, const gchar **title,
                     const gchar **app_id)
{
    *title = s->xw->title;
    *app_id = s->xw->class;
    return TRUE;
}

void lw_xw_configure(WlrSurface *s)
{
    gint x = s->x, y = s->y;

    /* where it is on screen, which X11 clients place their menus by */
    if (s->tree)
        wlr_scene_node_coords(&s->tree->node, &x, &y);
    /* once unmapped, its window may be gone already */
    if (s->mapped && s->width > 0 && s->height > 0)
        wlr_xwayland_surface_configure(s->xw, x, y, s->width, s->height);
}

void lw_xw_activate(WlrSurface *s, gboolean active)
{
    wlr_xwayland_surface_activate(s->xw, active);
    if (active)
        wlr_xwayland_surface_restack(s->xw, NULL, XCB_STACK_MODE_ABOVE);
}

void lw_xw_close(WlrSurface *s)
{
    wlr_xwayland_surface_close(s->xw);
}

void lw_xw_kill(WlrSurface *s)
{
    if (s->xw->pid > 0) kill(s->xw->pid, SIGKILL);
}

void lw_xw_set_states(WlrSurface *s, ObSurfaceStates states)
{
    wlr_xwayland_surface_set_maximized(s->xw,
        (states & OB_SURFACE_STATE_MAXIMIZED_HORZ) &&
        (states & OB_SURFACE_STATE_MAXIMIZED_VERT));
    wlr_xwayland_surface_set_fullscreen(s->xw,
        !!(states & OB_SURFACE_STATE_FULLSCREEN));
    wlr_xwayland_surface_set_minimized(s->xw,
        !!(states & OB_SURFACE_STATE_ICONIC));
}

void lw_xw_info(WlrSurface *s, ObSurfaceInfoFields fields,
                ObSurfaceInfo *info)
{
    struct wlr_xwayland_surface *xw = s->xw;

    if (fields & OB_SURFACE_INFO_TITLE) {
        g_free(info->title);
        info->title = g_strdup(xw->title);
    }
    if (fields & OB_SURFACE_INFO_CLASS) {
        g_free(info->app_id);
        info->app_id = g_strdup(xw->class);
        g_free(info->instance);
        info->instance = g_strdup(xw->instance);
        g_free(info->role);
        info->role = g_strdup(xw->role);
    }
    if (fields & OB_SURFACE_INFO_ICON) {
        guint i;

        for (i = 0; i < s->n_icons; ++i)
            lw_info_add_icon(info, s->icons[i].width, s->icons[i].height,
                             s->icons[i].argb);
    }
    if (fields & OB_SURFACE_INFO_TYPE) {
        static const ObSurfaceType types[] = {
            OB_SURFACE_TYPE_DESKTOP, OB_SURFACE_TYPE_DOCK,
            OB_SURFACE_TYPE_TOOLBAR, OB_SURFACE_TYPE_MENU,
            OB_SURFACE_TYPE_UTILITY, OB_SURFACE_TYPE_SPLASH,
            OB_SURFACE_TYPE_DIALOG, OB_SURFACE_TYPE_NORMAL
        };
        size_t i;
        guint t;

        /* the first one it names that we know */
        info->has_type = FALSE;
        for (i = 0; i < xw->window_type_len && !info->has_type; ++i)
            for (t = ATOM_TYPE_DESKTOP; t <= ATOM_TYPE_NORMAL; ++t)
                if (has_atom(&xw->window_type[i], 1, t)) {
                    info->has_type = TRUE;
                    info->type = types[t];
                    break;
                }
    }
    if (fields & OB_SURFACE_INFO_PARENT) {
        WlrSurface *p = xw->parent ? xw->parent->data : NULL;
        info->has_parent = p != NULL;
        info->parent = p ? lw_surface_id(p) : OB_SURFACE_NONE;
        info->parent_is_group = FALSE;
    }
    if ((fields & OB_SURFACE_INFO_SIZE) && xw->size_hints) {
        const xcb_size_hints_t *h = xw->size_hints;

        info->size_hints = TRUE;
        info->has_position = !!(h->flags & (XCB_ICCCM_SIZE_HINT_US_POSITION |
                                            XCB_ICCCM_SIZE_HINT_P_POSITION));
        info->has_size = !!(h->flags & (XCB_ICCCM_SIZE_HINT_US_SIZE |
                                        XCB_ICCCM_SIZE_HINT_P_SIZE));
        RECT_SET(info->want, xw->x, xw->y, xw->width, xw->height);
        if (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE)
            SIZE_SET(info->min, h->min_width, h->min_height);
        if ((h->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) &&
            h->max_width > 0 && h->max_height > 0)
            SIZE_SET(info->max, h->max_width, h->max_height);
        if (h->flags & XCB_ICCCM_SIZE_HINT_BASE_SIZE)
            SIZE_SET(info->base, h->base_width, h->base_height);
        if ((h->flags & XCB_ICCCM_SIZE_HINT_P_RESIZE_INC) &&
            h->width_inc > 0 && h->height_inc > 0)
            SIZE_SET(info->inc, h->width_inc, h->height_inc);
        if ((h->flags & XCB_ICCCM_SIZE_HINT_P_ASPECT) &&
            h->min_aspect_den > 0 && h->max_aspect_den > 0)
        {
            info->min_ratio = (gfloat)h->min_aspect_num / h->min_aspect_den;
            info->max_ratio = (gfloat)h->max_aspect_num / h->max_aspect_den;
        }
        if (h->flags & XCB_ICCCM_SIZE_HINT_P_WIN_GRAVITY) {
            info->has_gravity = TRUE;
            info->gravity = h->win_gravity;
        }
    } else if (fields & OB_SURFACE_INFO_SIZE) {
        info->has_size = TRUE;
        RECT_SET(info->want, xw->x, xw->y, xw->width, xw->height);
    }
    if ((fields & OB_SURFACE_INFO_HINTS) && xw->hints) {
        const xcb_icccm_wm_hints_t *h = xw->hints;

        info->hints = TRUE;
        if (h->flags & XCB_ICCCM_WM_HINT_INPUT)
            info->accepts_focus = !!h->input;
        info->urgent = !!(h->flags & XCB_ICCCM_WM_HINT_X_URGENCY);
        if (h->flags & XCB_ICCCM_WM_HINT_STATE) {
            info->has_initial_state = TRUE;
            info->starts_iconic =
                h->initial_state == XCB_ICCCM_WM_STATE_ICONIC;
        }
    }
    if (fields & OB_SURFACE_INFO_PROTOCOLS) {
        info->takes_focus = has_atom(xw->protocols, xw->protocols_len,
                                     ATOM_TAKE_FOCUS);
        info->can_close = TRUE;
        /* the xwm pings, not the core */
        info->can_ping = FALSE;
        info->pid = xw->pid;
    }
    if (fields & OB_SURFACE_INFO_DECOR) {
        if (xw->decorations & (WLR_XWAYLAND_SURFACE_DECORATIONS_NO_TITLE |
                               WLR_XWAYLAND_SURFACE_DECORATIONS_NO_BORDER))
        {
            info->decor_hints.flags = OB_MWM_FLAG_DECORATIONS;
            info->decor_hints.decorations =
                (xw->decorations & WLR_XWAYLAND_SURFACE_DECORATIONS_NO_BORDER)
                ? 0 : OB_MWM_DECOR_BORDER;
        }
    }
    if ((fields & OB_SURFACE_INFO_STRUT) && xw->strut_partial) {
        const xcb_ewmh_wm_strut_partial_t *p = xw->strut_partial;
        STRUT_PARTIAL_SET(info->strut, p->left, p->top, p->right, p->bottom,
                          p->left_start_y, p->left_end_y,
                          p->top_start_x, p->top_end_x,
                          p->right_start_y, p->right_end_y,
                          p->bottom_start_x, p->bottom_end_x);
    }
    if (fields & OB_SURFACE_INFO_STATES) {
        info->states = 0;
        if (xw->maximized_horz)
            info->states |= OB_SURFACE_STATE_MAXIMIZED_HORZ;
        if (xw->maximized_vert)
            info->states |= OB_SURFACE_STATE_MAXIMIZED_VERT;
        if (xw->fullscreen) info->states |= OB_SURFACE_STATE_FULLSCREEN;
        if (xw->minimized) info->states |= OB_SURFACE_STATE_ICONIC;
        if (xw->modal) info->states |= OB_SURFACE_STATE_MODAL;
        info->states |= s->initial_states;
    }
    if (fields & OB_SURFACE_INFO_STARTUP) {
        g_free(info->startup_id);
        info->startup_id = g_strdup(xw->startup_id);
    }
    if (fields & OB_SURFACE_INFO_GEOMETRY) {
        info->has_area = s->mapped;
        RECT_SET(info->area, xw->x, xw->y, MAX(xw->width, 1),
                 MAX(xw->height, 1));
        info->border = 0;
        info->argb = xw->has_alpha;
    }
}

void lw_xw_workareas(const Rect *areas, guint n)
{
    struct wlr_box *boxes;
    guint i;

    if (!xwayland || !xwayland->xwm || !n) return;
    boxes = g_new(struct wlr_box, n);
    for (i = 0; i < n; ++i) {
        boxes[i].x = areas[i].x;
        boxes[i].y = areas[i].y;
        boxes[i].width = areas[i].width;
        boxes[i].height = areas[i].height;
    }
    wlr_xwayland_set_workareas(xwayland, boxes, n);
    g_free(boxes);
    /* it may be another one in the configuration */
    lw_xw_main_monitor(FALSE);
}

void lw_xwayland_startup(void)
{
    xwayland = wlr_xwayland_create(lw_display, lw_compositor, TRUE);
    if (!xwayland) {
        g_message("Xwayland could not start; X11 clients won't run");
        return;
    }
    new_surface.notify = xwayland_new_surface;
    wl_signal_add(&xwayland->events.new_surface, &new_surface);
    ready.notify = xwayland_ready;
    wl_signal_add(&xwayland->events.ready, &ready);
    xwayland->user_event_handler = xwm_event;
    server_start.notify = xwayland_start;
    wl_signal_add(&xwayland->server->events.start, &server_start);
    /* for what the user starts from here */
    g_setenv("DISPLAY", xwayland->display_name, TRUE);
    g_message("X11 clients on DISPLAY=%s", xwayland->display_name);
}

void lw_xwayland_shutdown(void)
{
    if (!xwayland) return;
    wl_list_remove(&new_surface.link);
    wl_list_remove(&ready.link);
    wl_list_remove(&server_start.link);
    wlr_xwayland_destroy(xwayland);
    xwayland = NULL;
}

#else /* !USE_XWAYLAND */

void lw_xwayland_startup(void) {}
void lw_xwayland_shutdown(void) {}
WlrSurface *lw_xw_surface_of(struct wlr_surface *ws) { return NULL; }
struct wlr_surface *lw_xw_wl(WlrSurface *s) { return NULL; }
gboolean lw_xw_names(WlrSurface *s, const gchar **title,
                     const gchar **app_id) { return FALSE; }
void lw_xw_configure(WlrSurface *s) {}
void lw_xw_activate(WlrSurface *s, gboolean active) {}
void lw_xw_close(WlrSurface *s) {}
void lw_xw_kill(WlrSurface *s) {}
void lw_xw_set_states(WlrSurface *s, ObSurfaceStates states) {}
void lw_xw_read_icons(WlrSurface *s) {}
void lw_xw_info(WlrSurface *s, ObSurfaceInfoFields fields,
                ObSurfaceInfo *info) {}
void lw_xw_workareas(const Rect *areas, guint n) {}
void lw_xw_main_monitor(gboolean again) {}

#endif
