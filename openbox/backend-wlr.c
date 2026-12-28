/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr.c for the Lumen window manager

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

/* The wlroots backend: Lumen as a Wayland compositor. This file starts the
   display and the scene, and runs wlroots' event loop inside
   the core's GLib main loop. */

#include "backend-wlr-int.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>

#include <wlr/config.h>
#include <wlr/backend.h>
#if WLR_HAS_LIBINPUT_BACKEND
#include <wlr/backend/libinput.h>
#endif
#include <wlr/backend/multi.h>
#if WLR_HAS_SESSION
#include <wlr/backend/session.h>
#endif
#include <drm_fourcc.h>
#include <wlr/render/allocator.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_security_context_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/util/log.h>

const ObBackendEvents *lw_events = NULL;
struct wl_display *lw_display = NULL;
struct wlr_scene *lw_scene = NULL;
struct wlr_scene_tree *lw_layers[WLR_NUM_LAYERS];

static struct wlr_backend *backend;     /* NULL once it is gone */
/* the seat's, NULL without one (nested, headless) */
static struct wlr_session *session;
static struct wl_listener backend_destroy, renderer_lost;
static struct wl_listener session_active, session_destroy;
static GList *screens;          /* wl_listener, for each backend with outputs */
static gboolean lost;           /* there is nothing to show anything on */
static struct wlr_renderer *renderer;
static struct wlr_allocator *allocator;
static struct wlr_security_context_manager_v1 *security_contexts;
struct wlr_output_layout *lw_layout;
struct wlr_compositor *lw_compositor;
static gchar *running_pid_file;  /* for --reconfigure and --exit */
static gulong serial = 1;

guint32 lw_now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void lw_begin(guint32 time)
{
    lw_events->begin(time ? time : lw_now(), serial);
}

void lw_end(void)
{
    lw_events->end();
}

/* sandboxed clients */

/* What reads or drives other clients, or draws over them. */
static const char *const privileged_globals[] = {
    "wp_security_context_manager_v1",
    "zwlr_screencopy_manager_v1",
    "zwlr_data_control_manager_v1",
    "zwp_virtual_keyboard_manager_v1",
    "zwlr_virtual_pointer_manager_v1",
    "zwlr_layer_shell_v1",
    "zwlr_foreign_toplevel_manager_v1",
    "zwlr_output_manager_v1",
    "zwlr_output_power_manager_v1",
    "ext_session_lock_manager_v1",
    "lumen_state_v1",
    NULL
};

/*! Hides the privileged globals from the clients a sandbox connected through
  wp_security_context_v1; every other client sees all of them. */
static bool global_filter(const struct wl_client *client,
                          const struct wl_global *global, void *data)
{
    const char *name = wl_global_get_interface(global)->name;
    gint i;

    if (!wlr_security_context_manager_v1_lookup_client(
            security_contexts, (struct wl_client*)client))
        return true;
    for (i = 0; privileged_globals[i]; ++i)
        if (!strcmp(name, privileged_globals[i]))
            return false;
    return true;
}

/* the seat: other consoles, and losing it */

gboolean lw_session_away(void)
{
#if WLR_HAS_SESSION
    return session && !session->active;
#else
    return FALSE;
#endif
}

gboolean lw_change_vt(guint vt)
{
    if (!session) return FALSE;
#if WLR_HAS_SESSION
    if (!wlr_session_change_vt(session, vt))
        g_message("Could not switch to console %u", vt);
#endif
    return TRUE;
}

static void handle_session_active(struct wl_listener *l, void *data)
{
    /* wlroots' own backends heard of it first: the outputs are back */
    if (lw_session_away()) {
        lw_input_away();
        return;
    }
    lw_idle_activity();
    lw_outputs_back();
}

/*! It can't go on; source_dispatch() tells the core, once wlroots is done. */
static void lose(const gchar *what)
{
    if (!lost) g_message("wlroots lost its %s", what);
    lost = TRUE;
}

void lw_give_up(void)
{
    lost = TRUE;
}

static void forget(struct wl_listener *l)
{
    wl_list_remove(&l->link);
    wl_list_init(&l->link);
}

