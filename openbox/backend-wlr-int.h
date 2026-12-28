/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-int.h for the Lumen window manager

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

/* What the wlroots backend's files share. Only backend-wlr*.c include this.

   Lumen is the compositor here: one wl_display, wlroots' scene graph for
   what is on screen, and the core's decisions carried out on scene nodes.
   The scene has one tree per canvas layer, bottom to top: the desktop,
   the windows (frames and what they hold, stacked by restack()), panels,
   popups, menus and overlays. */

#ifndef __backend_wlr_int_h
#define __backend_wlr_int_h

#include "backend.h"
#include "obrender/render.h"

#include <wayland-server-core.h>
#include <wlr/types/wlr_scene.h>

struct wlr_xdg_toplevel;
struct wlr_xdg_toplevel_decoration_v1;
struct wlr_surface;
struct wlr_output;
struct wlr_xwayland_surface;
struct wlr_compositor;

/* as good as opaque, but what is under it is drawn too */
#define SOLID 0.9999f

typedef struct _WlrCanvas WlrCanvas;
typedef struct _WlrSurface WlrSurface;
typedef struct _WlrGlass WlrGlass;
typedef struct _WlrShadow WlrShadow;
typedef struct _WlrCorners WlrCorners;
typedef struct _WlrDim WlrDim;

/*! The scene's layers, bottom first. */
typedef enum {
    WLR_LAYER_DESKTOP,
    WLR_LAYER_WINDOWS,
    WLR_LAYER_PANEL,
    WLR_LAYER_POPUP,
    WLR_LAYER_MENU,
    WLR_LAYER_OVERLAY,
    WLR_NUM_LAYERS
} WlrLayer;

/*! What a scene node's data points to, so input can find its owner. */
typedef enum {
    WLR_NODE_CANVAS = 1,
    WLR_NODE_SURFACE,
    WLR_NODE_LAYER              /* a layer-shell surface or its popups */
} WlrNodeKind;

typedef struct _WlrNodeData {
    WlrNodeKind kind;
} WlrNodeData;

struct _WlrCanvas {
    WlrNodeData node;           /* first: the tree's node data */
    ObCanvasLayer layer;
    ObCanvasFlags flags;
    WlrCanvas *parent;
    GSList *children;
    WlrSurface *owner;          /* a decoration's client */
    /* everything it shows, moved and stacked as one; the client of a
       decoration goes in it too, above the decoration's pictures */
    struct wlr_scene_tree *tree;
    /* inside the border: what it shows, its children and a client */
    struct wlr_scene_tree *content;
    struct wlr_scene_rect *fill;        /* canvas_fill */
    /* the same for OB_CANVAS_UNDER_CLIENT: only right of the client and
       below it */
    struct wlr_scene_rect *beside[2];
    struct wlr_scene_buffer *picture;   /* canvas_present */
    /* what was presented, whole, and what of it is cut out of the picture
       while the frame is see-through, under what is drawn over it. drawn
       counts, in the outermost canvas, what was drawn in it; cut_at is what
       that was when it was cut */
    struct wlr_buffer *image;
    pixman_region32_t cut;
    guint drawn, cut_at;
    struct wlr_scene_rect *border[4];   /* canvas_set_border */
    guint32 fill_argb;          /* of fill or beside, without the opacity */
    WlrGlass *glass;            /* blurs what is under it, or NULL */
    WlrShadow *shadow;
    WlrCorners *corners;
    WlrDim *dim;                /* a window without the focus */
    /* canvas_set_effects: where they go, if they were asked for */
    gboolean dressed;
    Rect body;
    gint body_radius;
    gint border_width;
    guint32 border_argb;
    gint edge_width;            /* canvas_set_edge */
    guint32 edge_argb;
    gint x, y, width, height;
    gboolean shown;
    gboolean minimized;         /* it was hidden for that */
    gboolean opened;            /* a frame that showed before */
    /* where it takes input, relative to it; NULL for all of it */
    GArray *input;
    ObCursor cursor;
    gboolean opacity_set;
    gfloat opacity;
    gboolean glass_window; /* a glass theme's: blur what is behind */
    /* OB_CANVAS_DIALOG: the client it is, to the core, and what it says
       about itself */
    WlrSurface *dialog;
    gchar *title;
    gint dialog_width, dialog_height;
    ObSurfaceId dialog_parent;
    gboolean dialog_modal;
};

