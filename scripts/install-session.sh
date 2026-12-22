#!/bin/sh
# Adds (or updates) the "Elve Shell" entry on the login screen.
#
#   sh scripts/install-session.sh [--compositor labwc|kwin|mutter] [--dir /usr/share/wayland-sessions]
#
# If a session called "Elve Shell" already exists in that directory (whatever its file name),
# only its Exec= and TryExec= lines are rewritten, so moving this folder and running the
# script again just updates the path. Needs root for the .desktop file (sudo is used if needed).
set -e
NAME="Elve Shell"
FILE_NAME="elve-shell.desktop"
DIR="/usr/share/wayland-sessions"
COMPOSITOR="labwc"
while [ $# -gt 0 ]; do
  case "$1" in
    --compositor) COMPOSITOR="$2"; shift 2 ;;
    --dir)        DIR="$2"; shift 2 ;;
    *) echo "unknown option: $1" >&2; exit 1 ;;
  esac
done
case "$COMPOSITOR" in labwc|kwin|mutter) ;; *) echo "--compositor must be labwc, kwin or mutter" >&2; exit 1 ;; esac

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SESSION="$ROOT/scripts/elve-session"
# Run from an AppImage: the session has to point at the AppImage file itself (its mount path changes).
if [ -n "$APPIMAGE" ]; then SESSION_EXEC="$APPIMAGE --session"; SESSION_TRY="$APPIMAGE"; else SESSION_EXEC="$SESSION"; SESSION_TRY="$SESSION"; fi
chmod +x "$SESSION" "$ROOT/ElveShell/Taskbar/bin/elve-ctl" 2>/dev/null || true

# Per-user settings read by elve-session.
CONF="${XDG_CONFIG_HOME:-$HOME/.config}/elve"
mkdir -p "$CONF"
{
  echo "ELVE_COMPOSITOR=$COMPOSITOR"
  [ -n "$APPIMAGE" ] && echo "ELVE_APPIMAGE=$APPIMAGE"
  command -v node >/dev/null 2>&1 && echo "ELVE_NODE=$(command -v node)"
  [ -n "$NW_BIN" ] && echo "NW_BIN=$NW_BIN"
} > "$CONF/session.env"

# Same session name already there? Reuse that file.
TARGET="$DIR/$FILE_NAME"
for f in "$DIR"/*.desktop; do
  [ -f "$f" ] || continue
  if grep -qx "Name=$NAME" "$f"; then TARGET="$f"; break; fi
done

SUDO=""
[ "$(id -u)" -ne 0 ] && SUDO="sudo"
TMP=$(mktemp)
if [ -f "$TARGET" ]; then
  sed -e "s|^Exec=.*|Exec=$SESSION_EXEC|" -e "s|^TryExec=.*|TryExec=$SESSION_TRY|" "$TARGET" > "$TMP"
  ACTION="Updated"
else
  cat > "$TMP" <<DESKTOP
[Desktop Entry]
Name=$NAME
Comment=NW.js taskbar and desktop shell on $COMPOSITOR
Exec=$SESSION_EXEC
TryExec=$SESSION_TRY
Type=Application
DesktopNames=ElveShell
DESKTOP
  ACTION="Created"
fi
$SUDO mkdir -p "$DIR"
$SUDO install -m 644 "$TMP" "$TARGET"
rm -f "$TMP"
echo "$ACTION $TARGET -> $SESSION_EXEC (compositor: $COMPOSITOR)"
echo "Settings: $CONF/session.env   Log: ~/.cache/elve/session.log"
