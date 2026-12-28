/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   appicon.c for the Lumen window manager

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
#include "config.h"

#include <string.h>
#include <glib/gstdio.h>

/*! A theme's icon under one folder of data (scalable first, then the sizes,
  in any context directory). */
static gchar *themed(const gchar *data, const gchar *theme, const gchar *icon)
{
    static const gchar *sizes[] = { "scalable", "48x48", "64x64", "32x32",
                                    "small", "128x128", "256x256", "512x512",
                                    NULL };
    static const gchar *exts[] = { "svg", "png", NULL };
    gchar *found = NULL;
    gint z, e;

    for (z = 0; sizes[z] && !found; ++z) {
        gchar *base = g_build_filename(data, "icons", theme, sizes[z], NULL);
        GDir *dir = g_dir_open(base, 0, NULL);
        const gchar *ctx;

        while (dir && !found && (ctx = g_dir_read_name(dir)))
            for (e = 0; exts[e] && !found; ++e) {
                found = g_strdup_printf("%s/%s/%s.%s", base, ctx, icon,
                                        exts[e]);
                if (!g_file_test(found, G_FILE_TEST_IS_REGULAR)) {
                    g_free(found);
                    found = NULL;
                }
            }
        if (dir) g_dir_close(dir);
        g_free(base);
    }
    return found;
}

/*! One of no theme, in the folder where they were before there were any. */
static gchar *pixmap(const gchar *data, const gchar *icon)
{
    static const gchar *ends[] = { ".svg", ".png", ".xpm", "", NULL };
    gint e;

    for (e = 0; ends[e]; ++e) {
        gchar *name = g_strconcat(icon, ends[e], NULL);
        gchar *file = g_build_filename(data, "pixmaps", name, NULL);

        g_free(name);
        if (g_file_test(file, G_FILE_TEST_IS_REGULAR)) return file;
        g_free(file);
    }
    return NULL;
}

gchar *app_icon_file(const gchar *theme, const gchar *icon)
{
    const gchar * const *dirs = g_get_system_data_dirs();
    gchar *found = NULL;
    gint d;

    if (!icon || !*icon) return NULL;
    if (g_path_is_absolute(icon))
        return g_file_test(icon, G_FILE_TEST_IS_REGULAR) ?
               g_strdup(icon) : NULL;
    if (!theme || !*theme) return NULL;

    for (d = 0; dirs[d] && !found; ++d)
        found = themed(dirs[d], theme, icon);
    /* what the user installed without being root */
    if (!found) found = themed(g_get_user_data_dir(), theme, icon);
    if (!found && !strchr(icon, '/')) {
        found = pixmap(g_get_user_data_dir(), icon);
        for (d = 0; dirs[d] && !found; ++d) found = pixmap(dirs[d], icon);
    }
    return found;
}

/*! What the desktop file of an application says its icon is, or NULL. */
static gchar *desktop_icon(const gchar *id)
{
    GKeyFile *kf = g_key_file_new();
    gchar *file = g_strdup_printf("applications/%s.desktop", id);
    gchar *icon = NULL;

    if (g_key_file_load_from_data_dirs(kf, file, NULL, G_KEY_FILE_NONE, NULL))
        icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
    g_free(file);
    g_key_file_free(kf);
    return icon;
}

/*! Adds the icons of the desktop files in a folder that name the class of
  their windows, to those of the folders before it. */
static void add_classes(GHashTable *icons, const gchar *folder)
{
    GDir *dir = g_dir_open(folder, 0, NULL);
    const gchar *f;

    while (dir && (f = g_dir_read_name(dir))) {
        GKeyFile *kf;
        gchar *file, *class = NULL, *icon = NULL;

        if (!g_str_has_suffix(f, ".desktop")) continue;
        kf = g_key_file_new();
        file = g_build_filename(folder, f, NULL);
        if (g_key_file_load_from_file(kf, file, G_KEY_FILE_NONE, NULL)) {
            class = g_key_file_get_string(kf, "Desktop Entry",
                                          "StartupWMClass", NULL);
            icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
        }
        if (class && *class && icon && *icon) {
            gchar *low = g_ascii_strdown(class, -1);

            if (g_hash_table_contains(icons, low))
                g_free(low);
            else {
                g_hash_table_insert(icons, low, icon);
                icon = NULL;
            }
        }
        g_free(class);
        g_free(icon);
        g_free(file);
        g_key_file_free(kf);
    }
    if (dir) g_dir_close(dir);
}

/*! The icon of the desktop file that says the windows of that class are its
  own, or NULL. They are all read, but only again once a folder changed. */
static gchar *class_icon(const gchar *class)
{
    static GHashTable *icons = NULL;
    static guint64 read_at = 0;
    const gchar * const *sys = g_get_system_data_dirs();
    GPtrArray *folders = g_ptr_array_new_with_free_func(g_free);
    guint64 changed = 0;
    gchar *low, *icon;
    guint i;

    /* the user's own first, which stand for the system's */
    g_ptr_array_add(folders, g_build_filename(g_get_user_data_dir(),
                                              "applications", NULL));
    for (i = 0; sys[i]; ++i)
        g_ptr_array_add(folders,
                        g_build_filename(sys[i], "applications", NULL));
    for (i = 0; i < folders->len; ++i) {
        GStatBuf st;

        if (!g_stat(g_ptr_array_index(folders, i), &st))
            changed = changed * 31 + (guint64)st.st_mtim.tv_sec * 1000 +
                st.st_mtim.tv_nsec / 1000000;
    }
    if (!icons || changed != read_at) {
        if (icons) g_hash_table_destroy(icons);
        icons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                      g_free);
        for (i = 0; i < folders->len; ++i)
            add_classes(icons, g_ptr_array_index(folders, i));
        read_at = changed;
    }
    g_ptr_array_free(folders, TRUE);
    low = g_ascii_strdown(class, -1);
    icon = g_strdup(g_hash_table_lookup(icons, low));
    g_free(low);
    return icon;
}

gchar *app_icon_of(const gchar *id)
{
    gchar *icon, *file;

    /* a name, not a way out of the folder */
    if (!id || !*id || strchr(id, '/')) return NULL;
    if (!(icon = desktop_icon(id))) {
        gchar *low = g_ascii_strdown(id, -1);

        icon = desktop_icon(low);
        g_free(low);
    }
    if (!icon) icon = class_icon(id);
    if (!(file = app_icon_file(config_shelf_icon_theme, icon)))
        file = app_icon_file("hicolor", icon);
    g_free(icon);
    return file;
}