struct _WlrSurface {
    WlrNodeData node;
    GSList *watches;            /* lw_commits_watch */
    /* one of these: an xdg toplevel, an X11 client through Xwayland, or a
       dialog of the core's own */
    struct wlr_xdg_toplevel *toplevel;
    struct wlr_xwayland_surface *xw;
    struct wlr_xdg_toplevel_decoration_v1 *decoration;
    WlrCanvas *dialog;
    struct wlr_scene_tree *tree;        /* the client's surfaces */
    WlrCanvas *frame;
    WlrGlass *glass;                    /* blurs what is under it, or NULL */
    gboolean mapped, managed, shown;
    gboolean internal;                  /* the core takes its keys */
    /* the size the core configured, and where the client sits in its frame */
    gint x, y, width, height;
    ObSurfaceStates states;
    /* states it asked for before it first showed */
    ObSurfaceStates initial_states;
    /*! It asked for the focus before the core had taken it */
    gboolean asked_activation;
    /* the size limits the core last heard of */
    gint min_width, min_height, max_width, max_height;
    /* how much of an X11 one, on its left, right, top and bottom, isn't its
       body, as it says itself (_GTK_FRAME_EXTENTS) */
    gint around[4];
    guint32 size_serial;    /* of the last size an XDG client was told */

    struct wl_listener map, unmap, commit, destroy;
    struct wl_listener request_move, request_resize, request_maximize;
    struct wl_listener request_fullscreen, request_minimize;
    struct wl_listener set_title, set_app_id, set_parent;
    struct wl_listener tree_destroy;
    /* X11 clients */
    struct wl_listener associate, dissociate, request_configure;
    struct wl_listener request_activate, set_hints, set_decorations;
    struct wl_listener set_override_redirect;
    /* waiting for the answer to a ping */
    struct wl_event_source *ping_check;
    struct wl_listener ping_timeout;
    guint32 ping_serial;
    guint kill_later;                   /* its client is to be killed */
    guint icon_later;                   /* its icon is to be read again */
    /* an X11 one's icons, as last read; whether they are being read, and
       have changed since */
    ObIcon *icons;
    guint n_icons;
    gboolean icons_reading, icons_changed;
};

/* backend-wlr.c */
extern const ObBackendEvents *lw_events;
extern struct wl_display *lw_display;
extern struct wlr_scene *lw_scene;
extern struct wlr_scene_tree *lw_layers[WLR_NUM_LAYERS];
extern struct wlr_seat *lw_seat;
extern struct wlr_output_layout *lw_layout;
extern struct wlr_compositor *lw_compositor;
guint32 lw_now(void);
/*! Lumen can't go on: it ends, with an error, once it is back in its loop. */
void lw_give_up(void);
/*! Start one event for the core, and end it. */
void lw_begin(guint32 time);
void lw_end(void);

/* backend-wlr-outputs.c: the monitors */
struct wlr_backend;
struct wlr_allocator;
struct wlr_renderer;
void lw_outputs_startup(struct wlr_backend *backend,
                        struct wlr_allocator *allocator,
                        struct wlr_renderer *renderer);
void lw_outputs_shutdown(void);
/*! Whether the core hears of changes: not before it has the screen. */
void lw_outputs_tell(gboolean tell);
/*! The user is back from another console: the outputs go on. */
void lw_outputs_back(void);
/*! Draws all of them, or else only tells clients to go on. */
void lw_outputs_go_on(gboolean draw);
/*! Turns a monitor off to save power, or on again. It keeps its place in the
  layout, and the windows theirs on it. */