static void handle_session_destroy(struct wl_listener *l, void *data)
{
    forget(&session_active);
    forget(&session_destroy);
    session = NULL;
    lose("session");
}

static void handle_renderer_lost(struct wl_listener *l, void *data)
{
    lose("GPU");
}

static void screen_free(gpointer l)
{
    wl_list_remove(&((struct wl_listener*)l)->link);
    g_free(l);
}

static void handle_screen_destroy(struct wl_listener *l, void *data)
{
    screens = g_list_remove(screens, l);
    screen_free(l);
    if (!screens) lose("screen");
}

static void screen_watch(struct wlr_backend *b, void *data)
{
    struct wl_listener *l;

#if WLR_HAS_LIBINPUT_BACKEND
    if (wlr_backend_is_libinput(b)) return;
#endif
    l = g_new0(struct wl_listener, 1);
    l->notify = handle_screen_destroy;
    wl_signal_add(&b->events.destroy, l);
    screens = g_list_prepend(screens, l);
}

/*! Takes everyone off a signal that is about to be freed. */
static void signal_clear(struct wl_signal *s)
{
    while (!wl_list_empty(&s->listener_list)) {
        struct wl_list *link = s->listener_list.next;
        wl_list_remove(link);
        wl_list_init(link);
    }
}

static void handle_backend_destroy(struct wl_listener *l, void *data)
{
    signal_clear(&backend->events.new_input);
    signal_clear(&backend->events.new_output);
    forget(&backend_destroy);
    backend = NULL;
    lose("backend");
}

/*! Watches for the end of what the backend runs on. WLR_BACKENDS makes one
  that stays when all in it are gone, so those are watched too. */
static void watch_backend(void)
{
    backend_destroy.notify = handle_backend_destroy;
    wl_signal_add(&backend->events.destroy, &backend_destroy);
    renderer_lost.notify = handle_renderer_lost;
    wl_signal_add(&renderer->events.lost, &renderer_lost);
    if (wlr_backend_is_multi(backend))
        wlr_multi_for_each_backend(backend, screen_watch, NULL);

    wl_list_init(&session_active.link);
    wl_list_init(&session_destroy.link);
#if WLR_HAS_SESSION
    if (session) {
        session_active.notify = handle_session_active;
        wl_signal_add(&session->events.active, &session_active);
        session_destroy.notify = handle_session_destroy;
        wl_signal_add(&session->events.destroy, &session_destroy);
    }
#endif
}

static void unwatch_backend(void)
{
    forget(&backend_destroy);
    forget(&renderer_lost);
    forget(&session_active);
    forget(&session_destroy);
    g_list_free_full(screens, screen_free);
    screens = NULL;
}

/* lifetime */

/*! What wlroots says, in a domain of its own: a client that dies is enough
  for an error, so they aren't dialogs like Lumen's messages (debug.c). */
static void log_glib(enum wlr_log_importance level, const char *fmt,
                     va_list args)
{
    /* wlroots hands over all of them */
    if (level > wlr_log_get_verbosity()) return;
    g_logv("wlroots", level == WLR_ERROR ? G_LOG_LEVEL_MESSAGE :
           G_LOG_LEVEL_DEBUG, fmt, args);
}

/*! Where the instance running on a Wayland socket keeps its pid. */
static gchar *pid_file(const gchar *socket)
{
    gchar *base = g_path_get_basename(socket);
    gchar *name = g_strdup_printf("lumen-%s.pid", base);
    gchar *path = g_build_filename(g_get_user_runtime_dir(), name, NULL);

    g_free(base);
    g_free(name);
    return path;
}

static void lw_shutdown(void);

/*! NVIDIA's driver waits for a busy graphics card in a loop that takes most of
  a processor core; told so, it sleeps instead. It reads this once, as the
  renderer starts, and it is taken back so that no program started from here
  inherits it. One that was set outside stays as it is. */
static struct wlr_renderer *create_renderer(struct wlr_backend *b)
{
    const gboolean ours = g_getenv("__GL_YIELD") == NULL;
    struct wlr_renderer *r;

    if (ours) g_setenv("__GL_YIELD", "USLEEP", TRUE);
    r = wlr_renderer_autocreate(b);
    if (ours) g_unsetenv("__GL_YIELD");
    return r;
}

