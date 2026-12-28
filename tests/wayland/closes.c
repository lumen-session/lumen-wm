/* Preloaded into the Lumen under test: says when it closes a descriptor that
   isn't open, which by then could have been another's. */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

int close(int fd)
{
    static int (*next)(int);
    int r;

    if (!next) next = (int (*)(int))dlsym(RTLD_NEXT, "close");
    r = next(fd);
    /* what Lumen starts has it too */
    if (r < 0 && errno == EBADF && fd >= 0 &&
        !strcmp(program_invocation_short_name, "lumen-wm"))
    {
        dprintf(2, "closed twice: descriptor %d\n", fd);
        errno = EBADF;
    }
    return r;
}