void lw_output_power(struct wlr_output *output, gboolean on);
/*! Somebody is there: turns on all that lw_output_power() turned off. */
void lw_outputs_wake(void);
guint lw_output_count(void);
void lw_output_area(guint output, Rect *area);
/*! The connector of one, as "DP-1"; NULL if there is none. */
const gchar *lw_output_name(guint output);
void lw_layout_size(gint *width, gint *height);

/* backend-wlr-welcome.c: the login screen's picture, until there is a
   wallpaper; all of these do nothing when there is no such picture, or no
   longer */
void lw_welcome_startup(void);
void lw_welcome_shutdown(void);
/*! An output is about to show this part of the layout, or never will again. */
void lw_welcome_place(struct wlr_output *output, const Rect *area);
void lw_welcome_forget(const struct wlr_output *output);
/*! An output is about to be drawn. */
void lw_welcome_frame(void);
/*! There is a wallpaper more. */
void lw_welcome_wallpaper(void);
/*! The session starts locked: the picture is on the lock's cover, in TREE,
  and stays until it is unlocked. */
void lw_welcome_cover(struct wlr_scene_tree *tree);
void lw_welcome_uncover(void);

/* backend-wlr-canvas.c: what the core draws */
/*! A copy of a picture, for the scene. */
struct wlr_buffer;
struct wlr_buffer *lw_image_buffer(const ObImage *img);
WlrLayer lw_canvas_layer(ObCanvasLayer layer);
ObCanvasId lw_canvas_new(ObCanvasLayer layer, ObSurfaceId owner,
                          ObCanvasFlags flags);
ObCanvasId lw_canvas_new_child(ObCanvasId parent, ObCanvasFlags flags);
void lw_canvas_free(ObCanvasId c);
/*! Whether c is a canvas not freed yet. */
gboolean lw_canvas_alive(guintptr c);
void lw_canvas_each(void (*f)(WlrCanvas *c));
gboolean lw_canvas_has_alpha(ObCanvasId c);
void lw_canvas_place(ObCanvasId c, const Rect *outer, const Rect *inner);
void lw_canvas_move(ObCanvasId c, gint x, gint y);
void lw_canvas_resize(ObCanvasId c, gint width, gint height);
void lw_canvas_show(ObCanvasId c, gboolean show);
void lw_canvas_present(ObCanvasId c, const ObImage *img, const Rect *damage);
void lw_canvas_fill(ObCanvasId c, guint32 argb);
void lw_canvas_set_border(ObCanvasId c, gint width, guint32 argb);
void lw_canvas_set_edge(ObCanvasId c, gint width, guint32 argb);
void lw_canvas_set_outline(ObCanvasId c, const ObImage *mask);
void lw_canvas_set_input(ObCanvasId c, const Rect *rects, guint n);
void lw_canvas_set_strut(ObCanvasId c, const StrutPartial *strut);
void lw_canvas_set_shape(ObCanvasId c, const Rect *inner, gboolean bounding,
                          gboolean input, const Rect *rects, guint n);
void lw_canvas_set_opacity(ObCanvasId c, gboolean set, guint32 opacity);
void lw_canvas_set_glass(ObCanvasId frame, gboolean glass);
/*! Gives a frame's opacity to its client's surfaces, but not to their popups,
  and to its decoration: wlroots takes it from a surface on every commit, and
  what is painted later starts opaque. */
void lw_frame_apply_opacity(WlrCanvas *frame);
/*! Keeps a client's surface, and its subsurfaces, from hiding what is under it
  as they commit while the frame is see-through. To be called once the scene
  tree that shows them is there, and undone when it goes. */
void lw_commits_watch(WlrSurface *s, struct wlr_surface *surface);
void lw_commits_unwatch(WlrSurface *s);
void lw_dialog_set_title(ObCanvasId c, const gchar *title);
void lw_dialog_set_size(ObCanvasId c, gint width, gint height,
                         gboolean managed);
