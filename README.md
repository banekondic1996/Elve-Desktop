# <img src="elvelogo.png" height="48px" width="auto"> Elve desktop
**Elve - Linux Desktop Enviroment** (Qt edition, web app edition is in main branch)</br>
Works with Kwin (KDE), labwc, Gnome</br>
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

## Tested on Ubuntu 25.04 with Plasma 6.3

Install the package (from the folder that holds it):

    sudo apt install ./elve-shell_2.0.0_amd64.deb

Close the old NW.js shell, then start the new one from a Plasma Wayland session:

    elve-session

`elve-session --no-desktop` keeps Plasma's desktop and shows only the bar, menus and sidebar.

While Elve runs on KWin it takes over from Plasma, and gives everything back when it quits:

- `plasmashell` (Plasma's panel and desktop) is stopped, then started again.
- Meta+V opens the Elve clipboard instead of Plasma's.
- Notifications are shown by Elve. A running `mako` is closed.

With `--no-desktop`, `plasmashell` keeps running, so remove its panel yourself if you don't want two.

If Elve crashes or is force-killed, it cannot restore Plasma. Run `plasmashell &` or log out and
in. If Meta+V no longer opens Plasma's clipboard, set it again in System Settings, Shortcuts.

Blur behind the taskbar, sidebar and panels uses `ext-background-effect-v1` where the compositor
offers it, and KDE's blur protocol otherwise (Plasma 6.3). It needs KWin's Blur desktop effect, and
shows only where the panel is translucent (taskbar settings). Turn it off in the taskbar settings,
or with `echo '{"enabled":false}' > ~/.config/elve/blur.json`.

To start Elve at login:

    mkdir -p ~/.config/autostart
    printf '[Desktop Entry]\nType=Application\nName=Elve Shell\nExec=elve-session\n' > ~/.config/autostart/elve-shell.desktop

To undo it, delete that file and run `sudo apt remove elve-shell`.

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