static gboolean lw_startup(const gchar *display, ObStartupFlags flags,
                            const ObBackendEvents *events)
{
    const gchar *socket;
    struct wlr_scene_tree *root;
    gint i;

    lw_events = events;
    /* --reconfigure and --exit only signal the running instance */
    if (flags & OB_STARTUP_REMOTE) return TRUE;
    wlr_log_init(g_getenv("LUMEN_WLR_DEBUG") ? WLR_DEBUG : WLR_ERROR,
                 log_glib);

    lw_display = wl_display_create();
    backend = wlr_backend_autocreate(wl_display_get_event_loop(lw_display),
                                     &session);
    if (!backend) {
        g_message("wlroots could not open a backend");
        return FALSE;
    }
    renderer = create_renderer(backend);
    if (!renderer) {
        g_message("wlroots could not create a renderer");
        return FALSE;
    }
    wlr_renderer_init_wl_display(renderer, lw_display);
    allocator = wlr_allocator_autocreate(backend, renderer);
    if (!allocator) {
        g_message("wlroots could not create an allocator");
        return FALSE;
    }

    lw_compositor = wlr_compositor_create(lw_display, 5, renderer);
    wlr_subcompositor_create(lw_display);
    wlr_data_device_manager_create(lw_display);
    /* what is selected, for the middle button */
    wlr_primary_selection_v1_device_manager_create(lw_display);
    /* tools that copy without a window, like wl-copy */
    wlr_data_control_manager_v1_create(lw_display);

    lw_layout = wlr_output_layout_create(lw_display);
    wlr_xdg_output_manager_v1_create(lw_display, lw_layout);
    wlr_screencopy_manager_v1_create(lw_display);
    security_contexts = wlr_security_context_manager_v1_create(lw_display);
    wl_display_set_global_filter(lw_display, global_filter, NULL);

    lw_scene = wlr_scene_create();
    lw_effects_startup(renderer, allocator);
    lw_outputs_startup(backend, allocator, renderer);
    root = &lw_scene->tree;
    for (i = 0; i < WLR_NUM_LAYERS; ++i)
        lw_layers[i] = wlr_scene_tree_create(root);

    lw_surfaces_startup();
    lw_layers_startup();
    lw_toplevels_startup();
    lw_xwayland_startup();
    lw_state_startup();
    lw_input_startup(backend);
    lw_idle_startup(backend);
    lw_constraints_startup();
    /* over all but the lock */
    lw_welcome_startup();
    /* last, so its tree is above all the others */
    lw_lock_startup(backend);
    watch_backend();

    socket = wl_display_add_socket_auto(lw_display);
    if (!socket) {
        g_message("Could not make a Wayland socket");
        lw_shutdown();
        return FALSE;
    }
    if (!wlr_backend_start(backend)) {
        g_message("wlroots could not start its backend");
        lw_shutdown();
        return FALSE;
    }
    /* what Lumen starts (autostart, actions) runs on this display */
    g_setenv("WAYLAND_DISPLAY", socket, TRUE);
    g_message("Running on WAYLAND_DISPLAY=%s", socket);
    {
        gchar *pid = g_strdup_printf("%d\n", (gint)getpid());
        running_pid_file = pid_file(socket);
        g_file_set_contents(running_pid_file, pid, -1, NULL);
        g_free(pid);
    }

    /* let the outputs come before the core asks about them */
    wl_event_loop_dispatch(wl_display_get_event_loop(lw_display), 0);
    lw_lock_run();
    return TRUE;
}

static void lw_shutdown(void)
{
    if (!lw_display) return;
    unwatch_backend();
    lw_welcome_shutdown();
    lw_effects_shutdown();
    if (running_pid_file) {
        unlink(running_pid_file);
        g_free(running_pid_file);
        running_pid_file = NULL;
    }
    /* virtual keyboards go with their clients, and let go of what is down */
    lw_keyboards_shutdown();
    wl_display_destroy_clients(lw_display);
    /* X11 windows go here, while what they are taken out of is still there */
    lw_xwayland_shutdown();
    lw_constraints_shutdown();
    lw_lock_shutdown();
    lw_idle_shutdown();
    lw_input_shutdown();
    lw_state_shutdown();
    lw_toplevels_shutdown();
    lw_layers_shutdown();
    lw_surfaces_shutdown();
    lw_outputs_shutdown();
    wlr_backend_destroy(backend);
    /* the session goes with the display */
    session = NULL;
    wl_display_destroy(lw_display);
    wlr_scene_node_destroy(&lw_scene->tree.node);
    lw_layout = NULL;           /* it went with the display */
    lw_display = NULL;
}