void lw_dialog_set_parent(ObCanvasId c, ObSurfaceId parent,
                           ObSurfaceId group, gboolean modal);
/*! Whether a point, relative to the canvas, is where it takes input. */
gboolean lw_canvas_accepts(WlrCanvas *c, gint x, gint y);
/*! The canvas's position in layout coordinates. */
void lw_canvas_layout_pos(WlrCanvas *c, gint *x, gint *y);

/* backend-wlr-effects.c: what picom does on X11; without the GLES2 renderer
   these do nothing */
void lw_effects_startup(struct wlr_renderer *renderer,
                        struct wlr_allocator *allocator);
void lw_effects_shutdown(void);
/*! Right before and after an output is drawn. */
void lw_effects_before(struct wlr_scene_output *output);
void lw_effects_after(struct wlr_scene_output *output);
/*! Frosted glass, a shadow and round corners for a canvas, or a client and
  its frame, as large as it is now, if it is one that has them. */
void lw_dress(WlrCanvas *c);
void lw_dress_client(WlrSurface *s);
void lw_undress(WlrCanvas *c);
gboolean lw_canvas_set_effects(ObCanvasId c, const Rect *body, gint radius);
/*! Glass for a popup that isn't the core's, at the bottom of its tree. */
void lw_glass_popup(struct wlr_scene_tree *tree, WlrGlass **glass, gint width,
                    gint height);
/*! A window's frame went elsewhere, with the same size: it flows after. */
void lw_silk_moved(WlrCanvas *c, gint from_x, gint from_y);
void lw_silk_stop(WlrCanvas *c);
/*! A client closed its window, whose frame still shows: it turns to dust, or
  sinks if it is the start menu. */
void lw_dust_closing(WlrSurface *s);
/*! A window opens: no dust over it. */
void lw_dust_cut(WlrCanvas *c);
/*! A canvas is about to be hidden, or shown: a minimized window goes to the
  taskbar, and comes back from it; others, and popups, fade. */
void lw_fly_hiding(WlrCanvas *c);
void lw_fly_showing(WlrCanvas *c);
/*! The same for the tree of a popup that isn't the core's: it shows now, or is
  about to go. WHO tells it from others, and APP is its class, or NULL. */
void lw_fade_in(struct wlr_scene_tree *tree, gconstpointer who,
                const gchar *app);
void lw_fade_out(struct wlr_scene_tree *tree, gconstpointer who,
                 const gchar *app);
/*! A frame, or a part of one, is about to have another size; and it all has
  it: it goes from one to the other. */
void lw_size_changing(WlrCanvas *c);
void lw_size_changed(WlrCanvas *c);

/* backend-wlr-surface.c: xdg toplevels and the dialogs the core makes */
void lw_surfaces_startup(void);
void lw_surfaces_shutdown(void);
/*! The surface a wlr_surface belongs to, or NULL. */
WlrSurface *lw_surface_of(struct wlr_surface *s);
/*! Shows a popup in its parent's tree and configures it when it is ready,
  kept inside BOX (from its parent; NULL: anywhere). */
struct wlr_xdg_popup;
void lw_popup_new(struct wlr_xdg_popup *popup, struct wlr_scene_tree *parent,
                  const struct wlr_box *box);
/* what backend-wlr-xwayland.c shares with the xdg toplevels */
WlrSurface *lw_surface_new(void);
void lw_surface_free(WlrSurface *s);
WlrSurface *lw_surface_lookup(ObSurfaceId id);
ObSurfaceId lw_surface_id(WlrSurface *s);
void lw_surface_changed(WlrSurface *s, ObSurfaceInfoFields fields);
/*! The same of its icon, which the core hears of a moment later: reading one
  takes a while, and a client may change it all the time. */
void lw_surface_icon_changed(WlrSurface *s);
void lw_surface_mapped(WlrSurface *s);
void lw_surface_unmapped(WlrSurface *s);
void lw_surface_request_move(WlrSurface *s);
void lw_surface_request_resize(WlrSurface *s, guint32 edges);
/*! first and second: one state each, as the core takes them */
void lw_surface_request_states(WlrSurface *s, ObSurfaceStates first,
                               ObSurfaceStates second, gboolean on);
