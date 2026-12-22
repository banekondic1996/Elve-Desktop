// send-keys: inject a key chord into the running session.
//
// Usage: send-keys meta+d        (Show Desktop)
//        send-keys ctrl+v        (paste)
//        send-keys ctrl+shift+v
//
// Tries, in order: KWin fake-input (KDE Wayland), zwp_virtual_keyboard
// (labwc / wlroots), XTest (X11 / XWayland).
// Exit status 0 means the chord was delivered to one of them.

#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "kde-fake-input-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"

#define MAX_KEYS 8

struct key { const char *name; uint32_t evdev; const char *keysym; };

// evdev codes from linux/input-event-codes.h
static const struct key KEYS[] = {
    {"ctrl", 29, "Control_L"}, {"shift", 42, "Shift_L"}, {"alt", 56, "Alt_L"},
    {"meta", 125, "Super_L"}, {"super", 125, "Super_L"},
    {"space", 57, "space"}, {"tab", 15, "Tab"}, {"enter", 28, "Return"}, {"esc", 1, "Escape"},
    {"up", 103, "Up"}, {"down", 108, "Down"}, {"left", 105, "Left"}, {"right", 106, "Right"},
    {"q",16,"q"},{"w",17,"w"},{"e",18,"e"},{"r",19,"r"},{"t",20,"t"},{"y",21,"y"},{"u",22,"u"},
    {"i",23,"i"},{"o",24,"o"},{"p",25,"p"},{"a",30,"a"},{"s",31,"s"},{"d",32,"d"},{"f",33,"f"},
    {"g",34,"g"},{"h",35,"h"},{"j",36,"j"},{"k",37,"k"},{"l",38,"l"},{"z",44,"z"},{"x",45,"x"},
    {"c",46,"c"},{"v",47,"v"},{"b",48,"b"},{"n",49,"n"},{"m",50,"m"},
    {"1",2,"1"},{"2",3,"2"},{"3",4,"3"},{"4",5,"4"},{"5",6,"5"},
    {"6",7,"6"},{"7",8,"7"},{"8",9,"8"},{"9",10,"9"},{"0",11,"0"},
};

static const struct key *chord[MAX_KEYS];
static int chord_len = 0;

static int parse_chord(char *text) {
    char *part, *rest = text;
    while ((part = strsep(&rest, "+")) != NULL) {
        for (char *c = part; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
        const struct key *found = NULL;
        for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++)
            if (!strcmp(KEYS[i].name, part)) { found = &KEYS[i]; break; }
        if (!found || chord_len >= MAX_KEYS) return 0;
        chord[chord_len++] = found;
    }
    return chord_len > 0;
}

struct globals {
    struct wl_seat *seat;
    struct zwp_virtual_keyboard_manager_v1 *vk_manager;
    struct org_kde_kwin_fake_input *fake_input;
};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
    struct globals *g = data;
    if (!strcmp(interface, wl_seat_interface.name) && !g->seat)
        g->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    else if (!strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name) && !g->vk_manager)
        g->vk_manager = wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
    else if (!strcmp(interface, org_kde_kwin_fake_input_interface.name) && !g->fake_input && version >= 4)
        g->fake_input = wl_registry_bind(registry, name, &org_kde_kwin_fake_input_interface, 4);
}
static void registry_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener registry_listener = { registry_global, registry_remove };

static uint32_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}

// Press every key in order, release in reverse order.
#define PLAY(DOWN_UP_CALL)                                                      \
    for (int i = 0; i < chord_len; i++) { DOWN_UP_CALL(chord[i], 1); }          \
    for (int i = chord_len - 1; i >= 0; i--) { DOWN_UP_CALL(chord[i], 0); }

static int send_kde(struct wl_display *display, struct globals *g) {
    org_kde_kwin_fake_input_authenticate(g->fake_input, "Elve Desktop", "Send a key chord for the shell");
    if (wl_display_roundtrip(display) < 0) return 1;
#define KDE_KEY(k, state) do { org_kde_kwin_fake_input_keyboard_key(g->fake_input, (k)->evdev, (state)); wl_display_roundtrip(display); } while (0)
    PLAY(KDE_KEY)
#undef KDE_KEY
    return wl_display_roundtrip(display) < 0;
}

static int send_virtual_keyboard(struct wl_display *display, struct globals *g) {
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *keymap = context ? xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
    char *text = keymap ? xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1) : NULL;
    int result = 1;
    if (text) {
        const size_t size = strlen(text) + 1;
        const int fd = memfd_create("elve-keymap", MFD_CLOEXEC);
        if (fd >= 0 && write(fd, text, size) == (ssize_t)size) {
            struct zwp_virtual_keyboard_v1 *kb =
                zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(g->vk_manager, g->seat);
            zwp_virtual_keyboard_v1_keymap(kb, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)size);
            if (wl_display_roundtrip(display) >= 0) {
#define VK_KEY(k, state) do { zwp_virtual_keyboard_v1_key(kb, now_ms(), (k)->evdev, (state)); wl_display_roundtrip(display); } while (0)
                PLAY(VK_KEY)
#undef VK_KEY
                result = 0;
            }
            zwp_virtual_keyboard_v1_destroy(kb);
        }
        if (fd >= 0) close(fd);
        free(text);
    }
    if (keymap) xkb_keymap_unref(keymap);
    if (context) xkb_context_unref(context);
    return result;
}

static int send_wayland(void) {
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) return 1;
    struct globals g = {0};
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, &g);
    int result = 1;
    if (wl_display_roundtrip(display) >= 0) {
        if (g.fake_input) result = send_kde(display, &g);
        if (result && g.vk_manager && g.seat) result = send_virtual_keyboard(display, &g);
    }
    wl_display_disconnect(display);
    return result;
}

static int send_x11(void) {
    Display *display = XOpenDisplay(NULL);
    if (!display) return 1;
    int a, b, c, d;
    if (!XTestQueryExtension(display, &a, &b, &c, &d)) { XCloseDisplay(display); return 1; }
    KeyCode codes[MAX_KEYS];
    for (int i = 0; i < chord_len; i++) {
        codes[i] = XKeysymToKeycode(display, XStringToKeysym(chord[i]->keysym));
        if (!codes[i]) { XCloseDisplay(display); return 1; }
    }
    for (int i = 0; i < chord_len; i++) { XTestFakeKeyEvent(display, codes[i], True, CurrentTime); XFlush(display); usleep(30000); }
    for (int i = chord_len - 1; i >= 0; i--) { XTestFakeKeyEvent(display, codes[i], False, CurrentTime); XFlush(display); usleep(30000); }
    XSync(display, False);
    XCloseDisplay(display);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2 || !parse_chord(argv[1])) {
        fputs("usage: send-keys <chord>   e.g. send-keys meta+d\n", stderr);
        return 2;
    }
    if (getenv("WAYLAND_DISPLAY") && send_wayland() == 0) return 0;
    if (getenv("DISPLAY") && send_x11() == 0) return 0;
    fputs("No compositor keyboard injection interface is available\n", stderr);
    return 1;
}