static gboolean lw_claim_screen(void)
{
    /* the compositor is the window manager */
    lw_outputs_tell(TRUE);
    return TRUE;
}

static void lw_release_screen(void)
{
    lw_outputs_tell(FALSE);
}

typedef struct {
    GSource source;
    gpointer fd;
} WlrSource;

static gboolean source_prepare(GSource *s, gint *timeout)
{
    /* a timer of the core's may have left wlroots something to do once idle,
       such as to draw a frame, and its descriptor says nothing of that. Not
       in a loop within another, where wlroots may be halfway */
    if (!lost && !g_main_depth())
        wl_event_loop_dispatch_idle(wl_display_get_event_loop(lw_display));
    wl_display_flush_clients(lw_display);
    *timeout = -1;
    return lost;
}

static gboolean source_check(GSource *s)
{
    WlrSource *ws = (WlrSource*)s;

    return lost || g_source_query_unix_fd(s, ws->fd) & G_IO_IN;
}

static gboolean source_dispatch(GSource *s, GSourceFunc cb, gpointer data)
{
    if (!lost) {
        wl_event_loop_dispatch(wl_display_get_event_loop(lw_display), 0);
        wl_display_flush_clients(lw_display);
    }
    /* from here, as the main loop runs and wlroots is done */
    if (lost) lw_events->lost();
    return G_SOURCE_CONTINUE;
}

static GSourceFuncs source_funcs = {
    source_prepare, source_check, source_dispatch, NULL
};

static GSource *lw_event_source(void)
{
    GSource *s = g_source_new(&source_funcs, sizeof(WlrSource));
    struct wl_event_loop *loop = wl_display_get_event_loop(lw_display);

    ((WlrSource*)s)->fd =
        g_source_add_unix_fd(s, wl_event_loop_get_fd(loop), G_IO_IN);
    g_source_set_name(s, "wlroots");
    /* what clients do comes before the core's timers */
    g_source_set_priority(s, G_PRIORITY_HIGH);
    return s;
}

static void lw_request_running(guint what)
{
    const gchar *socket = g_getenv("WAYLAND_DISPLAY");
    gchar *path, *text = NULL;
    gint pid = 0;

    if (!socket) socket = "wayland-0";
    path = pid_file(socket);
    if (g_file_get_contents(path, &text, NULL, NULL))
        pid = atoi(text);
    if (pid <= 0)
        g_message("No Lumen runs on WAYLAND_DISPLAY=%s", socket);
    /* restarting reconfigures here: the windows live in this compositor */
    else if (kill(pid, what == 3 ? SIGTERM : SIGUSR2) < 0)
        g_message("Could not reach Lumen (pid %d): %s", pid,
                  g_strerror(errno));
    g_free(text);
    g_free(path);
}

static void lw_previous_state(ObPreviousState *state)
{
    memset(state, 0, sizeof(*state));
}

static gchar **lw_desktop_names(void)
{
    return NULL;
}

static gboolean lw_desktop_layout(ObDesktopLayout *l)
{
    return FALSE;
}

static void lw_font_settings(RrFontSettings *fs)
{
    fs->dpi = 96;
    fs->antialias = CAIRO_ANTIALIAS_GRAY;
    fs->hint_style = CAIRO_HINT_STYLE_SLIGHT;
    fs->subpixel_order = CAIRO_SUBPIXEL_ORDER_DEFAULT;
}

static gboolean lw_screen_read(const Rect *area, ObImage *img)
{
    /* everything composites, so nothing draws what is under it itself */
    return FALSE;
}

/* a window's picture: the graphics card draws it small into a buffer that is
   read back */

