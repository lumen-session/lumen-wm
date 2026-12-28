/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   What a sandboxed client may see of the compositor. An ordinary client
   connects to WAYLAND_DISPLAY; a second one connects through a
   wp_security_context_v1 socket, as a sandbox does. Prints TAP. */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <wayland-client.h>

#include "security-context-v1-client-protocol.h"

/* what a sandboxed client must not see */
static const char *const privileged[] = {
    "wp_security_context_manager_v1",
    "zwlr_screencopy_manager_v1",
    "zwlr_data_control_manager_v1",
    "zwp_virtual_keyboard_manager_v1",
    "zwlr_virtual_pointer_manager_v1",
    "zwlr_layer_shell_v1",
    "zwlr_foreign_toplevel_manager_v1",
    "zwlr_output_manager_v1",
    "zwlr_output_power_manager_v1",
    "ext_session_lock_manager_v1",
    "lumen_state_v1",
    NULL
};

/* everything it may see: a new global of the compositor fails the test until
   it is put here or with the privileged ones */
static const char *const ordinary[] = {
    "wl_compositor", "wl_subcompositor", "wl_shm", "wl_drm",
    "zwp_linux_dmabuf_v1", "wl_data_device_manager",
    /* as with the clipboard, only the client with the keyboard has it */
    "zwp_primary_selection_device_manager_v1", "wl_seat", "wl_output",
    "zxdg_output_manager_v1", "xdg_wm_base", "zxdg_decoration_manager_v1",
    "org_kde_kwin_server_decoration_manager",
    "xdg_activation_v1", "xwayland_shell_v1",
    /* games run in sandboxes too */
    "zwp_relative_pointer_manager_v1", "zwp_pointer_constraints_v1",
    /* and so do players and browsers */
    "ext_idle_notifier_v1", "zwp_idle_inhibit_manager_v1",
    NULL
};

#define MAX_GLOBALS 64

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *registry;
    int n;
    struct { char interface[64]; uint32_t name, version; } g[MAX_GLOBALS];
} Client;

static int tests, failed;

static void ok(bool pass, const char *what, const char *which)
{
    printf("%sok %d - %s %s\n", pass ? "" : "not ", ++tests, which, what);
    if (!pass) failed = 1;
}

static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version)
{
    Client *c = data;

    if (c->n == MAX_GLOBALS) return;
    snprintf(c->g[c->n].interface, sizeof(c->g[0].interface), "%s",
             interface);
    c->g[c->n].name = name;
    c->g[c->n++].version = version;
}

static void global_remove(void *data, struct wl_registry *registry,
                          uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = {
    global, global_remove
};

static bool client_open(Client *c, const char *socket)
{
    memset(c, 0, sizeof(*c));
    if (!(c->dpy = wl_display_connect(socket))) return false;
    c->registry = wl_display_get_registry(c->dpy);
    wl_registry_add_listener(c->registry, &registry_listener, c);
    return wl_display_roundtrip(c->dpy) >= 0;
}

static int find(const Client *c, const char *interface)
{
    int i;

    for (i = 0; i < c->n; ++i)
        if (!strcmp(c->g[i].interface, interface)) return i;
    return -1;
}

static bool listed(const char *const *list, const char *interface)
{
    for (; *list; ++list)
        if (!strcmp(*list, interface)) return true;
    return false;
}

/*! Makes a socket a sandbox would hand to its clients. */
static bool sandbox(Client *c, const char *path, int *close_fd)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    struct wp_security_context_manager_v1 *manager;
    struct wp_security_context_v1 *context;
    int i, fd, pipes[2];

    i = find(c, "wp_security_context_manager_v1");
    if (i < 0) return false;
    manager = wl_registry_bind(c->registry, c->g[i].name,
                               &wp_security_context_manager_v1_interface, 1);
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    unlink(path);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 ||
        listen(fd, 1) < 0 || pipe(pipes) < 0)
        return false;
    context = wp_security_context_manager_v1_create_listener(manager, fd,
                                                             pipes[0]);
    wp_security_context_v1_set_sandbox_engine(context, "org.lumen.test");
    wp_security_context_v1_commit(context);
    wp_security_context_v1_destroy(context);
    *close_fd = pipes[1];
    if (wl_display_roundtrip(c->dpy) < 0) return false;
    close(fd);
    close(pipes[0]);
    return true;
}

int main(void)
{
    Client plain, boxed;
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    char path[100];
    int i, close_fd = -1;
    bool made;

    if (!runtime || !client_open(&plain, NULL)) {
        printf("Bail out! no compositor on WAYLAND_DISPLAY\n");
        return 2;
    }
    for (i = 0; privileged[i]; ++i)
        ok(find(&plain, privileged[i]) >= 0, privileged[i],
           "an ordinary client sees");

    snprintf(path, sizeof(path), "%s/sandboxed", runtime);
    made = sandbox(&plain, path, &close_fd);
    ok(made, "can be made", "a security context");
    if (made) made = client_open(&boxed, path);
    ok(made, "connects", "a sandboxed client");
    if (!made) goto out;

    for (i = 0; privileged[i]; ++i)
        ok(find(&boxed, privileged[i]) < 0, privileged[i],
           "a sandboxed client does not see");
    for (i = 0; i < boxed.n; ++i)
        ok(listed(ordinary, boxed.g[i].interface), boxed.g[i].interface,
           "a sandboxed client may see");
    ok(find(&boxed, "wl_compositor") >= 0 && find(&boxed, "xdg_wm_base") >= 0
       && find(&boxed, "wl_seat") >= 0 && find(&boxed, "wl_shm") >= 0,
       "to show windows", "a sandboxed client has what it needs");

    /* a hidden global cannot be bound by guessing its number either */
    i = find(&plain, "zwlr_screencopy_manager_v1");
    if (i >= 0) {
        /* only the name of the interface goes over the wire */
        struct wl_interface guess = wl_callback_interface;

        guess.name = plain.g[i].interface;
        wl_registry_bind(boxed.registry, plain.g[i].name, &guess, 1);
        ok(wl_display_roundtrip(boxed.dpy) < 0 &&
           wl_display_get_error(boxed.dpy) == EPROTO,
           "by its number", "a sandboxed client cannot bind a hidden global");
    }
    wl_display_disconnect(boxed.dpy);
out:
    if (close_fd >= 0) close(close_fd);
    unlink(path);
    wl_display_disconnect(plain.dpy);
    printf("1..%d\n", tests);
    return failed;
}
