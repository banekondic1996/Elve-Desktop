// shortcuts.js
// One dispatcher for every shortcut. Sources (all feed Shortcuts.trigger):
//   1. compositor shortcuts reported by the backend (KWin script)  -> 'shell-global-shortcut'
//   2. org.elve.Shell.Trigger over D-Bus (labwc keybinds via elve-ctl) -> Shortcuts.trigger
//   3. native X11 helper (global-hotkey-listener)
//   4. DOM keydown while the shell window itself has focus
// The same combo may arrive through several of them; trigger() ignores repeats
// of one id within DEBOUNCE_MS, so a handler runs once per key press.

(function () {
    const { spawn } = require('child_process');
    const fs = require('fs');
    const path = require('path');
    const table = require('./js/shortcuts-table');

    const DEBOUNCE_MS = 250;
    const handlers = new Map();
    const lastFired = new Map();
    const Shortcuts = {
        on(id, handler) { handlers.set(id, handler); },
        trigger(id, source = 'api') {
            const handler = handlers.get(id);
            if (id !== 'launcher') window.__elveLastChordAt = Date.now();   // Win+<key> is not a Win tap
            if (!handler) return false;
            const now = Date.now();
            if (now - (lastFired.get(id) || 0) < DEBOUNCE_MS) return true;
            lastFired.set(id, now);
            console.log(`[Shortcuts] ${id} via ${source}`);
            try { handler(); } catch (error) { console.error(`[Shortcuts] ${id} (${source}):`, error); }
            return true;
        }
    };
    window.Shortcuts = Shortcuts;

    window.addEventListener('shell-global-shortcut', event => Shortcuts.trigger(event.detail, 'compositor'));

    // ── Native X11 / XWayland listener ───────────────────────────────────────
    function startNativeListener() {
        if (process.platform !== 'linux') return;
        const args = [];
        for (const shortcut of table.SHORTCUTS)
            shortcut.combos.forEach(combo => args.push(`${shortcut.id}=${table.x11Spec(combo)}`));

        window.ELVE.ensureNative('global-hotkey-listener', (error, binary) => {
            if (error) return;
            // A previous shell instance may still hold the grabs.
            const launch = () => {
                const child = spawn(binary, args, { stdio: ['ignore', 'pipe', 'pipe'] });
                let pending = '';
                child.stdout.on('data', data => {
                    pending += data;
                    const lines = pending.split('\n');
                    pending = lines.pop();
                    lines.filter(Boolean).forEach(id => Shortcuts.trigger(id.trim(), 'x11'));
                });
                child.stderr.on('data', data => console.warn('[hotkey listener]', String(data).trim()));
                child.on('error', err => console.warn('[hotkey listener] unavailable:', err.message));
                window.addEventListener('beforeunload', () => child.kill());
            };
            try { spawn('pkill', ['-f', binary], { stdio: 'ignore' }).once('exit', launch); } catch (_) { launch(); }
        });
    }

    // ── DOM fallback while the shell window has focus ────────────────────────
    window.addEventListener('keydown', event => {
        for (const shortcut of table.SHORTCUTS) {
            if (shortcut.combos.some(combo => table.matchesEvent(combo, event))) {
                if (Shortcuts.trigger(shortcut.id, 'dom')) event.preventDefault();
                return;
            }
        }
    });

    // ── Key injection (win+d, paste ...) ─────────────────────────────────────
    // Uses the send-keys helper; `fallback` runs if it is missing or fails.
    // On KDE the fake-input protocol is only honoured for programs whose .desktop file lists
    // org_kde_kwin_fake_input; without it KWin silently drops the keys while send-keys still
    // exits 0. Keep such a file next to the user's applications.
    function ensureKdeFakeInputAuthorization(binary) {
        try {
            const dir = path.join(process.env.HOME || '', '.local', 'share', 'applications');
            const file = path.join(dir, 'elve-send-keys.desktop');
            const content = `[Desktop Entry]\nType=Application\nName=Elve send-keys\nExec=${binary}\nTryExec=${binary}\nNoDisplay=true\nX-KDE-Wayland-Interfaces=org_kde_kwin_fake_input\n`;
            let current = '';
            try { current = fs.readFileSync(file, 'utf8'); } catch (_) {}
            if (current !== content) { fs.mkdirSync(dir, { recursive: true }); fs.writeFileSync(file, content); }
        } catch (error) { console.warn('[send-keys] could not write KDE authorization file:', error.message); }
    }

    // KDE has a D-Bus call for some chords, which is more reliable than injecting keys.
    const KDE_SHORTCUT_FOR_CHORD = { 'meta+d': 'Show Desktop' };

    window.sendKeys = function (chord, fallback) {
        const fail = () => { if (typeof fallback === 'function') fallback(); };
        const inject = () => {
            window.ELVE.ensureNative('send-keys', (error, binary) => {
                if (error) { console.warn('[send-keys] unavailable:', error.message || error); return fail(); }
                if (window.labwcClient && window.labwcClient.name === 'kwin') ensureKdeFakeInputAuthorization(binary);
                let stderr = '';
                const child = spawn(binary, [chord], { stdio: ['ignore', 'ignore', 'pipe'], env: window.cleanEnv() });
                child.stderr.on('data', d => { stderr += d; });
                child.on('error', fail);
                child.on('exit', code => {
                    if (code !== 0) { console.warn(`[send-keys] ${chord} failed (exit ${code}) ${stderr.trim()}`); fail(); }
                });
            });
        };
        const kdeShortcut = KDE_SHORTCUT_FOR_CHORD[chord];
        if (kdeShortcut && window.labwcClient && window.labwcClient.name === 'kwin') {
            const gdbus = spawn('gdbus', ['call', '--session', '--dest', 'org.kde.kglobalaccel', '--object-path', '/component/kwin',
                '--method', 'org.kde.kglobalaccel.Component.invokeShortcut', kdeShortcut], { stdio: 'ignore', env: window.cleanEnv() });
            gdbus.on('error', inject);
            gdbus.on('exit', code => { if (code !== 0) inject(); });
            return;
        }
        inject();
    };

    // Environment for every program the shell launches. NW.js and anything it
    // was started from (an Electron/VS Code terminal in particular) leave
    // variables behind that stop other Electron apps from starting:
    // ELECTRON_RUN_AS_NODE makes codium behave as plain node and exit silently.
    window.cleanEnv = function () {
        const env = window.ELVE && window.ELVE.waylandEnv ? window.ELVE.waylandEnv() : Object.assign({}, process.env);
        delete env.__ELVE_WAYLAND_CANDIDATES;
        // gtk-launch and friends only see apps from XDG_DATA_DIRS: add Snap and Flatpak exports.
        if (process.platform !== 'win32') {
            const have = String(env.XDG_DATA_DIRS || '/usr/local/share:/usr/share').split(':');
            ['/var/lib/snapd/desktop', '/var/lib/flatpak/exports/share'].forEach(d => { if (!have.includes(d)) have.push(d); });
            env.XDG_DATA_DIRS = have.join(':');
        }
        for (const name of Object.keys(env)) {
            if (/^(ELECTRON_|NW_|CHROME_|VSCODE_|GIO_LAUNCHED_DESKTOP_FILE|BAMF_DESKTOP_FILE_HINT)/.test(name)) delete env[name];
        }
        return env;
    };

    startNativeListener();
})();
