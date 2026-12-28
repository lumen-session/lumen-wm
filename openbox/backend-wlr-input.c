/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-input.c for the Lumen window manager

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

/* The seat: keyboards, the pointer, and which of their events go to the
   core and which to clients. As a compositor sees every key and click, the
   X11 grabs become rules here:

   - a key goes to the core while it holds the keyboard, when it is bound,
     when it is released after its press went to the core, or when no
     client has the keyboard; otherwise to the focused client.
   - a press goes to the core while it holds the pointer, when a button
     binding covers what is under the pointer, or when it lands on a canvas
     that takes presses; the core then has the pointer until every button
     is up (X's implicit grab). Otherwise the client under the pointer gets
     it. A "hold" binding on a client keeps the press until the core says
     whether the client gets it after all (pass_click).

   A key that is held repeats: for clients they do it, as they are told how,
   and for the core it is done here, with the same rate, as the X server does
   for both.

   Before all of that, Ctrl+Alt+F1 to F12 on a keyboard of the seat go to
   another console, whoever has the keyboard and also while the screen is
   locked: it is the way out of a session that is stuck.

   While the screen is locked none of this applies: the lock's surfaces get
   everything, and what they have no use for is dropped. */

#include "backend-wlr-int.h"
#include "config.h"

#include <linux/input-event-codes.h>
#include <string.h>
#include <xkbcommon/xkbcommon.h>
#include <wlr/backend.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_shell.h>

struct wlr_seat *lw_seat = NULL;

static struct wlr_cursor *cursor;
static struct wlr_xcursor_manager *xcursors;
static struct wl_listener new_input, request_cursor, request_selection;
static struct wl_listener request_primary;
static struct wl_listener motion, motion_absolute, button, axis, frame;
static struct wl_listener new_vkeyboard, new_vpointer;
/* what the core gave the keyboard; a layer surface may hold it instead */
static struct wlr_surface *client_kbd;
static struct wl_listener client_kbd_destroy;
static GList *keyboards;
static struct xkb_keymap *keymap;

typedef struct {
    struct wlr_keyboard *wlr;
    struct wl_listener key, modifiers, keymap, destroy;
    gboolean virtual;           /* brings a keymap of its own */
    /* evdev codes of the keys held when the screen was locked or unlocked,
       or that went to another console: who gets the keyboard then never
       hears of them */
    GArray *muted;
} Keyboard;

/* how a held key repeats, for clients and for the core */
#define REPEAT_RATE 25          /* times a second */
#define REPEAT_DELAY 600        /* ms until the first */

/* the core's key that is held, and does it again (keyboard NULL: none) */
static struct {
    Keyboard *keyboard;
    guint32 code;               /* evdev's */
    guint32 time;               /* of its press, as its keyboard counts it */
    guint32 since;              /* the same, as we do */
    struct wl_event_source *timer;
} repeat;

typedef struct {
    guint keycode, mods;
} KeyBinding;

/* config_keyboard_tap_keycode went down at this time, and nothing else since
   (0: it isn't so) */
static guint32 tapping;
#define TAP_TIME 500            /* as xcape's */

/* what a client drags to another, and its picture (NULL: none) */
static struct wlr_scene_tree *drag_icon;
static struct wl_listener request_drag, start_drag, drag_destroy;
static struct wl_listener drag_icon_destroy;

/* A client with a button down keeps the pointer until all are up, as with
   X's implicit grab: its surface, and how far that is from the layout's
   origin. */
static struct wlr_surface *client_hold;
static gdouble hold_x, hold_y;
static struct wl_listener client_hold_destroy;

typedef struct {
    guintptr over;
    guint button, mods;
    gboolean hold;
    ObCursor cursor;
} ButtonBinding;

static GArray *key_bindings;
static GList *button_bindings;
/* keys whose press went to the core, so their release does too */
static GArray *core_keys;

/* the core holds the keyboard / the pointer (grab_keyboard, grab_pointer) */
static gboolean kbd_grabbed;
static gboolean ptr_grabbed, ptr_owner_events;
static ObCursor grab_cursor;

/* a press went to the core: it gets the pointer until the buttons are up */
static guint buttons_down;      /* bit per X button */
static gboolean implicit;       /* the core has the buttons */
static guintptr implicit_over;
static gboolean implicit_desktop;
/* a press held for pass_click */
static gboolean held;
static struct wlr_pointer_button_event held_press;
static struct wlr_surface *held_surface;

/* the buttons down now, and those held when the screen was locked or
   unlocked, whose release nobody hears */
static GArray *pressed, *muted;

/* what the pointer is over, for crossings */
static guintptr crossing_over;
/* motion the core caused itself (pointer_warp) */
static gboolean swallow_motion;

static void deliver(ObInputEvent *e)
{
    lw_begin(e->time);
    lw_events->input(e);
    lw_end();
}

static guint mods_now(void)
{
    struct wlr_keyboard *k = wlr_seat_get_keyboard(lw_seat);

    /* without X's button masks, as the core gets them from X */
    return k ? wlr_keyboard_get_modifiers(k) : 0;
}

/* keyboards */

static void repeat_stop(void)
{
    if (!repeat.keyboard) return;
    repeat.keyboard = NULL;
    wl_event_source_timer_update(repeat.timer, 0);
}

guint lw_modkey_mask(ObModkey key)
{
    /* xkb's default keymaps put the modifier keys where X does */
    switch (key) {
    case OB_MODKEY_SHIFT: return OB_MOD_SHIFT;
    case OB_MODKEY_CONTROL: return OB_MOD_CONTROL;
    case OB_MODKEY_ALT:
    case OB_MODKEY_META: return OB_MOD_MOD1;
    case OB_MODKEY_SUPER:
    case OB_MODKEY_HYPER: return OB_MOD_MOD4;
    }
    return 0;
}

guint lw_only_modmasks(guint state)
{
    /* no Caps Lock or Num Lock (Mod2), and no buttons */
    return state & (OB_MOD_SHIFT | OB_MOD_CONTROL | OB_MOD_MOD1 |
                    OB_MOD_MOD3 | OB_MOD_MOD4 | OB_MOD_MOD5);
}

static guint key_mod(xkb_keysym_t sym)
{
    switch (sym) {
    case XKB_KEY_Shift_L: case XKB_KEY_Shift_R: return OB_MOD_SHIFT;
    case XKB_KEY_Control_L: case XKB_KEY_Control_R: return OB_MOD_CONTROL;
    case XKB_KEY_Alt_L: case XKB_KEY_Alt_R:
    case XKB_KEY_Meta_L: case XKB_KEY_Meta_R: return OB_MOD_MOD1;
    case XKB_KEY_Super_L: case XKB_KEY_Super_R:
    case XKB_KEY_Hyper_L: case XKB_KEY_Hyper_R: return OB_MOD_MOD4;
    case XKB_KEY_Caps_Lock: return OB_MOD_LOCK;
    case XKB_KEY_Num_Lock: return OB_MOD_MOD2;
    }
    return 0;
}

/*! The value of a variable in the text of a shell file, or NULL. */
static gchar *shell_value(const gchar *text, const gchar *name)
{
    gchar **lines = g_strsplit(text, "\n", -1), *value = NULL;
    const gsize n = strlen(name);
    gint i;

    for (i = 0; lines[i]; ++i) {
        const gchar *line = g_strstrip(lines[i]);

        if (strncmp(line, name, n) || line[n] != '=') continue;
        g_free(value);
        value = g_shell_unquote(line + n + 1, NULL);
    }
    g_strfreev(lines);
    return value;
}

/*! The XKB_DEFAULT_* environment variables pick the layout, or else the
  keyboard the machine is set up with, as for X and the console on Debian. */
static struct xkb_keymap *make_keymap(void)
{
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *map = NULL;
    const gchar *path = g_getenv("LUMEN_KEYBOARD_FILE"); /* for the tests */
    gchar *text;