typedef struct {
    struct wlr_render_pass *pass;
    struct wlr_box from;        /* the part of the surface to draw... */
    gdouble k;                  /* ...and by how much smaller */
} Shot;

static void shot_surface(struct wlr_surface *s, int x, int y, void *data)
{
    const Shot *shot = data;
    struct wlr_texture *t = wlr_surface_get_texture(s);
    struct wlr_render_texture_options o = {
        .texture = t,
        .transform = s->current.transform
    };
    const gdouble k = shot->k;
    gint right, bottom;

    if (!t) return;
    wlr_surface_get_buffer_source_box(s, &o.src_box);
    x -= shot->from.x;
    y -= shot->from.y;
    /* the edges, not the size, so that neighbours leave no gap */
    right = (x + s->current.width) * k + 0.5;
    bottom = (y + s->current.height) * k + 0.5;
    o.dst_box.x = floor(x * k + 0.5);
    o.dst_box.y = floor(y * k + 0.5);
    o.dst_box.width = right - o.dst_box.x;
    o.dst_box.height = bottom - o.dst_box.y;
    if (o.dst_box.width > 0 && o.dst_box.height > 0)
        wlr_render_pass_add_texture(shot->pass, &o);
}

/*! Draws s in w x h pixels, into a cairo surface; NULL if that fails. */
static cairo_surface_t *shot_draw(struct wlr_surface *s,
                                  const struct wlr_box *from, gdouble k,
                                  gint w, gint h)
{
    const struct wlr_drm_format_set *formats =
        wlr_renderer_get_texture_formats(renderer, allocator->buffer_caps);
    const struct wlr_drm_format *format = formats ?
        wlr_drm_format_set_get(formats, DRM_FORMAT_ARGB8888) : NULL;
    struct wlr_buffer *buffer;
    struct wlr_texture *t = NULL;
    cairo_surface_t *out = NULL;
    Shot shot = { .from = *from, .k = k };

    if (!format ||
        !(buffer = wlr_allocator_create_buffer(allocator, w, h, format)))
        return NULL;
    shot.pass = wlr_renderer_begin_buffer_pass(renderer, buffer, NULL);
    if (shot.pass) {
        wlr_render_pass_add_rect(shot.pass, &(struct wlr_render_rect_options){
            .box = { .width = w, .height = h },
            .blend_mode = WLR_RENDER_BLEND_MODE_NONE
        });
        wlr_surface_for_each_surface(s, shot_surface, &shot);
        if (wlr_render_pass_submit(shot.pass))
            t = wlr_texture_from_buffer(renderer, buffer);
    }
    if (t) {
        out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        cairo_surface_flush(out);
        if (cairo_surface_status(out) != CAIRO_STATUS_SUCCESS ||
            !wlr_texture_read_pixels(t,
                &(struct wlr_texture_read_pixels_options){
                    .data = cairo_image_surface_get_data(out),
                    .format = DRM_FORMAT_ARGB8888,
                    .stride = cairo_image_surface_get_stride(out)
                }))
        {
            cairo_surface_destroy(out);
            out = NULL;
        } else
            cairo_surface_mark_dirty(out);
        wlr_texture_destroy(t);
    }
    wlr_buffer_drop(buffer);
    return out;
}

static gboolean lw_surface_thumbnail(ObSurfaceId id, gint max_w, gint max_h,
                                     ObImage *img)
{
    /* so many times larger first: a card's filter looks at four pixels
       only, and text would come out as noise */
    const gint finer = 4;
    WlrSurface *s = (WlrSurface*)id;
    struct wlr_box from;
    cairo_surface_t *big, *small;
    cairo_t *cr;
    gdouble k, up;
    gint w, h, bw, bh;

    if (!lw_surface_alive(id, 0) || !lw_surface_visible_box(s, &from))
        return FALSE;
    k = MIN(1.0, MIN((gdouble)max_w / from.width,
                     (gdouble)max_h / from.height));
    w = MAX(1, (gint)(from.width * k + 0.5));
    h = MAX(1, (gint)(from.height * k + 0.5));
    up = MIN((gdouble)finer, 1 / k);
    bw = MAX(1, (gint)(from.width * k * up + 0.5));
    bh = MAX(1, (gint)(from.height * k * up + 0.5));
    if (!(big = shot_draw(lw_surface_wl(s), &from, k * up, bw, bh)))
        return FALSE;

    small = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cr = cairo_create(small);
    cairo_scale(cr, (gdouble)w / bw, (gdouble)h / bh);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, big, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(small);
    cairo_surface_destroy(big);
    if (cairo_surface_status(small) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(small);
        return FALSE;
    }
    img->width = w;
    img->height = h;
    img->stride = cairo_image_surface_get_stride(small);
    img->data = g_memdup2(cairo_image_surface_get_data(small),
                          (gsize)img->stride * h);
    cairo_surface_destroy(small);
    return TRUE;
}

