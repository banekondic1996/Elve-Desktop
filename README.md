# Elve Shell, Qt/C++ port

A native replacement for the NW.js shell. One binary, `elve-shell`.

## Status of this build

| Part | State |
|---|---|
| Taskbar: window list, pinned apps, grouping, tray, clipboard, notifications, settings | ported |
| Window thumbnails on hover | ported, see below |
| AppImages missing from the taskbar | fixed |
| App menu, search | ported |
| Control center, calendar, volume popup, keyboard layout | ported |
| Edgy sidebar (offline tabs, no web views) | ported |
| Desktop (wallpaper, icons, file operations, widgets) | ported |

Not ported: custom HTML widgets (they need a web view), IP-based weather location, EXIF fields,
the multi-screen settings dialog (extra screens show the wallpaper), the desktop find bar,
the KDE blur effect and the plain X11 window backend.

Window thumbnails come from KWin. They need the installed package, because KWin grants the
permission to `/usr/bin/elve-shell` only. Without it the preview shows the app icon.

## Ubuntu 25.04 with Plasma 6.3

Install the package (from the folder that holds it):

    sudo apt install ./elve-shell_2.0.0_amd64.deb

Close the old NW.js shell, then start the new one from a Plasma Wayland session:

    elve-session

`elve-session --no-desktop` keeps Plasma's desktop and shows only the bar, menus and sidebar.

While Elve runs on KWin it takes over from Plasma, and gives everything back when it quits:

- `plasmashell` (Plasma's panel and desktop) is stopped, then started again.
- The Win (Meta) key opens the Elve app menu, and Meta+V opens the Elve clipboard.
- Notifications are shown by Elve. A running `mako` is closed.

With `--no-desktop`, `plasmashell` keeps running, so remove its panel yourself if you don't want two.

If Elve crashes or is force-killed, it cannot restore Plasma. Run `plasmashell &` or log out and
in. The borrowed keys are recorded in `~/.config/elve/borrowed_keys.json`, so starting Elve again and
quitting it normally gives Meta and Meta+V back to Plasma.

Blur behind the taskbar, sidebar and panels uses `ext-background-effect-v1` where the compositor
offers it, and KDE's blur protocol otherwise (Plasma 6.3). It needs KWin's Blur desktop effect, and
shows only where the panel is translucent (taskbar settings). Turn it off in the taskbar settings,
or with `echo '{"enabled":false}' > ~/.config/elve/blur.json`.

To start Elve at login:

    mkdir -p ~/.config/autostart
    printf '[Desktop Entry]\nType=Application\nName=Elve Shell\nExec=elve-session\n' > ~/.config/autostart/elve-shell.desktop

To undo it, delete that file and run `sudo apt remove elve-shell`.

Ubuntu 25.04 is past its support period. If `apt` cannot download the dependencies, its
package sources need to point at old-releases.ubuntu.com.

## Build from source

Needs Qt 6.6+ and LayerShellQt 6.

    # Ubuntu 25.04 and newer
    sudo apt install g++ cmake ninja-build dpkg-dev qt6-base-dev qt6-base-private-dev liblayershellqtinterface-dev libwayland-dev libwayland-bin wl-clipboard
    # Fedora (untested)
    sudo dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel layer-shell-qt-devel wayland-devel wl-clipboard
    # Arch (untested)
    sudo pacman -S base-devel cmake ninja qt6-base layer-shell-qt wayland wl-clipboard

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    ninja -C build
    cd build && cpack -G DEB

## GNOME

GNOME has no layer-shell, so the shell draws its own windows through XWayland and gets the
window list from the bundled extension. Install it, then log out and in:

    mkdir -p ~/.local/share/gnome-shell/extensions
    cp -r gnome-extension/elve-shell@elve ~/.local/share/gnome-shell/extensions/
    gnome-extensions enable elve-shell@elve

The GNOME path has not been tested on a real GNOME session.

## Taskbar and widget options

- **Alt+Tab** shows the Elve switcher (blurred where the compositor supports it; hover a card for its close button). Plasma: taken over while Elve
  runs, with live pictures of windows. GNOME: drawn by the extension, so **log out and back in** after updating.
  labwc and others: bind Alt+Tab to `elve-shell ctl window-next` in the compositor's config (app icons, no pictures).
- **Virtual desktops** (Plasma and GNOME): tap Super+Tab for the next desktop. Hold Super to see them all, add one
  (`+` card or the `+` key) or close one (its ×). The taskbar and Alt+Tab list the current desktop's windows.
  On GNOME, adding a desktop switches off automatic workspaces while Elve runs. After updating, log out and back in.
- **Don't fade taskbar icons** keeps pinned, not running apps at full strength. **Active window icon** picks how the
  window in front is marked: accent background, a glowing ring, or accent-coloured dots.
- Taskbar settings: **Button size** scales the bar's buttons; **New style** gives a full-width bar with
  flat buttons, launcher and apps in the centre, status on the right and a two-line clock.
- Right-click a widget: **Auto fade until hovered** shows it at 40% opacity until the pointer is on it.
- Super+F opens search; Ctrl+F on the desktop filters the desktop icons.
- GNOME: after installing or updating, log out and in so the extension reloads and registers
  Super+V and Super+F. Switching layouts with Super+Space needs two or more input sources.
