# <img src="elvelogo.png" height="48px" width="auto"> Elve desktop
**Elve - Desktop enviroment** for Linux, can also work on Windows, but it isn't priority to fix bugs there</br>
Works with Kwin (KDE), labwc (buggy), Gnome (buggy), Microsoft Windows (buggy)</br>
Does not work well in virtual machines </br>
It's not finished and needs a lot of work, but I use it daily now </br>

**Why I'm i making this?** </br>
Well project started the day i switched to Windows 11 and it was missing small taskbar option, </br>
then i used StartItAllBack, but Microhard decided to ban that app and many other things related to updates, </br>
i switched to Linux and started converting it to work on Linux, which i though would be easy, but it's not, </br>
Firstly Win32 api is much easier to use, then fighting Wayland and writing own compositor for linux. <br>
Now on Linux i use KDE, it's not bad, but i believe i can make it better. <br>
And based on what i already have it does look better.
</br>

**Important!** You have to download nw.js SDK and put it into "/node_modules/nw/nwjs" create 'nwjs' folder there, otherwise app will crash trying to open dev tools </br></br>
**Screenshots** are of NW.JS web app edition which is in main branch, this branch is Qt edition that uses less ram but is still being developed.

  **Desktop + volume OSD:**
  <img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/1c966dd8-4e30-444e-93dc-1b0bb9889d51" />
  **Control center:**
  <img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/6e9a7e34-7572-4967-8d5b-a0ff1ca52ba6" />
  **App menu:**
  <img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/922d5a4e-dd4a-4099-b157-aa9872ff9463" />
  **Offline mode sidebar:**
  <img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/60073c96-d36f-4a0b-ab29-f19d5e8350ce" />
  **Online mode sidebar:**
  <img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/49b16798-a0fb-4539-b977-6afbf120b1e5" />
  **Widgets:**
  <img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/0fa24c96-2239-403c-b888-b12b2abfd429" />
  **Notifications + clipboard history:**
  <img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/a5f8ba66-0324-441f-9c3e-ceb33c0ba8e3" />
  **Desktop page 2 + widgets moving (red tray icons are KDE overspawning screen portal bug that i had on my PC when running OBS):**
  <img width="1920" height="1080" alt="elve-desktop" src="https://github.com/user-attachments/assets/8ec3bc68-266e-426e-b6dc-37d2dcfc67b1" />



**Project to-do and problems:** <a href="https://github.com/banekondic1996/Elve-Desktop/blob/main/TOFIX.md">link</a>

---

## Shell notes (after the cleanup)

**Run:** `npm install`, then make sure the NW.js binary exists at `node_modules/nw/nwjs/nw` (`npm rebuild nw --nwjs_build_type=sdk` downloads it, or copy the `nwjs` folder over, or set `NW_BIN=/path/to/nw`), then `npm start`. Output of each app is written to `~/.cache/elve/desktop.log` and `taskbar.log`;
if an app dies at startup the tail of its log is printed.

### Layout (`ElveShell/Taskbar`)

| Folder | Contents |
|---|---|
| `top.html`, `styles.css`, `app-menu.html` | the taskbar page and the app menu |
| `js/` | page scripts: `integrated-shell.js` (windows, tray, notifications), `panels.js` (open/close of every popup), `shortcuts*.js`, `shell-additions.js` (clipboard, volume OSD, show desktop), `search-overlay.js`, `layer-shell.js`, `paths.js` |
| `compositor/` | backends for labwc, KWin, wlroots and X11 (`compositor-backend.js` picks one) |
| `native/` | C helpers: `src/`, `protocols/` (Wayland protocol XML), `build.sh`, `bin/` (prebuilt x86-64 binaries; `build.sh` rebuilds them, and builds any that is missing), `nw-input-region/` |
| `bin/elve-ctl` | triggers a shell action from a compositor keybind |
| `controlCenter/`, `calendar/`, `edgy/`, `icons/` | panels and assets |

### Native helpers
Built automatically the first time they are needed, or all at once with `npm run build-native`. Needs `gcc`, `pkg-config`,
`wayland-scanner` and dev headers for `x11 xi xtst wayland-client xkbcommon`.
`send-keys` is the only one that needs the two extra protocol files (`kde-fake-input.xml`, `virtual-keyboard-unstable-v1.xml`):
they describe how to inject key presses on KWin and on wlroots compositors (labwc). They are only used for the show-desktop
button and clipboard paste; the generated code is not shipped, `build.sh` creates it in `native/build/`.

### Keyboard shortcuts
All combos live in one file: `ElveShell/Taskbar/js/shortcuts-table.js`. Every backend reads it:

| Backend | How it receives the keys |
|---|---|
| KWin | `compositor/kwin-taskbar.js` registers each combo with `registerShortcut` and calls back over D-Bus |
| X11 / XWayland | `global-hotkey-listener` (XGrabKey + XI2) is started with the combos as arguments |
| labwc | add keybinds to `~/.config/labwc/rc.xml` that run `bin/elve-ctl <id>` (see below) |
| Focused shell window | plain DOM `keydown` |

