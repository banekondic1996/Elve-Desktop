#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <poll.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

// The layer-shell XML includes the xdg_popup type for its optional popup
// request. This helper never calls that request, so provide only the type
// descriptor needed by wayland-scanner without pulling in all xdg-shell code.
const struct wl_interface xdg_popup_interface = {
    "xdg_popup", 1, 0, NULL, 0, NULL
};

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct wl_surface *surface;
static struct zwlr_layer_surface_v1 *layer_surface;
static int configured;

struct buffer_state {
    struct wl_buffer *buffer;
    struct buffer_state *next;
};
static struct buffer_state *buffers;

static void on_closed(void *data, struct zwlr_layer_surface_v1 *s) {
    (void)data; (void)s; exit(0);
}
static void on_configure(void *data, struct zwlr_layer_surface_v1 *s,
                         uint32_t serial, uint32_t width, uint32_t height) {
    (void)data; (void)width; (void)height;
    zwlr_layer_surface_v1_ack_configure(s, serial);
    configured = 1;
}
static const struct zwlr_layer_surface_v1_listener layer_listener = { on_configure, on_closed };

static void on_buffer_release(void *data, struct wl_buffer *released) {
    struct buffer_state *state = data;
    if (released) wl_buffer_destroy(released);
    if (buffers == state) {
        buffers = state->next;
    } else {
        struct buffer_state *cursor = buffers;
        while (cursor && cursor->next != state) cursor = cursor->next;
        if (cursor) cursor->next = state->next;
    }
    free(state);
}
static const struct wl_buffer_listener buffer_listener = { on_buffer_release };

static struct wl_buffer *make_buffer(void) {
    int fd = memfd_create("elve-layer-shell", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, 4) < 0) { if (fd >= 0) close(fd); return NULL; }
    void *data = mmap(NULL, 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) { close(fd); return NULL; }
    memset(data, 0, 4); munmap(data, 4);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, 4);
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool); close(fd);
    return buffer;
}

static int attach_transparent_buffer(void) {
    struct wl_buffer *buffer = make_buffer();
    if (!buffer) return -1;
    struct buffer_state *state = calloc(1, sizeof(*state));
    if (!state) { wl_buffer_destroy(buffer); return -1; }
    state->buffer = buffer;
    state->next = buffers;
    buffers = state;
    wl_buffer_add_listener(buffer, &buffer_listener, state);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, 1, 1);
    return 0;
}

static void set_surface_state(const char *edge, int thickness, int enabled) {
    if (!layer_surface) return;
    const int horizontal = !strcmp(edge, "top") || !strcmp(edge, "bottom");
    uint32_t anchor = !strcmp(edge, "top") ? (1|4|8) :
                      !strcmp(edge, "bottom") ? (2|4|8) :
                      !strcmp(edge, "left") ? (1|2|4) : (1|2|8);
    zwlr_layer_surface_v1_set_anchor(layer_surface, anchor);
    zwlr_layer_surface_v1_set_size(layer_surface, horizontal ? 0 : thickness,
                                   horizontal ? thickness : 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_surface, enabled ? thickness : 0);
    zwlr_layer_surface_v1_set_margin(layer_surface, 0, 0, 0, 0);
}

static void update_surface(const char *edge, int thickness, int enabled) {
    if (!layer_surface) return;
    set_surface_state(edge, thickness, enabled);
    if (configured && attach_transparent_buffer() < 0) return;
    wl_surface_commit(surface);
    wl_display_flush(display);
}

static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version) {
    (void)data;
    if (!strcmp(interface, "wl_compositor"))
        compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version > 4 ? 4 : version);
    else if (!strcmp(interface, "wl_shm"))
        shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    else if (!strcmp(interface, "zwlr_layer_shell_v1"))
        layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version > 4 ? 4 : version);
}
static void global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}
static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(void) {
    display = wl_display_connect(NULL);
    if (!display) { fprintf(stderr, "cannot connect to Wayland\n"); return 2; }
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(display);
    if (!compositor || !shm || !layer_shell) {
        fprintf(stderr, "wlr-layer-shell is not advertised by this compositor\n"); return 3;
    }
    surface = wl_compositor_create_surface(compositor);
    layer_surface = zwlr_layer_shell_v1_get_layer_surface(layer_shell, surface, NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "elve-taskbar-reservation");
    zwlr_layer_surface_v1_add_listener(layer_surface, &layer_listener, NULL);
    struct wl_region *empty = wl_compositor_create_region(compositor);
    wl_surface_set_input_region(surface, empty); wl_region_destroy(empty);
    // Commit the layer state first. Layer-shell forbids attaching a buffer
    // before the compositor has sent the initial configure event.
    set_surface_state("bottom", 94, 1);
    wl_surface_commit(surface); wl_display_roundtrip(display);
    if (!configured || attach_transparent_buffer() < 0) return 4;
    wl_surface_commit(surface); wl_display_roundtrip(display);

    char line[256];
    struct pollfd fds[2] = {
        { .fd = STDIN_FILENO, .events = POLLIN },
        { .fd = wl_display_get_fd(display), .events = POLLIN }
    };
    for (;;) {
        while (wl_display_dispatch_pending(display) > 0) {}
        wl_display_flush(display);
        if (poll(fds, 2, -1) < 0) break;
        if (fds[1].revents & (POLLIN | POLLERR | POLLHUP)) {
            if (wl_display_dispatch(display) < 0) break;
        }
        if (fds[0].revents & (POLLIN | POLLERR | POLLHUP)) {
            if (!fgets(line, sizeof(line), stdin)) break;
            char edge[16] = "bottom"; int thickness = 0, enabled = 0;
            if (sscanf(line, "update %15s %d %d", edge, &thickness, &enabled) == 3)
                update_surface(edge, thickness, enabled);
        }
    }
    return 0;
}