void lw_surface_send_geometry(ObSurfaceId s, const Rect *area, gint border);
/*! The wlr_surface to give the keyboard and pointer to, or NULL. */
struct wlr_surface *lw_surface_wl(WlrSurface *s);
/*! The client in a frame shows another size: fit what is under it. */
void lw_canvas_client_sized(WlrCanvas *frame);
/*! Where in its wl_surface what the user sees as the window is, without the
  shadows it may draw around it. FALSE if it shows nothing. */
/*! It drew the last size it was told. */
gboolean lw_surface_caught_up(WlrSurface *s);
/*! Nothing new is to be shown: a window is about to draw its new size. */
gboolean lw_sizing_holds(void);
void lw_sizing_committed(WlrSurface *s);
gboolean lw_sync_start(ObSurfaceId s, guint32 counter);
void lw_sync_stop(void);
gboolean lw_surface_visible_box(WlrSurface *s, struct wlr_box *box);
/*! A client's title and app id; FALSE for a dialog of the core's own. */
gboolean lw_surface_names(ObSurfaceId id, const gchar **title,
                          const gchar **app_id);
/*! The output under its middle, or NULL. */
struct wlr_output *lw_surface_output(ObSurfaceId id);
/*! A dialog canvas becomes a surface the core can manage. */
WlrSurface *lw_surface_new_dialog(WlrCanvas *c);
void lw_surface_free_dialog(WlrSurface *s);
ObSurfaceId *lw_existing_surfaces(guint *n);
ObSurfaceKind lw_surface_kind(ObSurfaceId s, ObSurfaceId *icon);
void lw_surface_adopt(ObSurfaceId s, gboolean internal);
void lw_surface_unwatch(ObSurfaceId s, gboolean internal);
void lw_surface_frame(ObSurfaceId s, ObCanvasId frame);
void lw_surface_unframe(ObSurfaceId s, const Rect *area);
void lw_surface_release(ObSurfaceId s, gboolean exiting);
gboolean lw_surface_alive(ObSurfaceId s, gint ignore_hides);
void lw_surface_configure(ObSurfaceId s, const Rect *area);
void lw_surface_show(ObSurfaceId s, gboolean show);
gboolean lw_surface_focus(ObSurfaceId s, guint32 time, gboolean input,
                           gboolean take_focus);
void lw_surface_close(ObSurfaceId s, guint32 time);
void lw_surface_kill(ObSurfaceId s);
void lw_surface_set_states(ObSurfaceId s, ObSurfaceStates states);
void lw_surface_ping(ObSurfaceId s, guint32 serial);
void lw_surface_info(ObSurfaceId s, ObSurfaceInfoFields fields,
                      ObSurfaceInfo *info);
/*! Adds a copy of a picture to the icons in info. */
void lw_info_add_icon(ObSurfaceInfo *info, gint width, gint height,
                      const guint32 *argb);
void lw_restack(guintptr above, const guintptr *top_first, guint n);
/*! The surface that has the keyboard, or NULL. */
WlrSurface *lw_focused_surface(void);

/* backend-wlr.c: the seat's session */

/*! Whether another console shows: nothing drawn would, nor could it. */
gboolean lw_session_away(void);
/*! Switch to another console; FALSE if there is no session that could. */
gboolean lw_change_vt(guint vt);

/* backend-wlr-input.c: the seat, keyboards, the pointer and bindings */
void lw_input_startup(struct wlr_backend *backend);
/*! Keys aren't listened to any more, as they are let go of on the way out. */
void lw_keyboards_shutdown(void);
void lw_input_shutdown(void);
/*! The user went to another console: the keys and buttons down are let go. */
void lw_input_away(void);
gboolean lw_grab_pointer(gboolean grab, gboolean owner_events,
                          gboolean confine, ObCursor cursor, guint32 time);