Ids: `launcher` (Super tap), `layout` (keyboard-layout list, see below), `clipboard` (**Win+V**), `volume-up/down`, `mute`, `window-next/prev` (Alt+Tab),
and `show-desktop` (no default combo; used by the taskbar button and `elve-ctl`).

labwc `rc.xml` example:

```xml
<keybind key="W-v"><action name="Execute"><command>/path/to/ElveShell/Taskbar/bin/elve-ctl clipboard</command></action></keybind>
<keybind key="W-d"><action name="ToggleShowDesktop"/></keybind>
```

`elve-ctl` talks to the shell over the session bus (`org.elve.Shell.Trigger`).

### Keyboard layout button, menu and Win+Space
Left of the clock there is a button with the two letters of the current layout; clicking it lists your layouts
and picks one, right-clicking switches to the next. The shell finds the layouts through KDE (`org.kde.keyboard`),
then IBus (`ibus engine`), otherwise through `setxkbmap` (display only).

The shell does not grab Win+Space. Bind it in your compositor to one of:
- `elve-ctl layout`: switches to the next layout (KDE / IBus) and shows the list. Use this when nothing else
  switches the layout, for example on labwc with IBus.
- `elve-ctl layout-show`: only shows the list. Use this when the compositor already switches (labwc `NextLayout`,
  KDE's own shortcut; on KDE the list also appears by itself on every change).

```xml
<keybind key="W-space">
  <action name="Execute"><command>/path/to/ElveShell/Taskbar/bin/elve-ctl layout</command></action>
</keybind>
```

### Login-screen session
`sh scripts/install-session.sh [--compositor labwc|kwin]` adds an "Elve Shell" entry to
`/usr/share/wayland-sessions` (uses sudo for that one file). If an "Elve Shell" session already exists,
only its `Exec=`/`TryExec=` path is rewritten, so after moving this folder run the script again.
Settings (compositor, node path, `NW_BIN`) are stored in `~/.config/elve/session.env`; the session log is
`~/.cache/elve/session.log`. The session runs `labwc -S` (or `kwin_wayland --exit-with-session`) with
`start-nw.js --wait`, and ends when the taskbar exits.

### Brightness
The control-center slider drives the real backlight (brightnessctl, light, xbacklight or sysfs). Without a
controllable backlight (external monitor) it is shown disabled. There is no software dimming overlay.

### Show desktop
The taskbar button sends a Win+D key press with `send-keys` (KWin fake-input, then wlroots virtual keyboard, then XTest).
On KWin, fake-input may need to be allowed for the app: create `~/.local/share/applications/elve-shell.desktop` containing
`X-KDE-Wayland-Interfaces=org_kde_kwin_fake_input` (and point `Exec=` at the NW.js binary), otherwise the button falls back to
`qdbus ... invokeShortcut "Show Desktop"`. On labwc the key press only does something if Win+D is bound (see above).

### Taskbar geometry
The taskbar writes `~/.config/elve/taskbar-geometry.json`; the Desktop app reads it for icon offsets and the widget sidebar.

### Display platform: X11 or native Wayland
`scripts/start-nw.js` decides Chromium's `--ozone-platform` at launch (the manifests no longer hard-code it,
because a manifest flag overrides the command line):

    npm run start-nw                          # auto: Wayland session -> wayland, otherwise x11
    npm run start-nw -- --ozone-platform=x11  # force XWayland / X11  (also --x11, or ELVE_OZONE=x11)
    npm run start-nw -- --wayland             # force native Wayland  (also ELVE_OZONE=wayland)

In an AppImage the same arguments go to the launcher (`--shell --wayland`), if its `AppRun` forwards them to `scripts/start-nw.js`.

* **x11** (also XWayland): the `nw_input_region` addon sets the X11 input shape; Xwayland turns that into the input region.
* **wayland**: Chromium owns its `wl_surface` in the browser process and NW.js has no API for it, so a Node addon
  cannot call `wl_surface.set_input_region`. The Taskbar is therefore started through `native/bin/elve-wl-relay`
  (`WAYLAND_DISPLAY` points at it; helpers and launched apps keep the real socket through `ELVE_REAL_WAYLAND_DISPLAY`).
  The relay forwards everything and injects `wl_region` + `set_input_region` for the toplevel titled `top`;
  `js/input-region-backend.js` sends it the rectangles from the same DOM engine (`js/dom-input-region.js`) over
  `ELVE_WL_CTL`. If the relay binary is missing, `auto` falls back to XWayland. Build it with `npm run build-native`
  (needs only gcc). Log: `~/.cache/elve/wl-relay.log`. `ELVE_WL_DEBUG=1` is verbose, `ELVE_WL_TITLE` changes the matched
  window title (`*` = any).
* **Black taskbar background on native Wayland**: the relay removes any opaque region Chromium sets (wlroots
  compositors skip alpha blending for opaque regions). If it is still black, run once with `ELVE_WL_DEBUG=1` and look in the
  log for `shm buffer ... XRGB8888`; then try `ELVE_WL_FORCE_ARGB=1`. `native/test/` holds a Chromium-like client for testing the relay on headless weston.

