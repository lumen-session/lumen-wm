/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Preloaded into the Lumen under test: says each opacity it gives a picture.
   A client that looks at the screen has it drawn, so it can't tell that
   nothing else would have. */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>

struct wlr_scene_buffer;

void wlr_scene_buffer_set_opacity(struct wlr_scene_buffer *b, float opacity)
{
    static void (*real)(struct wlr_scene_buffer*, float);

    if (!real) *(void**)&real = dlsym(RTLD_NEXT, __func__);
    fprintf(stderr, "opacity %.4f\n", opacity);
    real(b, opacity);
}
