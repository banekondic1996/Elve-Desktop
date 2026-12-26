#!/bin/sh
# Builds dist/Elve-Shell-<arch>.AppImage from this folder.
#
#   sh scripts/build-appimage.sh
#
# Needs (on the machine that builds):
#   - an NW.js runtime folder containing the `nw` binary (default: node_modules/nw/nwjs, the one
#     `npm install` downloads; or point NW_DIR at an unpacked nwjs-sdk-v0.xx-linux-x64 folder)
#   - npm (installs dbus-next and sortablejs into the image)
#   - appimagetool (found in PATH, or APPIMAGETOOL=/path, or downloaded from GitHub into dist/tools)
# Prebuilt helpers in ElveShell/Taskbar/native/bin and the addon
# native/nw-input-region/build/Release/nw_input_region.node are copied as they are.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="${OUT:-$ROOT/dist}"
ARCH="${ARCH:-$(uname -m)}"
NW_DIR="${NW_DIR:-$ROOT/node_modules/nw/nwjs}"
APPDIR="$OUT/ElveShell.AppDir"
TAB="$ROOT/ElveShell/Taskbar"

fail() { echo "build-appimage: $*" >&2; exit 1; }

[ -x "$NW_DIR/nw" ] || fail "no NW.js runtime at $NW_DIR/nw.
  npm install && npm rebuild nw --nwjs_build_type=sdk     (downloads it), or
  NW_DIR=/path/to/nwjs-folder sh scripts/build-appimage.sh"
for helper in layer-shell-reservation foreign-toplevel-listener send-keys global-hotkey-listener elve-wl-relay; do
  [ -x "$TAB/native/bin/$helper" ] || fail "native/bin/$helper is missing: run  npm run build-native"
done
[ -f "$TAB/native/nw-input-region/build/Release/nw_input_region.node" ] \
  || fail "the input-region addon is not built (native/nw-input-region/build/Release/nw_input_region.node)"

echo "== AppDir: $APPDIR"
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/lib/elve" "$APPDIR/usr/lib/nwjs"

echo "== NW.js runtime"
cp -a "$NW_DIR/." "$APPDIR/usr/lib/nwjs/"
# scripts/elve-nw takes the place of `nw`: whatever way AppRun starts NW.js, it first picks the display
# platform (x11 / native Wayland) and starts the Wayland input-region relay for the taskbar.
mv "$APPDIR/usr/lib/nwjs/nw" "$APPDIR/usr/lib/nwjs/nw.real"
install -m 755 "$ROOT/scripts/elve-nw" "$APPDIR/usr/lib/nwjs/nw"

echo "== shell"
cp -a "$ROOT/ElveShell" "$APPDIR/usr/lib/elve/ElveShell"
mkdir -p "$APPDIR/usr/lib/elve/scripts"
cp -a "$ROOT/scripts/elve-session" "$ROOT/scripts/install-session.sh" "$ROOT/scripts/elve-nw" \
      "$ROOT/scripts/elve-labwc-config" "$ROOT/scripts/elve-kwin-rules" "$ROOT/scripts/elve-gnome-session" "$APPDIR/usr/lib/elve/scripts/"
mkdir -p "$APPDIR/usr/lib/elve/gnome-extension"
cp -a "$ROOT/gnome-extension/." "$APPDIR/usr/lib/elve/gnome-extension/"
# Build leftovers the running shell does not need.
rm -rf "$APPDIR/usr/lib/elve/ElveShell/Taskbar/native/build" \
       "$APPDIR/usr/lib/elve/ElveShell/Taskbar/native/nw-input-region/node_modules" \
       "$APPDIR/usr/lib/elve/ElveShell/Taskbar/native/nw-input-region/build/node_modules" \
       "$APPDIR/usr/lib/elve/ElveShell/Taskbar/native/nw-input-region/src"
find "$APPDIR/usr/lib/elve/ElveShell/Taskbar/native/nw-input-region/build" -mindepth 1 -maxdepth 1 ! -name Release -exec rm -rf {} +
rm -rf "$APPDIR/usr/lib/elve/ElveShell/Taskbar/native/nw-input-region/build/Release/node_modules"
chmod +x "$APPDIR/usr/lib/elve/scripts/"* "$APPDIR/usr/lib/elve/ElveShell/Taskbar/bin/elve-ctl"

echo "== node modules (dbus-next, sortablejs)"
cat > "$APPDIR/usr/lib/elve/package.json" <<'JSON'
{ "name": "elve-shell-runtime", "version": "1.0.0", "private": true,
  "dependencies": { "dbus-next": "^0.10.2", "sortablejs": "^1.15.2" } }
JSON
(cd "$APPDIR/usr/lib/elve" && npm install --omit=dev --omit=optional --ignore-scripts --no-audit --no-fund --loglevel=error)
# `bindings` is what the input-region addon's index.js would use; top.html loads the .node directly.

echo "== launcher, desktop entry, icon"
install -m 755 "$ROOT/packaging/AppRun" "$APPDIR/AppRun"
install -m 644 "$ROOT/packaging/elve-shell.desktop" "$APPDIR/elve-shell.desktop"
if [ -f "$ROOT/elvelogo.png" ]; then
  cp "$ROOT/elvelogo.png" "$APPDIR/elve-shell.png"
  cp "$ROOT/elvelogo.png" "$APPDIR/.DirIcon"
fi

TOOL="${APPIMAGETOOL:-$(command -v appimagetool 2>/dev/null || true)}"
if [ -z "$TOOL" ]; then
  mkdir -p "$OUT/tools"
  TOOL="$OUT/tools/appimagetool-$ARCH.AppImage"
  if [ ! -x "$TOOL" ]; then
    echo "== downloading appimagetool"
    URL="https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-$ARCH.AppImage"
    if command -v curl >/dev/null 2>&1; then curl -fL "$URL" -o "$TOOL"; else wget -O "$TOOL" "$URL"; fi
    chmod +x "$TOOL"
  fi
fi

echo "== squashing"
FILE="$OUT/Elve-Shell-$ARCH.AppImage"
# --appimage-extract-and-run: works on machines without FUSE (containers, CI).
ARCH="$ARCH" "$TOOL" --appimage-extract-and-run "$APPDIR" "$FILE"
chmod +x "$FILE"
echo "done: $FILE ($(du -h "$FILE" | cut -f1))"
echo "try it:  $FILE        login session:  $FILE --install-session [--compositor kwin]"
