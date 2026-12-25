/* An Xwayland that does not start, for "survive xwayland": it hangs up on the
   compositor and ends a little later. With FAKE_XWAYLAND=slow it does neither
   until the compositor hangs up. */

#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    const char *s = getenv("WAYLAND_SOCKET"), *how = getenv("FAKE_XWAYLAND");
    struct pollfd p = { s ? atoi(s) : -1, 0, 0 };

    if (how && !strcmp(how, "slow")) {
        poll(&p, 1, 20000);
        return 1;
    }
    close(p.fd);
    usleep(300000);
    return 1;
}
