// win/platform.js — loaded first on every page. On Windows it exposes window.ELVE_WIN, the
// Windows edition of everything that is Linux-only elsewhere (app list, launching, window list,
// volume, power). Nothing under win/ is required on other platforms.
(function () {
    if (process.platform !== 'win32') { window.ELVE_WIN = null; return; }
    const path = require('path');
    const base = path.join(__dirname_(), 'win');
    function __dirname_() {
        try { return nw.App.startPath; } catch (_) { return process.cwd(); }
    }
    const apps = require(path.join(base, 'apps.js'));
    const system = require(path.join(base, 'system.js'));
    window.ELVE_WIN = {
        platform: 'win32',
        base,
        apps,                       // scan(), launch(info, files), openPath(p), icons
        system,                     // volume, power, keyboard layout
        createBackend: () => new (require(path.join(base, 'windows-backend.js')))(),
        launchCommand: system.launchCommand,
        env: () => Object.assign({}, process.env)
    };
    Object.assign(window.ELVE_WIN, require(path.join(base, 'exec-shim.js'))(system));   // .exec / .spawn
    // Shell code uses window.cleanEnv() for every launched process.
    window.cleanEnv = () => Object.assign({}, process.env);
})();
