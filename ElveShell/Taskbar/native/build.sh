#!/bin/sh
# Builds the small native helpers.  Usage: native/build.sh [target ...]   (default: all)
#   send-keys               key injection (Win+D, Ctrl+V): KWin fake-input / virtual keyboard / XTest
#   global-hotkey-listener  global shortcuts under X11 / XWayland
#   foreign-toplevel-listener  window list on wlroots compositors (labwc)
#   layer-shell-reservation reserves screen space for the taskbar on wlroots compositors
#   wl-relay                Wayland relay giving the NW.js taskbar a real wl_surface input region (libc only)
# Needs: gcc, pkg-config, wayland-scanner and dev headers for
#   x11 xi xtst wayland-client xkbcommon
# Generated protocol sources go to native/build, binaries to native/bin.
set -eu
cd "$(dirname "$0")"
mkdir -p build bin

# scan <protocol xml> <generated basename>
scan() {
    wayland-scanner client-header "protocols/$1.xml" "build/$2-client-protocol.h"
    wayland-scanner private-code  "protocols/$1.xml" "build/$2-protocol.c"
}
cc() { gcc -O2 -Wall -Wextra -Ibuild "$@"; }

build_send_keys() {
    scan virtual-keyboard-unstable-v1 virtual-keyboard-unstable-v1
    scan kde-fake-input kde-fake-input
    cc -o bin/send-keys src/send-keys.c build/virtual-keyboard-unstable-v1-protocol.c build/kde-fake-input-protocol.c \
        $(pkg-config --cflags --libs wayland-client xkbcommon x11 xtst)
}
build_global_hotkey_listener() {
    cc -o bin/global-hotkey-listener src/global-hotkey-listener.c $(pkg-config --cflags --libs x11 xi)
}
build_foreign_toplevel_listener() {
    scan wlr-foreign-toplevel-management-unstable-v1 wlr-foreign-toplevel-management
    cc -o bin/foreign-toplevel-listener src/foreign-toplevel-listener.c build/wlr-foreign-toplevel-management-protocol.c \
        $(pkg-config --cflags --libs wayland-client)
}
build_layer_shell_reservation() {
    scan wlr-layer-shell-unstable-v1 wlr-layer-shell-unstable-v1
    cc -o bin/layer-shell-reservation src/layer-shell-reservation.c build/wlr-layer-shell-unstable-v1-protocol.c \
        $(pkg-config --cflags --libs wayland-client)
}
build_wl_relay() {
    # No libwayland: the relay speaks the wire protocol itself. Static when libc.a exists, so the
    # binary also runs on distributions with an older glibc.
    gcc -O2 -Wall -Wextra -static -o bin/elve-wl-relay src/wl-relay.c 2>/dev/null \
        || gcc -O2 -Wall -Wextra -o bin/elve-wl-relay src/wl-relay.c
}

targets="${*:-all}"
for target in $targets; do
    case "$target" in
        send-keys)                 build_send_keys ;;
        global-hotkey-listener)    build_global_hotkey_listener ;;
        foreign-toplevel-listener) build_foreign_toplevel_listener ;;
        layer-shell-reservation)   build_layer_shell_reservation ;;
        wl-relay)                  build_wl_relay ;;
        all) build_wl_relay; build_send_keys; build_global_hotkey_listener; build_foreign_toplevel_listener; build_layer_shell_reservation ;;
        *) echo "unknown target: $target" >&2; exit 2 ;;
    esac
    echo "built $target"
done