    if (!g_getenv("XKB_DEFAULT_LAYOUT") &&
        g_file_get_contents(path ? path : "/etc/default/keyboard", &text,
                            NULL, NULL))
    {
        gchar *layout = shell_value(text, "XKBLAYOUT");
        gchar *variant = shell_value(text, "XKBVARIANT");
        gchar *model = shell_value(text, "XKBMODEL");
        gchar *options = shell_value(text, "XKBOPTIONS");
        /* those that are NULL come from the environment */
        const struct xkb_rule_names names = {
            .layout = layout, .variant = variant,
            .model = g_getenv("XKB_DEFAULT_MODEL") ? NULL : model,
            .options = g_getenv("XKB_DEFAULT_OPTIONS") ? NULL : options
        };

        if (layout && *layout &&
            !(map = xkb_keymap_new_from_names(ctx, &names,
                                              XKB_KEYMAP_COMPILE_NO_FLAGS)))
            g_message("The keyboard layout \"%s\" does not work", layout);
        g_free(layout);
        g_free(variant);
        g_free(model);
        g_free(options);
        g_free(text);
    }
    if (!map)
        map = xkb_keymap_new_from_names(ctx, NULL,
                                        XKB_KEYMAP_COMPILE_NO_FLAGS);
    xkb_context_unref(ctx);
    return map;
}

void lw_keymap_reload(void)
{
    struct xkb_keymap *map = make_keymap();
    GList *it;

    if (!map) return;
    repeat_stop();
    if (keymap) xkb_keymap_unref(keymap);
    keymap = map;
    for (it = keyboards; it; it = g_list_next(it)) {
        Keyboard *k = it->data;
        if (!k->virtual) wlr_keyboard_set_keymap(k->wlr, keymap);
    }
}

gboolean lw_key_named(const gchar *name, guint *keycode)
{
    xkb_keysym_t sym = xkb_keysym_from_name(name, XKB_KEYSYM_CASE_INSENSITIVE);
    xkb_keycode_t k, min, max;

    if (sym == XKB_KEY_NoSymbol) return FALSE;
    *keycode = 0;
    if (!keymap) return TRUE;
    min = xkb_keymap_min_keycode(keymap);
    max = xkb_keymap_max_keycode(keymap);
    for (k = min; k <= max; ++k) {
        const xkb_keysym_t *syms;
        gint n = xkb_keymap_key_get_syms_by_level(keymap, k, 0, 0, &syms);
        gint i;

        for (i = 0; i < n; ++i)
            if (syms[i] == sym ||
                xkb_keysym_to_lower(syms[i]) == xkb_keysym_to_lower(sym))
            {
                *keycode = k;
                return TRUE;
            }
    }
    return TRUE;
}

void lw_bind_key(guint keycode, guint mods)
{
    KeyBinding b = { keycode, mods };

    g_array_append_val(key_bindings, b);
}

void lw_unbind_all_keys(void)
{
    g_array_set_size(key_bindings, 0);
}

static gboolean key_bound(guint keycode, guint mods)
{
    guint i;

    mods = lw_only_modmasks(mods);
    for (i = 0; i < key_bindings->len; ++i) {
        KeyBinding *b = &g_array_index(key_bindings, KeyBinding, i);
        if (b->keycode == keycode && b->mods == mods) return TRUE;
    }
    return FALSE;
}

/*! Whether code is in list; remove: it no longer is. */
static gboolean take(GArray *list, guint code, gboolean remove)
{
    guint i;

    for (i = 0; i < list->len; ++i)
        if (g_array_index(list, guint, i) == code) {
            if (remove) g_array_remove_index_fast(list, i);
            return TRUE;
        }
    return FALSE;
}

static gboolean core_key_take(guint keycode, gboolean remove)
{
    return take(core_keys, keycode, remove);
}

/*! The keycode in the core's keymap for a key of a keyboard with a keymap
  of its own, like a virtual one: the key with the same symbol. */
static guint core_keycode(struct wlr_keyboard *kb, guint keycode)
{
    const xkb_keysym_t *syms;
    xkb_keycode_t c;

    if (!keymap || kb->keymap == keymap ||
        xkb_keymap_key_get_syms_by_level(kb->keymap, keycode, 0, 0,
                                         &syms) < 1)
        return keycode;
    for (c = xkb_keymap_min_keycode(keymap);
         c <= xkb_keymap_max_keycode(keymap); ++c)
    {
        const xkb_keysym_t *s;
        if (xkb_keymap_key_get_syms_by_level(keymap, c, 0, 0, &s) > 0 &&
            s[0] == syms[0])
            return c;
    }
    return keycode;
}

/*! The console a key goes to, 0 for none. The keymap says: it has these
  symbols at the level of Ctrl+Alt, whatever the layout; AltGr is no Alt in
  the ones that have a third level. */
static guint key_vt(struct wlr_keyboard *kb, guint32 code)
{
    const xkb_keysym_t *syms;
    gint i, n;

    if (!kb->xkb_state) return 0;
    n = xkb_state_key_get_syms(kb->xkb_state, code + 8, &syms);
    for (i = 0; i < n; ++i)
        if (syms[i] >= XKB_KEY_XF86Switch_VT_1 &&
            syms[i] <= XKB_KEY_XF86Switch_VT_12)
            return syms[i] - XKB_KEY_XF86Switch_VT_1 + 1;
    return 0;
}

/*! Whether this ends a tap of the key that does as another one, alone. */
static gboolean key_tapped(guint keycode, gboolean press, guint32 time)
{
    const guint32 since = tapping;

    tapping = 0;
    if (!config_keyboard_tap_keycode ||
        keycode != config_keyboard_tap_keycode || kbd_grabbed)
        return FALSE;
    if (press) {
        guint n = 0;
        GList *it;

        /* with others down it isn't alone */
        for (it = keyboards; it; it = g_list_next(it))
            n += ((Keyboard*)it->data)->wlr->num_keycodes;
        if (n <= 1 && !pressed->len) tapping = MAX(time, 1);
        return FALSE;
    }
    return since && time - since < TAP_TIME;
}

/*! Does as the key that a tap stands for. */
static void key_tap(guint32 time)
{
    ObInputEvent e;

    memset(&e, 0, sizeof(e));
    e.type = OB_INPUT_KEY_PRESS;
    e.time = time;
    e.mods = config_keyboard_tap_as_state;
    e.keycode = config_keyboard_tap_as_keycode;
    lw_pointer_position(&e.root_x, &e.root_y);
    deliver(&e);
    e.type = OB_INPUT_KEY_RELEASE;
    deliver(&e);
    /* and its modifiers go up, which ends what goes on while they are held */
    if (kbd_grabbed && e.mods) {
        e.keycode = 0;
        e.key_mod = config_keyboard_tap_as_state;
        deliver(&e);
    }
}

/*! Whether a key that is pressed is the core's, and not a client's. */
static gboolean press_to_core(guint keycode, guint mods)
{
    WlrSurface *focus = lw_focused_surface();
    gboolean exclusive;

    if (lw_layer_keyboard(&exclusive))
        return kbd_grabbed || (!exclusive && key_bound(keycode, mods));
    return kbd_grabbed || key_bound(keycode, mods) ||
        /* an X11 popup that types may have it with nothing focused */
        ((!focus || focus->internal) && !client_kbd);
}

static void key_to_core(Keyboard *k, guint32 code, guint32 time,
                        gboolean press)
{
    const guint keycode = core_keycode(k->wlr, code + 8);
    WlrSurface *focus = lw_focused_surface();
    ObInputEvent e;
    const xkb_keysym_t *syms;
    xkb_keysym_t sym = XKB_KEY_NoSymbol;

    if (press && !core_key_take(keycode, FALSE))
        g_array_append_val(core_keys, keycode);
    if (xkb_keymap_key_get_syms_by_level(keymap, keycode, 0, 0, &syms) > 0)
        sym = syms[0];

    memset(&e, 0, sizeof(e));
    e.type = press ? OB_INPUT_KEY_PRESS : OB_INPUT_KEY_RELEASE;
    e.time = time;
    e.mods = wlr_keyboard_get_modifiers(k->wlr);
    e.keycode = keycode;
    e.keysym = sym;
    e.key_mod = key_mod(sym);
    if (press && kbd_grabbed) {
        e.text = xkb_state_key_get_utf32(k->wlr->xkb_state, code + 8);
        e.typed = xkb_state_key_get_one_sym(k->wlr->xkb_state, code + 8);
    }
    lw_pointer_position(&e.root_x, &e.root_y);
    /* a dialog is known by its canvas */
    e.over = focus ? lw_surface_id(focus) : 0;
    deliver(&e);
}

