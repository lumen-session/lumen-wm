/* A preloaded library: a window called "gone" closes while the window manager
   asks for its shape. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/extensions/shape.h>

XRectangle *XShapeGetRectangles(Display *d, Window w, int kind, int *count,
                                int *ordering)
{
    XRectangle *(*real)(Display*, Window, int, int*, int*) =
        dlsym(RTLD_NEXT, "XShapeGetRectangles");
    char *name = NULL;

    if (XFetchName(d, w, &name) && name && !strcmp(name, "gone"))
        XDestroyWindow(d, w);
    if (name) XFree(name);
    /* it stays like this when there is no answer */
    *count = 1;
    return real(d, w, kind, count, ordering);
}
