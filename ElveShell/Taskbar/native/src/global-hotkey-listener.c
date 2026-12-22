// global-hotkey-listener
//
// Usage: global-hotkey-listener id=Mod4+space id2=Control+Shift+v ...
//
// Grabs every given combo on the X11/XWayland root window and prints the
// matching id on stdout (one line per activation). Also prints "launcher"
// when the Super key is pressed and released without any other key.
// The binding list comes from shortcuts-table.js, so nothing is hard-coded here.

#include <X11/Xlib.h>
#include <X11/XF86keysym.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BINDINGS 32
#define SUPER_ONLY Mod4Mask

struct binding {
    char id[48];
    KeySym symbol;
    KeyCode code;
    unsigned int mods;
};

static struct binding bindings[MAX_BINDINGS];
static int binding_count = 0;

static int ignored_error(Display *display, XErrorEvent *event) {
    (void)display; (void)event;
    return 0;
}

static unsigned int modifier_from_name(const char *name) {
    if (!strcmp(name, "Mod4")) return Mod4Mask;
    if (!strcmp(name, "Mod1")) return Mod1Mask;
    if (!strcmp(name, "Control")) return ControlMask;
    if (!strcmp(name, "Shift")) return ShiftMask;
    return 0;
}

// "id=Mod4+Shift+space"
static int parse_binding(Display *display, char *arg, struct binding *out) {
    char *eq = strchr(arg, '=');
    if (!eq) return 0;
    *eq = '\0';
    snprintf(out->id, sizeof(out->id), "%s", arg);
    out->mods = 0;
    char *spec = eq + 1;
    char *part;
    char *rest = spec;
    while ((part = strsep(&rest, "+")) != NULL) {
        if (rest != NULL) { out->mods |= modifier_from_name(part); continue; }
        out->symbol = XStringToKeysym(part);
    }
    if (out->symbol == NoSymbol) return 0;
    out->code = XKeysymToKeycode(display, out->symbol);
    return out->code != 0;
}

static void grab_binding(Display *display, Window root, const struct binding *b) {
    // Grab with and without NumLock / CapsLock so the combo always fires.
    const unsigned int variants[] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };
    for (size_t i = 0; i < sizeof(variants) / sizeof(variants[0]); i++)
        XGrabKey(display, b->code, b->mods | variants[i], root, False, GrabModeAsync, GrabModeAsync);
}

static const char *id_for_event(const XKeyEvent *event) {
    const unsigned int state = event->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
    for (int i = 0; i < binding_count; i++)
        if (bindings[i].code == event->keycode && bindings[i].mods == state) return bindings[i].id;
    return NULL;
}

static void emit(const char *id) {
    puts(id);
    fflush(stdout);
}

int main(int argc, char **argv) {
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "cannot connect to X11/XWayland\n");
        return 2;
    }
    XSetErrorHandler(ignored_error);
    const Window root = DefaultRootWindow(display);

    for (int i = 1; i < argc && binding_count < MAX_BINDINGS; i++) {
        if (parse_binding(display, argv[i], &bindings[binding_count])) {
            grab_binding(display, root, &bindings[binding_count]);
            binding_count++;
        } else {
            fprintf(stderr, "ignoring binding '%s'\n", argv[i]);
        }
    }

    // Raw key events: needed to see a lone Super tap. Chords (Super+V, ...) are NOT
    // reported from here: raw events cannot consume the key, so the focused
    // application would also receive it (typing a stray "v"). Chords come from the
    // XGrabKey grabs below on X11, from KWin's script shortcuts, or from compositor
    // keybinds running elve-ctl.
    int xi_opcode = 0, xi_event = 0, xi_error = 0;
    if (XQueryExtension(display, "XInputExtension", &xi_opcode, &xi_event, &xi_error)) {
        unsigned char mask[(XI_LASTEVENT + 7) / 8];
        memset(mask, 0, sizeof(mask));
        XISetMask(mask, XI_RawKeyPress);
        XISetMask(mask, XI_RawKeyRelease);
        XIEventMask event_mask = { .deviceid = XIAllMasterDevices, .mask_len = sizeof(mask), .mask = mask };
        XISelectEvents(display, root, &event_mask, 1);
    }
    XSync(display, False);

    const KeyCode left_super = XKeysymToKeycode(display, XK_Super_L);
    const KeyCode right_super = XKeysymToKeycode(display, XK_Super_R);
    int super_down = 0, super_chord = 0;

    for (;;) {
        XEvent event;
        XNextEvent(display, &event);

        if (event.type == GenericEvent && event.xcookie.extension == xi_opcode
            && XGetEventData(display, &event.xcookie)) {
            const XIRawEvent *raw = event.xcookie.data;
            const KeyCode keycode = (KeyCode)raw->detail;
            const int is_super = keycode == left_super || keycode == right_super;
            if (event.xcookie.evtype == XI_RawKeyPress) {
                if (is_super) {
                    super_down = 1;
                    super_chord = 0;
                } else if (super_down) {
                    super_chord = 1;
                }
            } else if (event.xcookie.evtype == XI_RawKeyRelease && is_super) {
                if (super_down && !super_chord) emit("launcher");
                super_down = 0;
                super_chord = 0;
            }
            XFreeEventData(display, &event.xcookie);
            continue;
        }

        if (event.type == KeyPress) {
            const char *id = id_for_event(&event.xkey);
            if (id) emit(id);
        }
    }
}