/*! The core's key is still held: another press, with no release before, by
  which bindings tell it apart. */
static int repeat_again(void *data)
{
    Keyboard *k = repeat.keyboard;

    if (!k) return 0;
    /* what the first one did may have given the keyboard to a client, or its
       modifiers may be up */
    if (lw_locked() ||
        !press_to_core(core_keycode(k->wlr, repeat.code + 8),
                       wlr_keyboard_get_modifiers(k->wlr)))
    {
        repeat_stop();
        return 0;
    }
    key_to_core(k, repeat.code, repeat.time + (lw_now() - repeat.since),
                TRUE);
    /* unless that ended it */
    if (repeat.keyboard)
        wl_event_source_timer_update(repeat.timer, 1000 / REPEAT_RATE);
    return 0;
}

static void repeat_start(Keyboard *k, guint32 code, guint32 time)
{
    /* modifiers don't */
    if (!xkb_keymap_key_repeats(k->wlr->keymap, code + 8)) return;
    repeat.keyboard = k;
    repeat.code = code;
    repeat.time = time;
    repeat.since = lw_now();
    wl_event_source_timer_update(repeat.timer, REPEAT_DELAY);
}

static void keyboard_key(struct wl_listener *l, void *data)
{
    Keyboard *k = wl_container_of(l, k, key);
    const struct wlr_keyboard_key_event *ev = data;
    guint keycode = core_keycode(k->wlr, ev->keycode + 8);
    gboolean press = ev->state == WL_KEYBOARD_KEY_STATE_PRESSED;
    gboolean to_core, exclusive;
    guint vt;
    gboolean tapped = key_tapped(keycode, press, ev->time_msec) &&
        !lw_locked();

    if (press || (k == repeat.keyboard && ev->keycode == repeat.code))
        repeat_stop();
    if (take(k->muted, ev->keycode, TRUE) && !press) return;
    /* a program that types can't; without a session (nested) it is a key
       like any other */
    if (press && !k->virtual && (vt = key_vt(k->wlr, ev->keycode)) &&
        lw_change_vt(vt))
    {
        const guint code = ev->keycode;

        g_array_append_val(k->muted, code);
        return;
    }
    if (lw_locked()) {
        /* before anything that could give it to the core or a client */
        wlr_seat_set_keyboard(lw_seat, k->wlr);
        lw_keyboard_refocus();
        wlr_seat_keyboard_notify_key(lw_seat, ev->time_msec, ev->keycode,
                                     ev->state);
        return;
    }

    if (lw_layer_keyboard(&exclusive) && exclusive) tapped = FALSE;
    if (press)
        to_core = press_to_core(keycode, wlr_keyboard_get_modifiers(k->wlr));
    else
        to_core = core_key_take(keycode, TRUE) || kbd_grabbed;

    if (to_core) {
        /* before the core hears it, as that may end it */
        if (press) repeat_start(k, ev->keycode, ev->time_msec);
        key_to_core(k, ev->keycode, ev->time_msec, press);
    } else {
        wlr_seat_set_keyboard(lw_seat, k->wlr);
        wlr_seat_keyboard_notify_key(lw_seat, ev->time_msec, ev->keycode,
                                     ev->state);
    }
    if (tapped) key_tap(ev->time_msec);
}

static void keyboard_modifiers(struct wl_listener *l, void *data)
{
    Keyboard *k = wl_container_of(l, k, modifiers);

    wlr_seat_set_keyboard(lw_seat, k->wlr);
    wlr_seat_keyboard_notify_modifiers(lw_seat, &k->wlr->modifiers);
}

static void keyboard_keymap(struct wl_listener *l, void *data)
{
    Keyboard *k = wl_container_of(l, k, keymap);

    wlr_seat_set_keyboard(lw_seat, k->wlr);
}

static void keyboard_free(Keyboard *k)
{
    if (k == repeat.keyboard) repeat_stop();
    wl_list_remove(&k->key.link);
    wl_list_remove(&k->modifiers.link);
    wl_list_remove(&k->keymap.link);
    wl_list_remove(&k->destroy.link);
    keyboards = g_list_remove(keyboards, k);
    g_array_free(k->muted, TRUE);
    g_free(k);
}

static void keyboard_destroy(struct wl_listener *l, void *data)
{
    Keyboard *k = wl_container_of(l, k, destroy);

    keyboard_free(k);
}

static void new_keyboard(struct wlr_input_device *dev, gboolean virtual)
{
    Keyboard *k = g_new0(Keyboard, 1);

    k->wlr = wlr_keyboard_from_input_device(dev);
    k->virtual = virtual;
    k->muted = g_array_new(FALSE, FALSE, sizeof(guint));
    if (!keymap) keymap = make_keymap();
    /* a virtual keyboard brings its own */
    if (!virtual)
        wlr_keyboard_set_keymap(k->wlr, keymap);
    wlr_keyboard_set_repeat_info(k->wlr, REPEAT_RATE, REPEAT_DELAY);
    k->key.notify = keyboard_key;
    wl_signal_add(&k->wlr->events.key, &k->key);
    k->modifiers.notify = keyboard_modifiers;
    wl_signal_add(&k->wlr->events.modifiers, &k->modifiers);
    k->destroy.notify = keyboard_destroy;
    wl_signal_add(&dev->events.destroy, &k->destroy);
    keyboards = g_list_append(keyboards, k);
    /* the seat's once it has a keymap: clients may give up at one without,
       as swaylock does */
    k->keymap.notify = keyboard_keymap;
    if (virtual) {
        wl_signal_add(&k->wlr->events.keymap, &k->keymap);
    } else {
        wl_list_init(&k->keymap.link);
        wlr_seat_set_keyboard(lw_seat, k->wlr);
    }
}

gboolean lw_grab_keyboard(gboolean grab, guint32 time)
{
    if (grab && lw_locked()) return FALSE;
    kbd_grabbed = grab;
    if (!grab) g_array_set_size(core_keys, 0);
    /* letting go may be the start of moving the focus (window switching) */
    if (grab) lw_constraints_check();
    else lw_constraints_check_later();
    return TRUE;
}

static void client_kbd_gone(struct wl_listener *l, void *data)
{
    wl_list_remove(&client_kbd_destroy.link);
    wl_list_init(&client_kbd_destroy.link);
    client_kbd = NULL;
}

void lw_keyboard_focus(struct wlr_surface *s)
{
    wl_list_remove(&client_kbd_destroy.link);
    wl_list_init(&client_kbd_destroy.link);
    client_kbd = s;
    if (s) wl_signal_add(&s->events.destroy, &client_kbd_destroy);
    lw_keyboard_refocus();
}

struct wlr_surface *lw_keyboard_given(void)
{
    return client_kbd;
}

/*! Ends what a client drags, which is told, and doesn't drop it. */
static void cancel_drag(void)
{
    struct wlr_drag *d = lw_seat->drag;

    if (d && d->source && !d->dropped) wlr_data_source_destroy(d->source);
}

/*! The menus of clients hold the seat's keyboard and pointer (xdg_popup.grab):
  they are told to go. */
static void drop_client_grabs(void)
{
    cancel_drag();
    wlr_seat_pointer_end_grab(lw_seat);
    wlr_seat_keyboard_end_grab(lw_seat);
    wlr_seat_touch_end_grab(lw_seat);
}

/*! The keys of k that are down, but for the muted ones. */
static gsize keys_down(struct wlr_keyboard *k, guint32 *keys)
{
    GArray *not = NULL;
    GList *it;
    gsize i, n = 0;

    for (it = keyboards; it; it = g_list_next(it))
        if (((Keyboard*)it->data)->wlr == k)
            not = ((Keyboard*)it->data)->muted;
    for (i = 0; i < k->num_keycodes; ++i)
        if (!not || !take(not, k->keycodes[i], FALSE))
            keys[n++] = k->keycodes[i];
    return n;
}

