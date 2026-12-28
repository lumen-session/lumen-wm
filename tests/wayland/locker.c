/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   A screen locker without a picture nor a password, for a session that
   starts locked: "locker DIR" writes a line in DIR/ran, locks, and unlocks
   once there is a DIR/unlock. It dies without unlocking if there is a
   DIR/die, which it removes. */

#define _GNU_SOURCE
#include "client.h"

static void l_locked(void *d, struct ext_session_lock_v1 *l) { *(int*)d = 1; }
static void l_finished(void *d, struct ext_session_lock_v1 *l) { exit(2); }
static const struct ext_session_lock_v1_listener lock_listener = {
    l_locked, l_finished
};

int main(int argc, char **argv)
{
    struct ext_session_lock_v1 *l;
    int locked = 0;
    FILE *f;

    if (argc < 2 || chdir(argv[1]) || !(f = fopen("ran", "a"))) return 1;
    setup();
    l = ext_session_lock_manager_v1_lock(locks);
    ext_session_lock_v1_add_listener(l, &lock_listener, &locked);
    if (!WAIT(locked)) return 1;
    fprintf(f, "%d\n", (int)getpid());
    fclose(f);
    while (access("unlock", F_OK)) {
        if (!access("die", F_OK)) {
            unlink("die");
            _exit(3);
        }
        run_for(20);
    }
    ext_session_lock_v1_unlock_and_destroy(l);
    wl_display_roundtrip(dpy);
    return 0;
}
