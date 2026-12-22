#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-foreign-toplevel-management-client-protocol.h"

struct toplevel {
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char *id, *title, *app_id;
    int minimized, maximized, fullscreen, activated;
    int announced;
    struct toplevel *next;
};
static struct wl_display *display;
static struct wl_registry *registry;
static struct wl_seat *seat;
static struct zwlr_foreign_toplevel_manager_v1 *manager;
static struct toplevel *windows;

static void json_string(const char *value) {
    putchar('"');
    for (const unsigned char *p=(const unsigned char *)(value ? value : ""); *p; p++) {
        if (*p=='"' || *p=='\\') putchar('\\');
        if (*p=='\n') { fputs("\\n", stdout); continue; }
        putchar(*p);
    }
    putchar('"');
}
static void emit_window(const char *type, struct toplevel *w) {
    printf("{\"type\":"); json_string(type); printf(",\"handle\":"); json_string(w->id);
    printf(",\"title\":"); json_string(w->title);
    printf(",\"app_id\":"); json_string(w->app_id);
    printf(",\"minimized\":%s,\"maximized\":%s,\"fullscreen\":%s,\"active\":%s}\n",
        w->minimized?"true":"false", w->maximized?"true":"false",
        w->fullscreen?"true":"false", w->activated?"true":"false");
    fflush(stdout);
}
static void state(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *states) {
    struct toplevel *w=data; w->minimized=w->maximized=w->fullscreen=w->activated=0;
    uint32_t *value;
    wl_array_for_each(value, states) {
        // zwlr_foreign_toplevel_handle_v1.state is an enum, not a bit mask.
        if (*value==ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED) w->maximized=1;
        else if (*value==ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) w->minimized=1;
        else if (*value==ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) w->activated=1;
        else if (*value==ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN) w->fullscreen=1;
    }
    (void)handle;
}
static void title(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *value) {
    struct toplevel *w=data; free(w->title); w->title=strdup(value ? value : ""); (void)handle;
    emit_window("title_changed", w);
}
static void app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *value) {
    struct toplevel *w=data; free(w->app_id); w->app_id=strdup(value ? value : ""); (void)handle;
    emit_window("app_id_changed", w);
}
static void output_enter(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output) { (void)data;(void)handle;(void)output; }
static void output_leave(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output) { (void)data;(void)handle;(void)output; }
static void done(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle) {
    struct toplevel *w=data;
    emit_window(w->announced ? "state_changed" : "new_toplevel", w);
    w->announced=1; (void)handle;
}
static void closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle) {
    struct toplevel *w=data; emit_window("closed", w);
    struct toplevel **cursor=&windows; while (*cursor && *cursor!=w) cursor=&(*cursor)->next;
    if (*cursor) *cursor=w->next;
    free(w->id); free(w->title); free(w->app_id); free(w);
    (void)handle;
}
// Version 3 compositors (labwc, sway, ...) send `parent` for every toplevel; a missing handler is not
// harmless, an event the client does not know kills the connection.
static void parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct zwlr_foreign_toplevel_handle_v1 *p) { (void)data;(void)handle;(void)p; }
static const struct zwlr_foreign_toplevel_handle_v1_listener toplevel_listener = {
    title, app_id, output_enter, output_leave, state, done, closed, parent
};
static void new_toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *m,
                         struct zwlr_foreign_toplevel_handle_v1 *handle) {
    struct toplevel *w=calloc(1,sizeof(*w));
    w->handle=handle; w->id=malloc(32); snprintf(w->id,32,"%p",(void *)handle);
    w->title=strdup("Window"); w->app_id=strdup(""); w->next=windows; windows=w;
    zwlr_foreign_toplevel_handle_v1_add_listener(handle,&toplevel_listener,w);
    (void)data; (void)m;
}
static void finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)data; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = { new_toplevel, finished };
static void global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version) {
    (void)data;
    if (!strcmp(iface,"wl_seat") && !seat) seat=wl_registry_bind(r,name,&wl_seat_interface,1);
    else if (!strcmp(iface,"zwlr_foreign_toplevel_manager_v1")) {
        manager=wl_registry_bind(r,name,&zwlr_foreign_toplevel_manager_v1_interface,version>3?3:version);
        zwlr_foreign_toplevel_manager_v1_add_listener(manager,&manager_listener,NULL);
    }
}
static void global_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data;(void)r;(void)name; }
static const struct wl_registry_listener registry_listener={global,global_remove};

static void command(char *line) {
    char verb[32], id[64]; if (sscanf(line,"%31s %63s",verb,id)!=2) return;
    for (struct toplevel *w=windows; w; w=w->next) if (!strcmp(w->id,id)) {
        if ((!strcmp(verb,"focus") || !strcmp(verb,"activate")) && seat) {
            if (w->minimized) zwlr_foreign_toplevel_handle_v1_unset_minimized(w->handle);
            zwlr_foreign_toplevel_handle_v1_activate(w->handle,seat);
        }
        else if (!strcmp(verb,"minimize")) zwlr_foreign_toplevel_handle_v1_set_minimized(w->handle);
        else if (!strcmp(verb,"close")) zwlr_foreign_toplevel_handle_v1_close(w->handle);
        else if (!strcmp(verb,"maximize")) zwlr_foreign_toplevel_handle_v1_set_maximized(w->handle);
        break;
    }
    wl_display_flush(display);
}
int main(void) {
    display=wl_display_connect(NULL); if(!display) return 2;
    registry=wl_display_get_registry(display); wl_registry_add_listener(registry,&registry_listener,NULL);
    wl_display_roundtrip(display);
    if(!manager) { fprintf(stderr,"wlr-foreign-toplevel-management is unavailable\n"); return 3; }
    wl_display_roundtrip(display);
    struct pollfd fds[2]={{STDIN_FILENO,POLLIN,0},{wl_display_get_fd(display),POLLIN,0}}; char line[160];
    for(;;) {
        while(wl_display_dispatch_pending(display)>0){} wl_display_flush(display);
        if(poll(fds,2,-1)<0) break;
        if(fds[1].revents&(POLLIN|POLLERR|POLLHUP) && wl_display_dispatch(display)<0) break;
        if(fds[0].revents&(POLLIN|POLLERR|POLLHUP)) { if(!fgets(line,sizeof(line),stdin)) break; command(line); }
    }
    return 0;
}