void lw_keyboard_refocus(void)
{
    struct wlr_keyboard *k = wlr_seat_get_keyboard(lw_seat);
    struct wlr_surface *s;
    guint32 keys[WLR_KEYBOARD_KEYS_CAP];

    if (lw_locked()) {
        /* a client may have opened a menu under the lock */
        drop_client_grabs();
        s = lw_lock_keyboard();
    } else if (!(s = lw_layer_keyboard(NULL)))
        s = client_kbd;
    if (!s)
        wlr_seat_keyboard_notify_clear_focus(lw_seat);
    else if (k)
        wlr_seat_keyboard_notify_enter(lw_seat, s, keys, keys_down(k, keys),
                                       &k->modifiers);
    else
        wlr_seat_keyboard_notify_enter(lw_seat, s, NULL, 0, NULL);
    lw_constraints_check();
}

/* what is under the pointer */

typedef struct {
    WlrCanvas *canvas;          /* the canvas hit, if any */
    WlrSurface *surface;        /* the client hit, if any */
    struct wlr_surface *wl;     /* the client's wl_surface hit */
    gdouble sx, sy;             /* where in wl */
    gboolean layer;             /* wl is a layer surface's */
} Hit;

static void owner_of(struct wlr_scene_node *n, Hit *hit)
{
    for (; n; n = n->parent ? &n->parent->node : NULL) {
        WlrNodeData *d = n->data;
        if (!d) continue;
        if (d->kind == WLR_NODE_LAYER) {
            hit->layer = hit->wl != NULL;
            return;
        }
        if (d->kind == WLR_NODE_CANVAS && !hit->canvas) {
            hit->canvas = (WlrCanvas*)d;
            return;
        }
        if (d->kind == WLR_NODE_SURFACE && !hit->surface) {
            hit->surface = (WlrSurface*)d;
            /* keep going: its frame is the canvas around it */
        }
    }
}

/*! Fill in hit with what shows at a leaf of the scene. FALSE when it takes no
  input there, and what is below it is hit instead, as with X's input
  shapes. */
static gboolean hit_leaf(struct wlr_scene_node *n, gdouble nx, gdouble ny,
                         Hit *hit)
{
    memset(hit, 0, sizeof(*hit));
    if (n->type == WLR_SCENE_NODE_BUFFER) {
        struct wlr_scene_surface *ss =
            wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(n));
        if (ss) {
            hit->wl = ss->surface;
            hit->sx = nx;
            hit->sy = ny;
        }
    }
    owner_of(n, hit);
    if (hit->surface) {
        /* a client inside a frame: the frame is not what was hit */
        hit->canvas = NULL;
        return TRUE;
    }
    if (!hit->canvas) return TRUE;
    /* canvases can take input in only part of themselves */
    while (hit->canvas) {
        gint x, y;
        lw_canvas_layout_pos(hit->canvas, &x, &y);
        if (lw_canvas_accepts(hit->canvas, cursor->x - x, cursor->y - y))
            return TRUE;
        hit->canvas = hit->canvas->parent;
    }
    return FALSE;
}

/*! The topmost of what is in n, under the pointer, that takes input. */
static gboolean hit_node(struct wlr_scene_node *n, Hit *hit)
{
    gdouble nx, ny;

    /* what is dragged is under the pointer, not what it is over */
    if (!n->enabled || (drag_icon && n == &drag_icon->node)) return FALSE;
    if (n->type == WLR_SCENE_NODE_TREE) {
        struct wlr_scene_node *child;

        wl_list_for_each_reverse(child,
                                 &wlr_scene_tree_from_node(n)->children, link)
            if (hit_node(child, hit)) return TRUE;
        return FALSE;
    }
    return wlr_scene_node_at(n, cursor->x, cursor->y, &nx, &ny) &&
        hit_leaf(n, nx, ny, hit);
}

static void hit_test(Hit *hit)
{
    if (!hit_node(&lw_scene->tree.node, hit))
        memset(hit, 0, sizeof(*hit));
}

/*! The innermost canvas from c up that takes any of flags. */
static WlrCanvas *taker(WlrCanvas *c, ObCanvasFlags flags)
{
    for (; c; c = c->parent)
        if (c->flags & flags) return c;
    return NULL;
}

/*! The canvas holding a client: its decoration. */
static WlrCanvas *frame_of(const Hit *hit)
{
    if (hit->surface) return hit->surface->frame;
    return hit->canvas;
}

static guintptr hit_id(const Hit *hit)
{
    if (hit->surface)
        return hit->surface->dialog ? (guintptr)hit->surface->dialog :
            (guintptr)hit->surface;
    return (guintptr)hit->canvas;
}

static void event_at(ObInputEvent *e, guintptr over, gboolean desktop)
{
    WlrNodeData *d = (WlrNodeData*)over;

    e->root_x = cursor->x;
    e->root_y = cursor->y;
    e->over = over;
    e->desktop = desktop || !over;
    e->x = e->root_x;
    e->y = e->root_y;
    e->inside = TRUE;
    if (!over) return;
    if (d->kind == WLR_NODE_CANVAS) {
        WlrCanvas *c = (WlrCanvas*)over;
        gint x, y;

        lw_canvas_layout_pos(c, &x, &y);
        e->x -= x;
        e->y -= y;
        e->inside = e->x >= 0 && e->y >= 0 && e->x < c->width &&
            e->y < c->height;
    } else if (d->kind == WLR_NODE_SURFACE) {
        WlrSurface *s = (WlrSurface*)over;
        if (s->frame) {
            gint x, y;
            lw_canvas_layout_pos(s->frame, &x, &y);
            e->x -= x + s->x;
            e->y -= y + s->y;
            e->inside = e->x >= 0 && e->y >= 0 && e->x < s->width &&
                e->y < s->height;
        }
    }
}

static gboolean is_inside(guintptr outer, guintptr inner)
{
    WlrNodeData *d = (WlrNodeData*)inner;
    WlrCanvas *c;

    if (!outer || !inner) return FALSE;
    if (d->kind == WLR_NODE_SURFACE) {
        WlrSurface *s = (WlrSurface*)inner;
        if ((guintptr)s->frame == outer) return TRUE;
        c = s->frame;
    } else
        c = ((WlrCanvas*)inner)->parent;
    for (; c; c = c->parent)
        if ((guintptr)c == outer) return TRUE;
    return FALSE;
}

/*! What holds it, for crossings: a client's decoration, a canvas's parent
  that asks for them. */
static guintptr crossing_parent(guintptr id)
{
    WlrNodeData *d = (WlrNodeData*)id;
    WlrCanvas *c;

    if (d->kind == WLR_NODE_SURFACE)
        c = ((WlrSurface*)id)->frame;
    else
        c = ((WlrCanvas*)id)->parent;
    return (guintptr)taker(c, OB_CANVAS_INPUT_CROSSING);
}

static void crossing_event(ObInputType type, guintptr over,
                           guintptr other, gboolean inferior, guint32 time,
                           ObCrossingMode mode)
{
    ObInputEvent e;

    memset(&e, 0, sizeof(e));
    e.type = type;
    e.time = time;
    e.mods = mods_now();
    e.crossing = mode;
    e.inferior = inferior;
    if (type == OB_INPUT_LEAVE) e.next_over = other;
    event_at(&e, over, FALSE);
    deliver(&e);
}

/*! As X does: from and what holds it up to what holds both hear the pointer
  leave, then what holds to down from there, and to, hear it come. */
static void crossing(guintptr from, guintptr to, guint32 time,
                     ObCrossingMode mode)
{
    GSList *up = NULL, *down = NULL, *it;
    guintptr p;

    if (from == to) return;
    for (p = from; p; p = crossing_parent(p))
        up = g_slist_append(up, (gpointer)p);
    for (p = to; p && !g_slist_find(up, (gpointer)p); p = crossing_parent(p))
        down = g_slist_prepend(down, (gpointer)p);

    for (it = up; it && (guintptr)it->data != p; it = it->next) {
        guintptr x = (guintptr)it->data;
        crossing_event(OB_INPUT_LEAVE, x, to, x == from && is_inside(x, to),
                       time, mode);
    }
    /* inferior: the pointer went into something from holds, or came out
       of something to holds */
    for (it = down; it; it = it->next) {
        guintptr x = (guintptr)it->data;
        crossing_event(OB_INPUT_ENTER, x, from,
                       x == to && is_inside(x, from), time, mode);
    }
    g_slist_free(up);
    g_slist_free(down);
}

