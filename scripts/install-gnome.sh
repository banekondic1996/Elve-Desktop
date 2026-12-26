#!/bin/sh
# Installs and enables the Elve Shell GNOME extension for the current user.
set -e
HERE=$(cd "$(dirname "$0")/.." && pwd)
SRC="$HERE/gnome-extension/elve-shell@elve"
[ -d "$SRC" ] || SRC="$HERE/usr/lib/elve/gnome-extension/elve-shell@elve"
DST="${XDG_DATA_HOME:-$HOME/.local/share}/gnome-shell/extensions/elve-shell@elve"
mkdir -p "$DST"
cp -rf "$SRC"/* "$DST"/
if command -v glib-compile-schemas >/dev/null 2>&1 && [ -d "$DST/schemas" ]; then glib-compile-schemas "$DST/schemas"; fi
if command -v gnome-extensions >/dev/null 2>&1; then
  gnome-extensions enable elve-shell@elve 2>/dev/null || true
fi
if command -v gsettings >/dev/null 2>&1; then
  cur=$(gsettings get org.gnome.shell enabled-extensions 2>/dev/null || echo "@as []")
  case "$cur" in *elve-shell@elve*) ;; *)
    new=$(printf '%s' "$cur" | sed "s/^@as //; s/\]$/, 'elve-shell@elve']/; s/\[, /[/")
    gsettings set org.gnome.shell enabled-extensions "$new" 2>/dev/null || true ;;
  esac
fi
echo "Installed to $DST. On Wayland, log out/in once so GNOME Shell discovers it."
echo "If the bridge needs it: (cd <app>/Taskbar && npm install dbus-next)"