gboolean lw_grab_keyboard(gboolean grab, guint32 time);
/*! X's number for a button of the kernel's (BTN_LEFT is 1), which is how the
  core counts them; 0 for those it has no use for. */
guint lw_x_button(guint32 code);
/*! The picture of the ordinary pointer, or NULL. */
struct wlr_xcursor_image *lw_default_cursor(void);
guint lw_modkey_mask(ObModkey key);
guint lw_only_modmasks(guint state);
void lw_keymap_reload(void);
gboolean lw_key_named(const gchar *name, guint *keycode);
void lw_bind_key(guint keycode, guint mods);
void lw_unbind_all_keys(void);
void lw_bind_button(guintptr over, guint button, guint mods, gboolean hold,
                     ObCursor cursor);
void lw_unbind_button(guintptr over, guint button, guint mods);
void lw_pass_click(guint32 time);
gboolean lw_pointer_position(gint *x, gint *y);
void lw_pointer_warp(gint x, gint y, gboolean swallow);
void lw_set_cursor(ObCanvasId c, ObCursor cursor);
/*! Give the keyboard to a client's surface, or to nobody. A layer surface
  holding it keeps it until it lets go. */
void lw_keyboard_focus(struct wlr_surface *s);
/*! A layer surface took the keyboard or let go of it. */
void lw_keyboard_refocus(void);
/*! Look at what is under the pointer again (it moved, or the scene
  changed under it). */
void lw_pointer_refresh(guint32 time);
/*! Something that held the pointer or the keyboard went away. */
void lw_input_forget(guintptr id);
/*! Whether clients don't get the pointer or the keyboard: the core has them
  (a grab, or a press on something of its own), or the screen is locked. */
gboolean lw_input_taken(void);
void lw_cursor_at(gdouble *x, gdouble *y);
/*! Put the pointer somewhere, whatever holds it, and tell who is there. */
void lw_cursor_place(gdouble x, gdouble y);

/* backend-wlr-idle.c: whether somebody is there */
struct wlr_input_device;
void lw_idle_startup(struct wlr_backend *backend);
void lw_idle_shutdown(void);
/*! Somebody did something. */
void lw_idle_activity(void);
/*! What this device says is activity; the backend's own are watched already. */
void lw_idle_watch(struct wlr_input_device *dev);

/* backend-wlr-constraints.c: pointer capture */
void lw_constraints_startup(void);
void lw_constraints_shutdown(void);
/*! Begin or end holding the pointer, after it moved or what has it or the
  keyboard changed. */
void lw_constraints_check(void);
/*! The same, once the core is done with what it is doing. */
void lw_constraints_check_later(void);
/*! Where the pointer may go from x, y on its way to to_x, to_y; FALSE if it
  may not move. */
gboolean lw_constrain_motion(gdouble x, gdouble y, gdouble *to_x,
                             gdouble *to_y);
/*! Tell the client under the pointer how far the device moved, and how far
  before acceleration. */
/*! Where a surface shows on the layout; FALSE if it doesn't. */
gboolean lw_surface_place(struct wlr_surface *s, gint *x, gint *y);
void lw_relative_motion(guint32 time, gdouble dx, gdouble dy, gdouble raw_dx,
                        gdouble raw_dy);
/*! What the core gave the keyboard, whoever holds it now. */
struct wlr_surface *lw_keyboard_given(void);
/*! The screen was locked (lw_locked() already says so): what was going on is
  cancelled, and only lock surfaces get input until it is unlocked. */
void lw_input_lock(void);
void lw_input_unlock(void);

/* backend-wlr-layer.c: layer-shell */
void lw_layers_startup(void);
void lw_layers_shutdown(void);
/*! The layer surface that has the keyboard, or NULL; exclusive: it keeps
  it, and key bindings don't fire. */