static void show_cursor(ObCursor c);
static ObCursor desktop_cursor;

/*! The pointer goes from its client to s, or to none. What the client heard
  of the motion that takes it away ends there: Xwayland would keep it for when
  the pointer is back, and move the next click by it. */
static void pointer_leaves(const struct wlr_surface *s)
{
    if (lw_seat->pointer_state.focused_surface &&
        lw_seat->pointer_state.focused_surface != s)
        wlr_seat_pointer_notify_frame(lw_seat);
}

static void set_client_pointer(const Hit *hit, guint32 time)
{
    pointer_leaves(hit->wl);
    if (hit->wl) {
        wlr_seat_pointer_notify_enter(lw_seat, hit->wl, hit->sx, hit->sy);
        wlr_seat_pointer_notify_motion(lw_seat, time, hit->sx, hit->sy);
    } else {
        wlr_seat_pointer_notify_clear_focus(lw_seat);
    }
}

static void client_hold_end(void)
{
    if (!client_hold) return;
    wl_list_remove(&client_hold_destroy.link);
    client_hold = NULL;
}

static void client_hold_gone(struct wl_listener *l, void *data)
{
    client_hold_end();
}

/*! Whether a client with a button down has the pointer. Its menus and drags
  hold the seat's pointer in their own way. */
static gboolean client_holds(void)
{
    if (client_hold && (!client_hold->mapped ||
                        !lw_seat->pointer_state.button_count))
        client_hold_end();
    return client_hold && !wlr_seat_pointer_has_grab(lw_seat);
}

/*! A press goes to the client under the pointer. */
static void client_press(const Hit *hit, const struct wlr_pointer_button_event *ev)
{
    wlr_seat_pointer_notify_button(lw_seat, ev->time_msec, ev->button,
                                   ev->state);
    if (client_hold || !hit->wl || wlr_seat_pointer_has_grab(lw_seat) ||
        lw_seat->pointer_state.focused_surface != hit->wl)
        return;
    client_hold = hit->wl;
    hold_x = cursor->x - hit->sx;
    hold_y = cursor->y - hit->sy;
    client_hold_destroy.notify = client_hold_gone;
    wl_signal_add(&hit->wl->events.destroy, &client_hold_destroy);
}

/*! The pointer while the screen is locked: over a lock surface, which gets
  the keyboard too, or over nothing. */
static void pointer_locked(guint32 time)
{
    Hit hit;

    memset(&hit, 0, sizeof(hit));
    lw_keyboard_refocus();
    hit.wl = lw_lock_surface_at(cursor->x, cursor->y, &hit.sx, &hit.sy);
    if (!hit.wl) show_cursor(OB_CURSOR_POINTER);
    set_client_pointer(&hit, time);
}

/* how the crossings of a move are told to the core */
static ObCrossingMode moved_mode = OB_CROSSING_NORMAL;

static void pointer_moved(guint32 time)
{
    Hit hit;
    guintptr over;
    WlrCanvas *c;

    if (!time) time = lw_now();
    if (lw_locked()) {
        pointer_locked(time);
        return;
    }
    hit_test(&hit);

    if (ptr_grabbed || implicit) {
        ObInputEvent e;
        guintptr to;

        memset(&e, 0, sizeof(e));
        e.type = OB_INPUT_MOTION;
        e.time = time;
        e.mods = mods_now();
        if (implicit)
            to = implicit_over;
        else if (ptr_owner_events && hit.canvas && !hit.surface)
            to = (guintptr)hit.canvas;
        else
            to = 0;
        /* menus see the pointer come and go while the core holds it */
        if (ptr_grabbed && ptr_owner_events) {
            guintptr x = hit.surface ? 0 :
                (guintptr)taker(hit.canvas, OB_CANVAS_INPUT_CROSSING);
            crossing(crossing_over, x, time, OB_CROSSING_NORMAL);
            crossing_over = x;
        }
        event_at(&e, to, implicit ? implicit_desktop : !to);
        deliver(&e);
        return;
    }

    if (client_holds()) {
        gint x, y;

        /* it may move while the button is down, also by itself */
        if (lw_surface_place(client_hold, &x, &y)) {
            hold_x = x;
            hold_y = y;
        }
        hit.wl = client_hold;
        hit.sx = cursor->x - hold_x;
        hit.sy = cursor->y - hold_y;
        set_client_pointer(&hit, time);
        return;
    }

    if (hit.layer) {
        crossing(crossing_over, 0, time, OB_CROSSING_NORMAL);
        crossing_over = 0;
        set_client_pointer(&hit, time);
        return;
    }

    /* crossings: canvases that ask, and clients */
    over = hit.surface ? hit_id(&hit) :
        (guintptr)taker(hit.canvas, OB_CANVAS_INPUT_CROSSING);
    if (!over && hit.canvas)
        over = (guintptr)hit.canvas;
    crossing(crossing_over, over, time, moved_mode);
    crossing_over = over;

    if (hit.surface) {
        set_client_pointer(&hit, time);
        return;
    }
    pointer_leaves(NULL);
    wlr_seat_pointer_notify_clear_focus(lw_seat);
    c = taker(hit.canvas, OB_CANVAS_INPUT_MOTION);
    show_cursor(hit.canvas ? hit.canvas->cursor : desktop_cursor);
    if (c) {
        ObInputEvent e;

        memset(&e, 0, sizeof(e));
        e.type = OB_INPUT_MOTION;
        e.time = time;
        e.mods = mods_now();
        event_at(&e, (guintptr)c, FALSE);
        deliver(&e);
    }
}

void lw_pointer_refresh(guint32 time)
{
    if (!cursor || swallow_motion) return;
    /* only where nothing holds the pointer: the core's moves and
       restacks change what is under it */
    if (ptr_grabbed || implicit) return;
    pointer_moved(time);
    lw_constraints_check();
}

gboolean lw_input_taken(void)
{
    /* a held press may still be the client's */
    return lw_locked() || kbd_grabbed || ptr_grabbed || (implicit && !held);
}

void lw_cursor_at(gdouble *x, gdouble *y)
{
    *x = cursor->x;
    *y = cursor->y;
}

void lw_cursor_place(gdouble x, gdouble y)
{
    wlr_cursor_warp_closest(cursor, NULL, x, y);
    lw_pointer_refresh(0);
}

static void drag_icon_follow(void)
{
    if (drag_icon)
        wlr_scene_node_set_position(&drag_icon->node, cursor->x, cursor->y);
}

/*! Moves the pointer as far as what holds it lets it. */
static void cursor_to(struct wlr_input_device *dev, gdouble x, gdouble y,
                      guint32 time)
{
    lw_constraints_check();
    if (!lw_constrain_motion(cursor->x, cursor->y, &x, &y)) return;
    wlr_cursor_warp_closest(cursor, dev, x, y);
    drag_icon_follow();
    pointer_moved(time);
    lw_constraints_check();
}