static void lw_flush(gboolean wait)
{
    /* source_prepare() does it, once the core is done: flushing destroys the
       clients that are gone, and their windows, that the core may be in the
       middle of using */
}

static gulong lw_request_serial(void)
{
    return serial;
}

static void lw_request_serial_bump(void)
{
    ++serial;
}

static void lw_grab_server(gboolean grab)
{
}

/* what taskbars, Xwayland and the contract tests hear */

static void publish_stacking(const ObSurfaceId *ids, guint n)
{
    lw_publish_stacking(ids, n);
    lw_state_stacking(ids, n);
}

static void publish_active(ObSurfaceId id)
{
    lw_publish_active(id);
    lw_state_active(id);
}

static void publish_surface_titles(ObSurfaceId id, const gchar *title,
                                   const gchar *icon)
{
    lw_publish_surface_titles(id, title, icon);
    lw_state_surface_titles(id, title, icon);
}

static void publish_workareas(const Rect *areas, guint n)
{
    lw_xw_workareas(areas, n);
    lw_state_workareas(areas, n);
}

/* what Wayland has no use for, or that waits for its protocol */

static void nothing_surface(ObSurfaceId s) {}
static void nothing_surface_bool(ObSurfaceId s, gboolean b) {}
static void nothing_surface_int(ObSurfaceId s, gint i) {}
G_GNUC_UNUSED static void nothing_surface_uint(ObSurfaceId s, guint i) {}
G_GNUC_UNUSED static void nothing_ids(const ObSurfaceId *s, guint n) {}
static void nothing_uint(guint u) {}
static void nothing_bool(gboolean b) {}
static void nothing_string(const gchar *s) {}
static void nothing_size(gint w, gint h) {}
G_GNUC_UNUSED static void nothing_surface_geometry(ObSurfaceId s, const Rect *a, gint b) {}
static void nothing_names(const gchar *const *names) {}
static void nothing_icon(ObSurfaceId s, const ObIcon *icon) {}
G_GNUC_UNUSED static void nothing_titles(ObSurfaceId s, const gchar *t, const gchar *i) {}
static void nothing_actions(ObSurfaceId s, ObSurfaceActions a) {}
static void nothing_app(ObSurfaceId s, const ObSurfaceApp *a) {}
static void nothing_dockapp_adopt(ObSurfaceId i, ObSurfaceId n, ObCanvasId d,
                                  gint x, gint y) {}
static void nothing_dockapp_release(ObSurfaceId i, ObSurfaceId n,
                                    gboolean r) {}
static void nothing_sync_request(ObSurfaceId s, guint32 t) {}