struct wlr_surface *lw_layer_keyboard(gboolean *exclusive);
/*! A press on s, a layer surface, or elsewhere for NULL. */
void lw_layer_clicked(struct wlr_surface *s);
guint lw_reserved_edges(const StrutPartial **edges);
/*! Whether all the monitors that are on have a wallpaper. */
gboolean lw_layers_wallpapers(void);
/*! The monitors changed: close what was on the ones that are off, and place
  the rest again. Returns whether the reserved edges changed; the caller
  tells the core. */
gboolean lw_layers_outputs_changed(void);

/* backend-wlr-lock.c: the screen lock */
struct wlr_backend;
void lw_lock_startup(struct wlr_backend *backend);
void lw_lock_shutdown(void);
/*! Starts what unlocks a session that started locked. */
void lw_lock_run(void);
/*! The session is locked: nothing but lock surfaces shows or gets input. */
gboolean lw_locked(void);
struct wlr_surface *lw_lock_surface_at(gdouble x, gdouble y, gdouble *sx,
                                       gdouble *sy);
/*! The lock surface to give the keyboard to: the one on the pointer's
  output, or the first; NULL while there is none. */
struct wlr_surface *lw_lock_keyboard(void);

/* backend-wlr-xwayland.c: X11 clients; without Xwayland support these do
   nothing */
void lw_xwayland_startup(void);
void lw_xwayland_shutdown(void);
WlrSurface *lw_xw_surface_of(struct wlr_surface *ws);
struct wlr_surface *lw_xw_wl(WlrSurface *s);
gboolean lw_xw_names(WlrSurface *s, const gchar **title,
                     const gchar **app_id);
void lw_xw_configure(WlrSurface *s);
void lw_xw_activate(WlrSurface *s, gboolean active);
void lw_xw_close(WlrSurface *s);
void lw_xw_kill(WlrSurface *s);
void lw_xw_set_states(WlrSurface *s, ObSurfaceStates states);
/*! Has its icons read, which lw_xw_info tells once they are; the core hears of
  it then. */
void lw_xw_read_icons(WlrSurface *s);
void lw_xw_info(WlrSurface *s, ObSurfaceInfoFields fields,
                ObSurfaceInfo *info);
gboolean lw_xw_menu_click(const struct wlr_surface *under,
                          guint32 button, guint32 time,
                          gdouble x, gdouble y, gboolean *only);
void lw_xw_workareas(const Rect *areas, guint n);
/*! Tells X11 clients which monitor is the main one; AGAIN if the monitors
  changed, and it may have been lost. */
void lw_xw_main_monitor(gboolean again);

/* backend-wlr-state.c: lumen_state_v1, for the contract tests */
void lw_state_startup(void);
void lw_state_shutdown(void);
void lw_state_stacking(const ObSurfaceId *ids, guint n);
void lw_state_active(ObSurfaceId id);
void lw_state_desktop_count(guint count);
void lw_state_current_desktop(guint desktop);
void lw_state_workareas(const Rect *areas, guint n);
void lw_state_surface_desktop(ObSurfaceId id, guint desktop);
void lw_state_surface_titles(ObSurfaceId id, const gchar *title,
                             const gchar *icon);
void lw_state_surface_extents(ObSurfaceId id, const Strut *e);
/*! s is gone; its id may come back for another */
void lw_state_forget(ObSurfaceId id);

/* backend-wlr-toplevels.c: what taskbars see */
void lw_toplevels_startup(void);
void lw_toplevels_shutdown(void);
void lw_publish_clients(const ObSurfaceId *ids, guint n);
void lw_publish_stacking(const ObSurfaceId *ids, guint n);
void lw_publish_active(ObSurfaceId id);
void lw_publish_surface_titles(ObSurfaceId id, const gchar *title,
                               const gchar *icon);
/*! Windows or monitors moved: look again which window is on which. */
void lw_toplevels_place(void);
void lw_toplevel_app_id(ObSurfaceId id, const gchar *app_id);
void lw_toplevel_states(ObSurfaceId id, ObSurfaceStates states);

#endif