static void cursor_motion(struct wl_listener *l, void *data)
{
    struct wlr_pointer_motion_event *e = data;

    lw_relative_motion(e->time_msec, e->delta_x, e->delta_y, e->unaccel_dx,
                       e->unaccel_dy);
    cursor_to(&e->pointer->base, cursor->x + e->delta_x,
              cursor->y + e->delta_y, e->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *l, void *data)
{
    struct wlr_pointer_motion_absolute_event *e = data;
    /* where the last of these devices was: the pointer may be held, or have
       been moved by another */
    static struct wlr_pointer *last;
    static gdouble last_x, last_y;
    gdouble x, y, dx, dy;

    wlr_cursor_absolute_to_layout_coords(cursor, &e->pointer->base, e->x,
                                         e->y, &x, &y);
    dx = x - (last == e->pointer ? last_x : cursor->x);
    dy = y - (last == e->pointer ? last_y : cursor->y);
    last = e->pointer;
    last_x = x;
    last_y = y;
    if (dx || dy) lw_relative_motion(e->time_msec, dx, dy, dx, dy);
    cursor_to(&e->pointer->base, x, y, e->time_msec);
}

guint lw_x_button(guint32 b)
{
    switch (b) {
    case BTN_LEFT: return 1;
    case BTN_MIDDLE: return 2;
    case BTN_RIGHT: return 3;
    case BTN_SIDE: return 8;
    case BTN_EXTRA: return 9;
    }
    return 0;
}

static ButtonBinding *button_bound(guintptr over, guint button, guint mods)
{
    GList *it;

    mods = lw_only_modmasks(mods);
    for (it = button_bindings; it; it = g_list_next(it)) {
        ButtonBinding *b = it->data;
        if (b->over == over && b->button == button && b->mods == mods)
            return b;
    }
    return NULL;
}

/*! The binding covering what was hit, innermost first, and the window it
  is reported on. */
static ButtonBinding *binding_for(const Hit *hit, guint button, guint mods,
                                  guintptr *over)
{
    ButtonBinding *b;
    WlrCanvas *c, *press;

    /* a client: its own bindings, then its frame's */
    if (hit->surface && (b = button_bound(hit_id(hit), button, mods))) {
        *over = hit_id(hit);
        return b;
    }
    press = hit->surface ? NULL : taker(hit->canvas, OB_CANVAS_INPUT_PRESS);
    for (c = frame_of(hit); c; c = c->parent)
        if ((b = button_bound((guintptr)c, button, mods))) {
            /* reported on the part of the frame that takes presses, as X
               reports it on the innermost window that selected them */
            *over = press && is_inside((guintptr)c, (guintptr)press) ?
                (guintptr)press : (guintptr)c;
            return b;
        }
    return NULL;
}

static void core_button(guint button, gboolean press, guint32 time,
                        guintptr over, gboolean desktop)
{
    ObInputEvent e;

    memset(&e, 0, sizeof(e));
    e.type = press ? OB_INPUT_BUTTON_PRESS : OB_INPUT_BUTTON_RELEASE;
    e.time = time;
    e.mods = mods_now();
    e.button = button;
    event_at(&e, over, desktop);
    if (desktop) {
        Hit hit;
        hit_test(&hit);
        e.under = hit_id(&hit);
    }
    deliver(&e);
}

/*! The core took the pointer from a client that had a button down (it asked to
  be dragged): the seat has to know that the button is up too, or it would
  count one more from then on. The client hears nothing, as it isn't under
  the pointer while the core holds it. */
static void seat_let_go(guint32 code, guint32 time)
{
    const struct wlr_seat_pointer_state *p = &lw_seat->pointer_state;
    size_t i;

    if (p->focused_client) return;
    for (i = 0; i < p->button_count; ++i)
        if (p->buttons[i] == code) {
            wlr_seat_pointer_notify_button(lw_seat, time, code,
                                           WL_POINTER_BUTTON_STATE_RELEASED);
            return;
        }
}

static void cursor_button(struct wl_listener *l, void *data)
{
    struct wlr_pointer_button_event *ev = data;
    gboolean press = ev->state == WL_POINTER_BUTTON_STATE_PRESSED;
    guint button = lw_x_button(ev->button);
    Hit hit;

    tapping = 0;
    take(pressed, ev->button, TRUE);
    if (press) g_array_append_val(pressed, ev->button);
    if (take(muted, ev->button, TRUE) && !press) return;
    if (lw_locked()) {
        pointer_locked(ev->time_msec);
        wlr_seat_pointer_notify_button(lw_seat, ev->time_msec, ev->button,
                                       ev->state);
        return;
    }

    if (button && !press) buttons_down &= ~(1 << button);

    if (!press) {
        if (held) {
            /* the core never let the held press through */
            held = FALSE;
            if (button) core_button(button, FALSE, ev->time_msec,
                                    implicit_over, implicit_desktop);
            if (!buttons_down) implicit = FALSE;
            return;
        }
        if (ptr_grabbed || implicit) {
            seat_let_go(ev->button, ev->time_msec);
            if (button)
                core_button(button, FALSE, ev->time_msec,
                            implicit ? implicit_over :
                            (ptr_owner_events ? crossing_over : 0),
                            implicit ? implicit_desktop : FALSE);
            if (!buttons_down && implicit) {
                implicit = FALSE;
                lw_pointer_refresh(ev->time_msec);
            }
            return;
        }
        wlr_seat_pointer_notify_button(lw_seat, ev->time_msec, ev->button,
                                       ev->state);
        if (client_hold && !client_holds()) lw_pointer_refresh(ev->time_msec);
        return;
    }

    if (!ptr_grabbed && !implicit && client_holds()) {
        wlr_seat_pointer_notify_button(lw_seat, ev->time_msec, ev->button,
                                       ev->state);
        return;
    }
    hit_test(&hit);
    if (ptr_grabbed) {
        guintptr over = ptr_owner_events && !hit.surface ?
            (guintptr)taker(hit.canvas, OB_CANVAS_INPUT_PRESS) : 0;
        if (button) buttons_down |= 1 << button;
        if (button) core_button(button, TRUE, ev->time_msec, over, !over);
        return;
    }
    if (implicit) {
        if (button) {
            buttons_down |= 1 << button;
            core_button(button, TRUE, ev->time_msec, implicit_over,
                        implicit_desktop);
        }
        return;
    }

    {
        gboolean only;

        if (lw_xw_menu_click(hit.wl, ev->button, ev->time_msec,
                             cursor->x, cursor->y, &only))
        {
            set_client_pointer(&hit, ev->time_msec);
            if (only) {
                g_array_append_val(muted, ev->button);
                return;
            }
        }
    }

    lw_layer_clicked(hit.layer ? hit.wl : NULL);
    if (hit.layer) {
        client_press(&hit, ev);
        return;
    }

    if (button) {
        ButtonBinding *b;
        guintptr over = 0;
        guint mods = mods_now();

        if ((b = binding_for(&hit, button, mods, &over)) ||
            (!hit.surface &&
             (over = (guintptr)taker(hit.canvas, OB_CANVAS_INPUT_PRESS))) ||
            (!hit.surface && !hit.canvas))
        {
            buttons_down |= 1 << button;
            implicit = TRUE;
            implicit_over = over;
            implicit_desktop = !over;
            if (b && b->hold) {
                held = TRUE;
                held_press = *ev;
                held_surface = hit.wl;
            }
            if (b && b->cursor != OB_CURSOR_NONE) show_cursor(b->cursor);
            core_button(button, TRUE, ev->time_msec, over, !over);
            /* it may keep the pointer until the button is up */
            lw_constraints_check();
            return;
        }
    }
    /* the client's */
    if (hit.surface) {
        WlrSurface *s = hit.surface;
        if (s->toplevel && !s->toplevel->base->surface->mapped) return;
    }
    client_press(&hit, ev);
}

void lw_pass_click(guint32 time)
{
    if (!held) return;
    held = FALSE;
    implicit = FALSE;
    buttons_down = 0;
    /* the press goes to the client after all, and what follows with it */
    if (held_surface) {
        Hit hit;
        hit_test(&hit);
        set_client_pointer(&hit, held_press.time_msec);
        client_press(&hit, &held_press);
    }
}

static void cursor_axis(struct wl_listener *l, void *data)
{
    struct wlr_pointer_axis_event *ev = data;
    Hit hit;

    tapping = 0;

    if (lw_locked()) {
        pointer_locked(ev->time_msec);
        wlr_seat_pointer_notify_axis(lw_seat, ev->time_msec, ev->orientation,
                                     ev->delta, ev->delta_discrete,
                                     ev->source, ev->relative_direction);
        return;
    }
    hit_test(&hit);
    if (ptr_grabbed || implicit ||
        (!hit.surface && !hit.layer && !client_holds()))
    {
        /* scrolling is buttons 4 to 7 to the core, as on X */
        guint b;
        guintptr over;

        if (ev->delta == 0) return;
        if (ev->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL)
            b = ev->delta < 0 ? 4 : 5;
        else
            b = ev->delta < 0 ? 6 : 7;
        over = implicit ? implicit_over :
            (guintptr)taker(hit.canvas, OB_CANVAS_INPUT_PRESS);
        if (!over && !implicit) {
            ButtonBinding *bb = binding_for(&hit, b, mods_now(), &over);
            if (!bb) over = 0;
        }
        core_button(b, TRUE, ev->time_msec, over, !over);
        /* the press can close the menu it was over */
        if (!lw_canvas_alive(over) && !lw_surface_lookup(over)) over = 0;
        core_button(b, FALSE, ev->time_msec, over, !over);
        return;
    }
    wlr_seat_pointer_notify_axis(lw_seat, ev->time_msec, ev->orientation,
                                 ev->delta, ev->delta_discrete, ev->source,
                                 ev->relative_direction);
}

static void cursor_frame(struct wl_listener *l, void *data)
{
    wlr_seat_pointer_notify_frame(lw_seat);
}

void lw_bind_button(guintptr over, guint button, guint mods, gboolean hold,
                     ObCursor c)
{
    ButtonBinding *b;

    if (button_bound(over, button, mods)) return;
    b = g_new0(ButtonBinding, 1);
    b->over = over;
    b->button = button;
    b->mods = mods;
    b->hold = hold;
    b->cursor = c;
    button_bindings = g_list_prepend(button_bindings, b);
}

void lw_unbind_button(guintptr over, guint button, guint mods)
{
    ButtonBinding *b = button_bound(over, button, mods);

    if (b) {
        button_bindings = g_list_remove(button_bindings, b);
        g_free(b);
    }
}

void lw_input_forget(guintptr id)
{
    GList *it, *next;

    for (it = button_bindings; it; it = next) {
        ButtonBinding *b = it->data;
        next = g_list_next(it);
        if (b->over == id) {
            button_bindings = g_list_delete_link(button_bindings, it);
            g_free(b);
        }
    }
    if (crossing_over == id) crossing_over = 0;
    if (implicit && implicit_over == id) implicit_over = 0;
}

/* the pointer */

static const gchar *cursor_name(ObCursor c)
{
    switch (c) {
    case OB_CURSOR_NONE:
    case OB_CURSOR_POINTER: return "default";
    case OB_CURSOR_BUSYPOINTER: return "progress";
    case OB_CURSOR_BUSY: return "wait";
    case OB_CURSOR_MOVE: return "move";
    case OB_CURSOR_NORTH: return "n-resize";
    case OB_CURSOR_NORTHEAST: return "ne-resize";
    case OB_CURSOR_EAST: return "e-resize";
    case OB_CURSOR_SOUTHEAST: return "se-resize";
    case OB_CURSOR_SOUTH: return "s-resize";
    case OB_CURSOR_SOUTHWEST: return "sw-resize";
    case OB_CURSOR_WEST: return "w-resize";
    case OB_CURSOR_NORTHWEST: return "nw-resize";
    default: return "default";
    }
}

static void show_cursor(ObCursor c)
{
    wlr_cursor_set_xcursor(cursor, xcursors, cursor_name(c));
}

struct wlr_xcursor_image *lw_default_cursor(void)
{
    struct wlr_xcursor *x = xcursors ?
        wlr_xcursor_manager_get_xcursor(xcursors, "default", 1) : NULL;

    return x && x->image_count ? x->images[0] : NULL;
}

static ObCursor desktop_cursor = OB_CURSOR_POINTER;

void lw_set_cursor(ObCanvasId id, ObCursor c)
{
    /* the desktop's, for none */
    if (id)
        ((WlrCanvas*)id)->cursor = c;
    else
        desktop_cursor = c;
}

gboolean lw_grab_pointer(gboolean grab, gboolean owner_events,
                          gboolean confine, ObCursor c, guint32 time)
{
    if (grab && lw_locked()) return FALSE;
    ptr_grabbed = grab;
    ptr_owner_events = owner_events;
    grab_cursor = c;
    if (grab) {
        /* the client under the pointer loses it */
        client_hold_end();
        wlr_seat_pointer_notify_clear_focus(lw_seat);
        crossing(crossing_over, 0, time, OB_CROSSING_GRAB);
        crossing_over = 0;
        lw_constraints_check();
        show_cursor(c);
    } else {
        lw_pointer_refresh(time);
    }
    return TRUE;
}

gboolean lw_pointer_position(gint *x, gint *y)
{
    *x = cursor->x;
    *y = cursor->y;
    return TRUE;
}

void lw_pointer_warp(gint x, gint y, gboolean swallow)
{
    gdouble to_x = x, to_y = y;

    /* the core's own grabs end what holds the pointer; without one, that
       stays true to the client */
    if (!lw_constrain_motion(cursor->x, cursor->y, &to_x, &to_y)) return;
    wlr_cursor_warp_closest(cursor, NULL, to_x, to_y);
    if (!swallow) pointer_moved(0);
}

/* the screen lock */

/*! Whoever gets the input now never hears of the keys and buttons down. */
static void mute_held(void)
{
    GList *it;

    for (it = keyboards; it; it = g_list_next(it)) {
        Keyboard *k = it->data;
        g_array_set_size(k->muted, 0);
        g_array_append_vals(k->muted, k->wlr->keycodes,
                            k->wlr->num_keycodes);
    }
    g_array_set_size(muted, 0);
    g_array_append_vals(muted, pressed->data, pressed->len);

    client_hold_end();
    drop_client_grabs();
    wlr_seat_pointer_notify_clear_focus(lw_seat);
    /* nobody is there to hear these: the seat forgets the buttons */
    while (lw_seat->pointer_state.button_count)
        wlr_seat_pointer_notify_button(lw_seat, lw_now(),
                                       lw_seat->pointer_state.buttons[0],
                                       WL_POINTER_BUTTON_STATE_RELEASED);
}

void lw_input_lock(void)
{
    repeat_stop();
    mute_held();
    crossing(crossing_over, 0, lw_now(), OB_CROSSING_GRAB);
    crossing_over = 0;
    /* a click held for the core to decide on is lost */
    implicit = held = FALSE;
    implicit_over = 0;
    held_surface = NULL;
    buttons_down = 0;
    g_array_set_size(core_keys, 0);
    lw_begin(0);
    lw_events->input_cancelled();
    lw_end();
    pointer_moved(0);
}

void lw_input_unlock(void)
{
    mute_held();
    /* not the lock's, which may be none */
    show_cursor(OB_CURSOR_POINTER);
    lw_keyboard_refocus();
    /* the focus goes back where it was, not where the pointer is */
    moved_mode = OB_CROSSING_UNGRAB;
    pointer_moved(0);
    moved_mode = OB_CROSSING_NORMAL;
    lw_constraints_check();
}

/* other consoles */

void lw_input_away(void)
{
    GList *it;

    repeat_stop();
    /* libinput says so too, but wlroots only hears it with the first event
       after the user is back: until then a client would repeat the key */
    for (it = keyboards; it; it = g_list_next(it)) {
        struct wlr_keyboard *k = ((Keyboard*)it->data)->wlr;

        if (((Keyboard*)it->data)->virtual) continue;
        while (k->num_keycodes) {
            struct wlr_keyboard_key_event e = {
                .time_msec = lw_now(),
                .keycode = k->keycodes[k->num_keycodes - 1],
                .update_state = true,
                .state = WL_KEYBOARD_KEY_STATE_RELEASED
            };
            wlr_keyboard_notify_key(k, &e);
        }
    }
    /* or letting go of the button would drop it */
    cancel_drag();
    while (pressed->len) {
        struct wlr_pointer_button_event e = {
            .time_msec = lw_now(),
            .button = g_array_index(pressed, guint, pressed->len - 1),
            .state = WL_POINTER_BUTTON_STATE_RELEASED
        };
        const guint code = e.button;

        cursor_button(NULL, &e);
        /* not again when it comes */
        g_array_append_val(muted, code);
    }
    wlr_seat_pointer_notify_frame(lw_seat);
}

static void seat_request_cursor(struct wl_listener *l, void *data)
{
    struct wlr_seat_pointer_request_set_cursor_event *e = data;

    if (lw_seat->pointer_state.focused_client == e->seat_client)
        wlr_cursor_set_surface(cursor, e->surface, e->hotspot_x,
                               e->hotspot_y);
}

static void seat_request_selection(struct wl_listener *l, void *data)
{
    struct wlr_seat_request_set_selection_event *e = data;

    wlr_seat_set_selection(lw_seat, e->source, e->serial);
}

static void seat_request_primary(struct wl_listener *l, void *data)
{
    struct wlr_seat_request_set_primary_selection_event *e = data;

    wlr_seat_set_primary_selection(lw_seat, e->source, e->serial);
}

/* what is dragged from a client to another */

static void seat_request_drag(struct wl_listener *l, void *data)
{
    struct wlr_seat_request_start_drag_event *e = data;

    /* wlroots' Xwayland can't have one without a source */
    if (e->drag->source && !lw_input_taken() &&
        wlr_seat_validate_pointer_grab_serial(lw_seat, e->origin, e->serial))
    {
        /* from here on others hear the pointer too */
        client_hold_end();
        wlr_seat_start_pointer_drag(lw_seat, e->drag, e->serial);
    } else if (e->drag->source)
        wlr_data_source_destroy(e->drag->source);
}

static void drag_icon_gone(struct wl_listener *l, void *data)
{
    wl_list_remove(&drag_icon_destroy.link);
    drag_icon = NULL;
}

static void drag_over(void *data)
{
    /* clients weren't told of the keyboard meanwhile */
    wlr_seat_keyboard_notify_clear_focus(lw_seat);
    lw_keyboard_refocus();
    lw_pointer_refresh(0);
}

static void drag_gone(struct wl_listener *l, void *data)
{
    wl_list_remove(&drag_destroy.link);
    /* the seat still has it: look what is under the pointer after */
    wl_event_loop_add_idle(wl_display_get_event_loop(lw_display), drag_over,
                           NULL);
}

static void seat_start_drag(struct wl_listener *l, void *data)
{
    struct wlr_drag *drag = data;

    drag_destroy.notify = drag_gone;
    wl_signal_add(&drag->events.destroy, &drag_destroy);
    if (!drag->icon) return;
    drag_icon = wlr_scene_drag_icon_create(lw_layers[WLR_LAYER_OVERLAY],
                                           drag->icon);
    if (!drag_icon) return;
    drag_icon_destroy.notify = drag_icon_gone;
    wl_signal_add(&drag_icon->node.events.destroy, &drag_icon_destroy);
    drag_icon_follow();
}

static void update_caps(void)
{
    uint32_t caps = WL_SEAT_CAPABILITY_POINTER;

    if (keyboards) caps |= WL_SEAT_CAPABILITY_KEYBOARD;
    wlr_seat_set_capabilities(lw_seat, caps);
}

static void input_new(struct wl_listener *l, void *data)
{
    struct wlr_input_device *dev = data;

    switch (dev->type) {
    case WLR_INPUT_DEVICE_KEYBOARD:
        new_keyboard(dev, FALSE);
        break;
    case WLR_INPUT_DEVICE_POINTER:
        wlr_cursor_attach_input_device(cursor, dev);
        break;
    default:
        break;
    }
    update_caps();
}


/* virtual input, from tools that type and click (wtype, wlrctl, the
   contract tests) */

static void vkeyboard_new(struct wl_listener *l, void *data)
{
    struct wlr_virtual_keyboard_v1 *vk = data;

    new_keyboard(&vk->keyboard.base, TRUE);
    lw_idle_watch(&vk->keyboard.base);
    update_caps();
}

static void vpointer_new(struct wl_listener *l, void *data)
{
    struct wlr_virtual_pointer_v1_new_pointer_event *e = data;

    wlr_cursor_attach_input_device(cursor, &e->new_pointer->pointer.base);
    lw_idle_watch(&e->new_pointer->pointer.base);
}

void lw_input_startup(struct wlr_backend *backend)
{
    struct wlr_virtual_keyboard_manager_v1 *vkm;
    struct wlr_virtual_pointer_manager_v1 *vpm;

    key_bindings = g_array_new(FALSE, FALSE, sizeof(KeyBinding));
    client_kbd_destroy.notify = client_kbd_gone;
    wl_list_init(&client_kbd_destroy.link);
    /* bindings are looked up before any keyboard shows up */
    keymap = make_keymap();
    core_keys = g_array_new(FALSE, FALSE, sizeof(guint));
    pressed = g_array_new(FALSE, FALSE, sizeof(guint));
    muted = g_array_new(FALSE, FALSE, sizeof(guint));
    repeat.timer = wl_event_loop_add_timer(
        wl_display_get_event_loop(lw_display), repeat_again, NULL);

    lw_seat = wlr_seat_create(lw_display, "seat0");
    request_cursor.notify = seat_request_cursor;
    wl_signal_add(&lw_seat->events.request_set_cursor, &request_cursor);
    request_selection.notify = seat_request_selection;
    wl_signal_add(&lw_seat->events.request_set_selection,
                  &request_selection);
    request_primary.notify = seat_request_primary;
    wl_signal_add(&lw_seat->events.request_set_primary_selection,
                  &request_primary);
    request_drag.notify = seat_request_drag;
    wl_signal_add(&lw_seat->events.request_start_drag, &request_drag);
    start_drag.notify = seat_start_drag;
    wl_signal_add(&lw_seat->events.start_drag, &start_drag);

    cursor = wlr_cursor_create();
    wlr_cursor_attach_output_layout(cursor, lw_layout);
    xcursors = wlr_xcursor_manager_create(g_getenv("XCURSOR_THEME"), 24);
    wlr_xcursor_manager_load(xcursors, 1);

    motion.notify = cursor_motion;
    wl_signal_add(&cursor->events.motion, &motion);
    motion_absolute.notify = cursor_motion_absolute;
    wl_signal_add(&cursor->events.motion_absolute, &motion_absolute);
    button.notify = cursor_button;
    wl_signal_add(&cursor->events.button, &button);
    axis.notify = cursor_axis;
    wl_signal_add(&cursor->events.axis, &axis);
    frame.notify = cursor_frame;
    wl_signal_add(&cursor->events.frame, &frame);

    new_input.notify = input_new;
    wl_signal_add(&backend->events.new_input, &new_input);

    vkm = wlr_virtual_keyboard_manager_v1_create(lw_display);
    new_vkeyboard.notify = vkeyboard_new;
    wl_signal_add(&vkm->events.new_virtual_keyboard, &new_vkeyboard);
    vpm = wlr_virtual_pointer_manager_v1_create(lw_display);
    new_vpointer.notify = vpointer_new;
    wl_signal_add(&vpm->events.new_virtual_pointer, &new_vpointer);
    update_caps();
}

void lw_keyboards_shutdown(void)
{
    while (keyboards) keyboard_free(keyboards->data);
}

void lw_input_shutdown(void)
{
    /* the backend's go after this, and let go of what is down */
    client_hold_end();
    lw_keyboards_shutdown();
    wl_event_source_remove(repeat.timer);
    repeat.timer = NULL;
    wl_list_remove(&new_input.link);
    wl_list_remove(&new_vkeyboard.link);
    wl_list_remove(&new_vpointer.link);
    wl_list_remove(&request_cursor.link);
    wl_list_remove(&request_selection.link);
    wl_list_remove(&request_primary.link);
    wl_list_remove(&request_drag.link);
    wl_list_remove(&start_drag.link);
    wl_list_remove(&motion.link);
    wl_list_remove(&motion_absolute.link);
    wl_list_remove(&button.link);
    wl_list_remove(&axis.link);
    wl_list_remove(&frame.link);
    wlr_xcursor_manager_destroy(xcursors);
    wlr_cursor_destroy(cursor);
    g_list_free_full(button_bindings, g_free);
    button_bindings = NULL;
    g_array_free(key_bindings, TRUE);
    g_array_free(core_keys, TRUE);
    g_array_free(pressed, TRUE);
    g_array_free(muted, TRUE);
    if (keymap) xkb_keymap_unref(keymap);
    keymap = NULL;
}
