/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   appicon.h for the Lumen window manager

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

/*! The files of icons: of a pin of the shelf, of an application. */

#ifndef __appicon_h
#define __appicon_h

#include <glib.h>

/*! An icon's file: a path, or a name found under the folders of a theme, or
  NULL. To be freed. */
gchar *app_icon_file(const gchar *theme, const gchar *icon);

/*! The file of the icon that an application's desktop file names, looked for
  in the shelf's theme and then in the one that all fall back to; or NULL. id
  is what the application calls itself, which may be anything. */
gchar *app_icon_of(const gchar *id);

#endif
