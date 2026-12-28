/* What a glass theme asks of the programs inside its windows: a style sheet of
   Lumen's own, which the user's gtk.css imports. */

#include "gtkstyle.h"
#include "config.h"

#include <stdio.h>
#include <string.h>

#define SHEET "lumen-glass.css"
#define IMPORT "@import url(\"" SHEET "\");\n"

static void shadow(GString *s, gint x, gint y, gint blur, const gchar *color,
                   gint strength)
{
    guint r = 0, g = 0, b = 0;
    gchar alpha[G_ASCII_DTOSTR_BUF_SIZE];

    if (color && color[0] == '#' && strlen(color) == 7) {
        const guint32 c = g_ascii_strtoull(color + 1, NULL, 16);
        r = c >> 16, g = (c >> 8) & 0xff, b = c & 0xff;
    }
    g_ascii_formatd(alpha, sizeof(alpha), "%.2f", strength / 100.0);
    g_string_append_printf(s, "%s%dpx %dpx %dpx rgba(%u, %u, %u, %s)",
                           s->len ? ", " : "", x, y, blur, r, g, b, alpha);
}

static gchar *sheet(gboolean on)
{
    const ObTextEffect *sh = &config_shelf_text_shadow;
    const ObTextEffect *ol = &config_shelf_text_outline;
    GString *list = g_string_new(NULL);
    gchar *out;
    gint x, y;

    /* the outline first, as the first of the shadows is on top */
    if (on && ol->on && ol->size > 0)
        for (y = -1; y <= 1; ++y)
            for (x = -1; x <= 1; ++x)
                if (x || y)
                    shadow(list, x * ol->size, y * ol->size, 0, ol->color,
                           ol->strength);
    if (on && sh->on)
        shadow(list, sh->distance, sh->distance, sh->size, sh->color,
               sh->strength);

    out = list->len ?
        g_strdup_printf("/* written by Lumen: a glass theme is in use */\n"
                        "* {\n    text-shadow: %s;\n"
                        "    -gtk-icon-shadow: %s;\n}\n",
                        list->str, list->str) :
        g_strdup("/* written by Lumen: no glass theme is in use */\n");
    g_string_free(list, TRUE);
    return out;
}

static void apply_to(const gchar *version, const gchar *text, gboolean on)
{
    gchar *dir = g_build_filename(g_get_user_config_dir(), version, NULL);
    gchar *mine = g_build_filename(dir, SHEET, NULL);
    gchar *user = g_build_filename(dir, "gtk.css", NULL);
    gchar *had = NULL;

    /* one who never chose glass is left alone */
    if (on || g_file_test(mine, G_FILE_TEST_EXISTS)) {
        g_mkdir_with_parents(dir, 0700);
        g_file_set_contents(mine, text, -1, NULL);
    }
    if (on) {
        GError *e = NULL;

        /* a gtk.css that is there but can't be read is not written over */
        if (!g_file_get_contents(user, &had, NULL, &e) &&
            !g_error_matches(e, G_FILE_ERROR, G_FILE_ERROR_NOENT))
            ;
        else if (!had || !strstr(had, SHEET)) {
            gchar *now = g_strconcat(IMPORT, had ? had : "", NULL);
            /* an @import goes before any rule. Written where it is, as
               g_file_set_contents would replace a link with a file */
            FILE *f = fopen(user, "w");

            if (f) {
                fputs(now, f);
                fclose(f);
            }
            g_free(now);
        }
        g_clear_error(&e);
    }
    g_free(had);
    g_free(user);
    g_free(mine);
    g_free(dir);
}

void gtkstyle_apply(gboolean on)
{
    gchar *text = sheet(on);
    /* an outline and a shadow that are both off leave nothing to import */
    const gboolean any = strstr(text, "text-shadow") != NULL;

    apply_to("gtk-3.0", text, any);
    apply_to("gtk-4.0", text, any);
    g_free(text);
}
