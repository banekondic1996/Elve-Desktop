// paths.js — where the shell lives on disk and how to get its native helpers.
// Page scripts run from a chrome-extension:// URL, so the app directory has to
// be found explicitly. Everything else asks window.ELVE for paths.
(function () {
    const { spawn } = require('child_process');
    const fs = require('fs');
    const path = require('path');

    
    // If XDG_RUNTIME_DIR belongs to another user (e.g. NW.js was started from a session of uid 1002
    // while running as uid 1000), pactl, D-Bus and Wayland all fail with "not owned by us". Point the
    // variables at this user's own runtime directory.
    function fixRuntimeEnv(env, log) {
      try {
        const uid = typeof process.getuid === 'function' ? process.getuid() : null;
        if (uid === null) return;
        const owned = (dir) => { try { return !!dir && fs.statSync(dir).uid === uid; } catch (_) { return false; } };
        const current = env.XDG_RUNTIME_DIR;
        if (owned(current)) return;
        const own = `/run/user/${uid}`;
        if (!owned(own)) { if (log) log(`XDG_RUNTIME_DIR=${current || '(unset)'} is not owned by uid ${uid} and ${own} does not exist`); return; }
        if (log) log(`XDG_RUNTIME_DIR=${current || '(unset)'} is not owned by uid ${uid}; using ${own}`);
        env.XDG_RUNTIME_DIR = own;
        const bus = env.DBUS_SESSION_BUS_ADDRESS;
        if (!bus || (current && bus.includes(current))) env.DBUS_SESSION_BUS_ADDRESS = `unix:path=${own}/bus`;
        if (env.PULSE_SERVER && current && env.PULSE_SERVER.includes(current)) delete env.PULSE_SERVER;
        if (env.PULSE_RUNTIME_PATH && current && env.PULSE_RUNTIME_PATH.includes(current)) delete env.PULSE_RUNTIME_PATH;
      } catch (_) {}
    }
    
    fixRuntimeEnv(process.env, msg => console.warn('[Env] ' + msg));

    const candidates = [];
    try { candidates.push(nw.App.startPath); } catch (_) {}
    try { candidates.push(__dirname); } catch (_) {}
    try {
        const cwd = process.cwd();
        candidates.push(cwd, path.join(cwd, 'ElveShell', 'Taskbar'), path.join(cwd, 'Taskbar'));
    } catch (_) {}
    const dir = candidates.find(c => c && fs.existsSync(path.join(c, 'native', 'build.sh'))) || candidates.find(Boolean) || '.';

    const builds = new Map();   // target -> pending callbacks

    // Inside an AppImage the app directory is a read-only mount whose path changes on every run.
    // Helper binaries are copied to a stable per-user directory instead: the KDE fake-input
    // authorization file and anything else that remembers a path needs one that survives restarts.
    const packaged = !!process.env.ELVE_APPDIR;
    let binDir = path.join(dir, 'native', 'bin');
    if (packaged) {
        try {
            const stable = path.join(process.env.XDG_DATA_HOME || path.join(process.env.HOME || process.env.USERPROFILE || '', '.local', 'share'), 'elve', 'bin');
            fs.mkdirSync(stable, { recursive: true });
            for (const name of fs.readdirSync(binDir)) {
                const from = path.join(binDir, name), to = path.join(stable, name);
                let same = false;
                try { same = fs.statSync(to).size === fs.statSync(from).size && fs.statSync(to).mtimeMs >= fs.statSync(from).mtimeMs; } catch (_) {}
                if (!same) { fs.copyFileSync(from, to); fs.chmodSync(to, 0o755); }
            }
            binDir = stable;
        } catch (error) { console.warn('[native] could not stage helpers out of the AppImage:', error.message); }
    }

    // Calls back with the absolute path of a native helper, building it first if it
    // is missing. callback(error, binaryPath)
    function ensureNative(name, callback) {
        if (process.platform === 'win32') return callback(new Error('native helpers are Linux-only'), '');
        const binary = path.join(binDir, name);
        // Prebuilt binaries ship in native/bin; only build when one is missing, so a machine
        // without gcc / wayland headers still works.
        if (fs.existsSync(binary)) return callback(null, binary);
        if (packaged) return callback(new Error(`${name} is missing from the AppImage`), binary);

        if (builds.has(name)) return builds.get(name).push(callback);
        builds.set(name, [callback]);
        let stderr = '';
        const build = spawn('sh', [path.join(dir, 'native', 'build.sh'), name], { cwd: dir, stdio: ['ignore', 'ignore', 'pipe'] });
        build.stderr.on('data', data => { stderr += data; });
        const finish = (error) => {
            const waiting = builds.get(name) || [];
            builds.delete(name);
            if (error && !fs.existsSync(binary)) console.warn(`[native] could not build ${name}: ${error.message}\n${stderr.trim()}`);
            waiting.forEach(cb => cb(fs.existsSync(binary) ? null : error, binary));
        };
        build.on('error', finish);
        build.on('exit', code => finish(code === 0 ? null : new Error(`build exited with ${code}`)));
    }

    // Environment for Wayland helpers. WAYLAND_DISPLAY / XDG_RUNTIME_DIR can be missing or point
    // at the wrong socket when NW.js was started from a terminal, a service or another session.
    // Look for the real compositor sockets and pick one (`attempt` rotates through them).
    function waylandEnv(attempt = 0) {
        const env = Object.assign({}, process.env);
        const uid = typeof process.getuid === 'function' ? process.getuid() : 1000;
        const dirs = [env.XDG_RUNTIME_DIR, `/run/user/${uid}`].filter((d, i, all) => d && all.indexOf(d) === i);
        for (const runtimeDir of dirs) {
            let names = [];
            try { names = fs.readdirSync(runtimeDir).filter(n => /^wayland-\d+$/.test(n)); } catch (_) {}
            // NW.js itself may be connected through the click-through relay; helpers and apps use the real socket.
            const requested = env.ELVE_REAL_WAYLAND_DISPLAY || (/^elve-wl-/.test(env.WAYLAND_DISPLAY || '') ? '' : env.WAYLAND_DISPLAY);
            const sockets = [];
            if (requested && fs.existsSync(path.isAbsolute(requested) ? requested : path.join(runtimeDir, requested))) sockets.push(requested);
            names.sort().forEach(n => { if (!sockets.includes(n)) sockets.push(n); });
            if (sockets.length) {
                env.XDG_RUNTIME_DIR = runtimeDir;
                env.WAYLAND_DISPLAY = sockets[attempt % sockets.length];
                env.__ELVE_WAYLAND_CANDIDATES = sockets.join(',');
                return env;
            }
        }
        env.__ELVE_WAYLAND_CANDIDATES = '';
        return env;
    }

    window.ELVE = { dir, ensureNative, waylandEnv, nativeBin: name => path.join(binDir, name) };
})();
