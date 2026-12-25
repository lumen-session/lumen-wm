/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   Clients from another pid namespace, for tests/wayland/teardown.c: loaded
   with LD_PRELOAD into Lumen, no client has a pid it knows. */

#include <sys/types.h>
#include <wayland-server-core.h>

void wl_client_get_credentials(struct wl_client *client, pid_t *pid,
                               uid_t *uid, gid_t *gid)
{
    if (pid) *pid = 0;
    if (uid) *uid = 0;
    if (gid) *gid = 0;
}
