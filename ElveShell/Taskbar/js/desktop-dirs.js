// Where .desktop files live (Linux): system, user, XDG_DATA_DIRS, Snap and Flatpak exports,
// plus a watcher so the app list refreshes when something is installed or removed.
(function () {
    if (process.platform === 'win32') return;
    const fs = require('fs');
    const path = require('path');
    const home = process.env.HOME || '';

    function dataDirs() {
        const dirs = [
            '/usr/share', '/usr/local/share',
            process.env.XDG_DATA_HOME || path.join(home, '.local/share'),
            '/var/lib/snapd/desktop',                       // Snap
            '/var/lib/flatpak/exports/share',               // Flatpak (system)
            path.join(home, '.local/share/flatpak/exports/share')   // Flatpak (user)
        ];
        // XDG_DATA_DIRS is not read: it lists the same directories again with other spellings
        // ("/usr/local/share/", "/usr/share/gnome") and made every app show up twice.
        return Array.from(new Set(dirs.map(d => path.resolve(d))));
    }
    window.elveDataDirs = dataDirs;
    window.elveDesktopDirs = () => dataDirs().map(d => path.join(d, 'applications')).filter(d => { try { return fs.statSync(d).isDirectory(); } catch (_) { return false; } });

    // callback is debounced; fs.watch can miss (network/overlay file systems), so also poll mtimes.
    window.elveWatchDesktopDirs = function (callback) {
        let timer = null, last = '';
        const fire = () => { clearTimeout(timer); timer = setTimeout(() => { snapshot(); callback(); }, 1500); };
        const snapshot = () => {
            last = window.elveDesktopDirs().map(d => { try { return d + ':' + fs.statSync(d).mtimeMs; } catch (_) { return d; } }).join('|');
        };
        const watched = new Set();
        const attach = () => window.elveDesktopDirs().forEach(d => {
            if (watched.has(d)) return;
            try { fs.watch(d, { persistent: false }, fire); watched.add(d); } catch (_) {}
        });
        snapshot(); attach();
        setInterval(() => {
            const before = last; attach(); snapshot();
            if (before !== last) fire();
        }, 20000);
    };
})();
