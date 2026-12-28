/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   appstart.h for the Lumen window manager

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

/*! The applications that somebody starts: which one a desktop file or a
  command is, and the word on the session bus that one was. The disk is read
  in a thread, never while the window manager waits. */

#ifndef __appstart_h
#define __appstart_h

#include <glib.h>

typedef struct {
    gchar   *id;        /*!< its desktop file's name, without .desktop */
    gchar   *name;      /*!< what the user calls it, or NULL */
    gchar   *icon;      /*!< the file of its icon, or NULL */
    gchar   *wmclass;   /*!< the class its desktop file says, or NULL */
    gchar   *program;   /*!< what it runs, when that is all that its command
                             says; or NULL */
    gboolean terminal;  /*!< it shows in the window of a terminal */
} ObApp;

void app_free(ObApp *app);

/*! A desktop file's command without its field codes (%u...): nothing is opened
  with it */
gchar *app_plain_command(const gchar *exec);

/*! How well a desktop file's name fits a window: 2 as a whole, 1 the last part
  of one such as org.example.Editor, or 0 */
gint app_id_fits(const gchar *id, const gchar *name);

/*! Windows of that class, or that name (either may be NULL), are its own */
gboolean app_has_window(const ObApp *app, const gchar *class,
                        const gchar *name);

/*! A command of a program that shows no window of its own to wait for: the
  start menu, a screenshot, a list to choose from. */
gboolean app_windowless(const gchar *command);

/*! The application of a desktop file, a path or the name of an installed one;
  NULL if it can't be read or isn't one to show. theme is the icons'. It reads
  the disk. */
ObApp *app_of_file(const gchar *file, const gchar *theme);

/*! The installed application that a command starts, by the Exec of its desktop
  file, or NULL. With known, any that isn't installed too, or that isn't one to
  show: the command is known to open a window. It reads the disk. */
ObApp *app_of_command(const gchar *command, const gchar *theme,
                      gboolean known);

/*! What was found, to be freed by who gets it; or NULL */
typedef void (*ObAppFound)(guint serial, ObApp *app);

/*! The same two in a thread: found is called later, always, from the main
  loop. FALSE, and it is not, while too many are being looked for. */
gboolean app_find_file(const gchar *file, const gchar *theme, guint serial,
                       ObAppFound found);
gboolean app_find_command(const gchar *command, const gchar *theme,
                          gboolean known, guint serial, ObAppFound found);

/*! Told of each application that another program started (GIO says so on the
  session bus): its desktop file, its process or 0, and its startup id or
  NULL. All of it comes from outside. */
typedef void (*ObAppLaunched)(const gchar *file, gint pid,
                              const gchar *startup_id);

void app_launched_startup(ObAppLaunched launched);
void app_launched_shutdown(void);

/*! Reads what the signal carries. FALSE if it isn't as it should be; else file
  and startup_id (which may be NULL) are to be freed. */
gboolean app_launched_read(GVariant *args, gchar **file, gint *pid,
                           gchar **startup_id);

#endif