### Launcher wrapper, AppImage and compositors

- `scripts/elve-nw` picks X11 or Wayland at launch (`--ozone-platform=auto|x11|wayland`, `--x11`, `--wayland`, or `ELVE_OZONE`) and, on Wayland, starts `elve-wl-relay` for the Taskbar so click-through works. `npm run start-nw` and the AppImage both go through it: `build-appimage.sh` installs it as `nw` (real binary renamed `nw.real`), so the AppImage's own AppRun gets the relay too. `ELVE_NW_REAL` overrides the real binary.
- **labwc:** `scripts/elve-labwc-config` generates `~/.config/elve/labwc` (a copy of your labwc config plus window rules matched on app_id `elve-desktop` (always-on-bottom) and `elve-taskbar` (always-on-top); `elve-nw` runs both apps through `elve-wl-relay --app-id`, which stamps the app_id before the window maps, because Chromium sets its title too late for title rules). Disable with `ELVE_LABWC_CONFIG=0`. The app list uses `native/bin/foreign-toplevel-listener` (fixed for current labwc), unless your custom labwc IPC socket exists.
- **Virtual machines:** `elve-session` sets `WLR_RENDERER=pixman` when a VM is detected (`ELVE_SOFTWARE_RENDER=auto|1|0`).
- **GNOME / Mutter:** `elve-session --compositor mutter` (or `install-session.sh --compositor mutter`) runs GNOME Shell with the `elve-shell@elve` extension (`scripts/install-gnome.sh`; needs one re-login) and `npm install` in `ElveShell/Taskbar` for `dbus-next`. While the taskbar is attached the GNOME panel/overview are hidden and restored when it exits. Window thumbnails are not available on Mutter. Disable GNOME's notification daemon conflict by quitting the Elve notification service if both show popups.

### Window type
The taskbar no longer marks itself `_NET_WM_WINDOW_TYPE_DOCK` by default (docks may not receive keyboard focus, which breaks
typing). To opt in: `localStorage.elveDockWindow = '1'` in the taskbar devtools, or start with `ELVE_DOCK_WINDOW=1`.


## Troubleshooting notes
- **"XDG_RUNTIME_DIR ... is not owned by us"**: the shell (and `scripts/start-nw.js`) now replace a runtime
  directory that belongs to another user with `/run/user/<your uid>`. That fixes pactl, D-Bus and the Wayland
  helpers. Start the shell from your own session, not through `su`/`sudo`.
- **Win+V on labwc**: bind it in `rc.xml` so the compositor consumes the key (otherwise the focused app also
  receives the `v`):
  `<keybind key="W-v"><action name="Execute"><command>/path/to/Taskbar/bin/elve-ctl clipboard</command></action></keybind>`
- **Pasting from the clipboard window on KDE**: key injection needs KWin's fake-input permission. The shell
  writes `~/.local/share/applications/elve-send-keys.desktop` (with `X-KDE-Wayland-Interfaces=org_kde_kwin_fake_input`)
  for that; log out and in once after the first start. Fallbacks tried: wtype, ydotool, xdotool.
- Every shortcut that fires is logged as `[Shortcuts] <id> via <source>`, which shows whether KWin, labwc,
  the X11 helper or the page handled it.

## AppImage

```sh
npm install                       # downloads the NW.js runtime into node_modules/nw/nwjs
npm run build-appimage            # -> dist/Elve-Shell-x86_64.AppImage
```

The build copies the NW.js runtime, `ElveShell/`, the prebuilt helpers in `native/bin` and the
input-region addon, installs `dbus-next` and `sortablejs`, and runs `appimagetool` (found in PATH,
`APPIMAGETOOL=…`, or downloaded into `dist/tools`). Use `NW_DIR=/path/to/nwjs` for a runtime from
somewhere else. It does not compile anything, so `native/bin/*` and
`native/nw-input-region/build/Release/nw_input_region.node` must already exist (`npm run build-native`).

```sh
./Elve-Shell-x86_64.AppImage                          # start Desktop + Taskbar in the running session
./Elve-Shell-x86_64.AppImage --install-session --compositor kwin   # login screen entry (labwc or kwin)
./Elve-Shell-x86_64.AppImage --ctl clipboard          # for compositor keybinds, e.g. labwc rc.xml
```

Notes: NW runs with `--no-sandbox` inside the image (no setuid sandbox is possible there). Helper
binaries are copied to `~/.local/share/elve/bin` on start, so the KDE fake-input `.desktop` file
points at a path that survives restarts. Keep the AppImage at a fixed location after
`--install-session`; the login entry points at that file. Logs: `~/.cache/elve/*.log`.

## Keyboard layout on KDE

The layout button talks to `org.kde.keyboard` over D-Bus (no `gdbus` needed). If that service is
not on the bus it reads the layout list from `~/.config/kxkbrc`, and the console shows
`[Layout] KDE keyboard service unavailable: …` with the reason.
