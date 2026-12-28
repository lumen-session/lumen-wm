#ifndef ob__gtkstyle_h
#define ob__gtkstyle_h

#include <glib.h>

/*! What is inside a window is drawn by its application, so with on the shadow
  and the outline of the shelf's texts are given to GTK's, in the user's
  gtk.css; without it they are taken back. A GTK program reads it as it starts.
*/
void gtkstyle_apply(gboolean on);

#endif