const ObBackend ob_backend_wlr = {
    .name = "wlroots",
    .caps = 0,

    .startup = lw_startup,
    .shutdown = lw_shutdown,
    .claim_screen = lw_claim_screen,
    .release_screen = lw_release_screen,
    .event_source = lw_event_source,
    .time = lw_now,
    .request_running = lw_request_running,
    .previous_state = lw_previous_state,
    .desktop_names = lw_desktop_names,
    .desktop_layout = lw_desktop_layout,

    .output_count = lw_output_count,
    .output_area = lw_output_area,
    .layout_size = lw_layout_size,

    .existing_surfaces = lw_existing_surfaces,
    .surface_kind = lw_surface_kind,
    .dockapp_adopt = nothing_dockapp_adopt,
    .dockapp_release = nothing_dockapp_release,
    .surface_adopt = lw_surface_adopt,
    .surface_unwatch = lw_surface_unwatch,
    .surface_frame = lw_surface_frame,
    .surface_unframe = lw_surface_unframe,
    .surface_release = lw_surface_release,
    .surface_alive = lw_surface_alive,
    .surface_set_border = nothing_surface_int,
    .surface_configure = lw_surface_configure,
    .surface_install_colors = nothing_surface,
    .surface_send_geometry = lw_surface_send_geometry,
    .surface_show = lw_surface_show,
    .surface_focus = lw_surface_focus,
    .surface_close = lw_surface_close,
    .surface_kill = lw_surface_kill,
    .surface_set_states = lw_surface_set_states,
    .surface_ping = lw_surface_ping,
    .sync_start = lw_sync_start,
    .sync_request = nothing_sync_request,
    .sync_stop = lw_sync_stop,
    .surface_info = lw_surface_info,

    .restack = lw_restack,

    .canvas_new = lw_canvas_new,
    .canvas_new_child = lw_canvas_new_child,
    .canvas_free = lw_canvas_free,
    .canvas_has_alpha = lw_canvas_has_alpha,
    .canvas_place = lw_canvas_place,
    .canvas_move = lw_canvas_move,
    .canvas_resize = lw_canvas_resize,
    .canvas_show = lw_canvas_show,
    .canvas_present = lw_canvas_present,
    .canvas_fill = lw_canvas_fill,
    .canvas_set_border = lw_canvas_set_border,
    .canvas_set_edge = lw_canvas_set_edge,
    .canvas_set_outline = lw_canvas_set_outline,
    .canvas_set_input = lw_canvas_set_input,
    .canvas_set_effects = lw_canvas_set_effects,
    .canvas_set_strut = lw_canvas_set_strut,
    .reserved_edges = lw_reserved_edges,
    .canvas_set_shape = lw_canvas_set_shape,
    .canvas_set_opacity = lw_canvas_set_opacity,
    .canvas_set_glass = lw_canvas_set_glass,
    .font_settings = lw_font_settings,
    .screen_read = lw_screen_read,
    .surface_thumbnail = lw_surface_thumbnail,

    .dialog_set_title = lw_dialog_set_title,
    .dialog_set_size = lw_dialog_set_size,
    .dialog_set_parent = lw_dialog_set_parent,

    .grab_pointer = lw_grab_pointer,
    .grab_keyboard = lw_grab_keyboard,
    .grab_server = lw_grab_server,
    .modkey_mask = lw_modkey_mask,
    .only_modmasks = lw_only_modmasks,
    .keymap_reload = lw_keymap_reload,
    .key_named = lw_key_named,
    .bind_key = lw_bind_key,
    .unbind_all_keys = lw_unbind_all_keys,
    .bind_button = lw_bind_button,
    .unbind_button = lw_unbind_button,
    .pass_click = lw_pass_click,
    .pointer_position = lw_pointer_position,
    .pointer_warp = lw_pointer_warp,
    .flush = lw_flush,
    .set_cursor = lw_set_cursor,
    .request_serial = lw_request_serial,
    .request_serial_bump = lw_request_serial_bump,

    /* foreign-toplevel and ext-workspace carry these, later in phase 5 */
    .publish_clients = lw_publish_clients,
    .publish_stacking = publish_stacking,
    .publish_active = publish_active,
    .publish_desktop_count = lw_state_desktop_count,
    .publish_current_desktop = lw_state_current_desktop,
    .publish_desktop_names = nothing_names,
    .publish_surface_desktop = lw_state_surface_desktop,
    .publish_surface_icon = nothing_icon,
    .publish_surface_titles = publish_surface_titles,
    .publish_workareas = publish_workareas,
    .publish_layout_size = nothing_size,
    .publish_last_desktop = nothing_uint,
    .publish_showing_desktop = nothing_bool,
    .publish_config_file = nothing_string,
    .publish_theme = nothing_string,
    .publish_surface_extents = lw_state_surface_extents,
    .publish_surface_actions = nothing_actions,
    .publish_surface_app = nothing_app,
    .publish_surface_hidden = nothing_surface_bool,
};
