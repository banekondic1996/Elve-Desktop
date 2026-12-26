// kwin-backend.js
// KWin compositor backend for NW.js taskbar shell.

const EventEmitter = require('events');
const { exec, execSync, execFile } = require('child_process');
const path = require('path');
const fs   = require('fs');
const os   = require('os');

let dbus = null;
try { dbus = require('dbus-next'); } catch (_) {
    console.warn('[KWinBackend] dbus-next not installed — falling back to wmctrl polling');
}

const KWIN_SCRIPT_SOURCE  = path.resolve(__dirname, 'kwin-taskbar.js');
const KWIN_SCRIPT_PATH    = path.join(os.tmpdir(), 'elve-kwin-taskbar.js');
const { SHORTCUTS }       = require('../js/shortcuts-table');
const SCRIPT_NAME         = 'taskbarKWin';
const DBUS_SERVICE        = 'com.taskbar.KWin';
const DBUS_OBJ_PATH       = '/TaskBar';
const DBUS_INTERFACE      = DBUS_SERVICE;
const SNAPSHOT_TIMEOUT_MS = 5000;
const TMP_DIR             = os.tmpdir();

// ─── helpers: diagnostics log and the qdbus binary (qdbus6 / qdbus-qt6 on newer distributions) ───
const LOG_FILE = path.join(process.env.XDG_CACHE_HOME || path.join(os.homedir(), '.cache'), 'elve', 'kwin.log');
function elog(msg) {
    try {
        fs.mkdirSync(path.dirname(LOG_FILE), { recursive: true });
        fs.appendFileSync(LOG_FILE, `${new Date().toISOString()} ${msg}\n`);
    } catch (_) {}
}
let _qdbus = null;
function qdbusBin() {
    if (_qdbus) return _qdbus;
    for (const b of ['qdbus6', 'qdbus-qt6', 'qdbus', 'qdbus-qt5']) {
        try { execSync(`command -v ${b}`, { stdio: 'pipe', shell: '/bin/sh' }); _qdbus = b; break; } catch (_) {}
    }
    if (!_qdbus) _qdbus = 'qdbus';
    elog(`using ${_qdbus} for KWin scripting`);
    return _qdbus;
}
// KWin scripting call: qdbus when present, busctl otherwise.
function kwinScripting(method, ...args) {
    const q = qdbusBin();
    try {
        return execSync([q, 'org.kde.KWin', '/Scripting', `org.kde.kwin.Scripting.${method}`, ...args.map(a => JSON.stringify(a))].join(' '),
            { timeout: 5000, stdio: 'pipe' }).toString();
    } catch (e) {
        const sig = args.length ? 's'.repeat(args.length) : '';
        const cmd = `busctl --user call org.kde.KWin /Scripting org.kde.kwin.Scripting ${method} ${sig}${args.length ? ' ' + args.map(a => JSON.stringify(a)).join(' ') : ''}`;
        try { return execSync(cmd, { timeout: 5000, stdio: 'pipe' }).toString(); }
        catch (e2) { elog(`KWin scripting ${method} failed: ${e.message.split('\n')[0]} / ${e2.message.split('\n')[0]}`); throw e2; }
    }
}

// ─── plasmashell ──────────────────────────────────────────────────────────────

function stopPlasmaShell() {
    console.log('[KWinBackend] Stopping plasmashell...');
    try {
        execSync(
            'kquitapp6 plasmashell 2>/dev/null ' +
            '|| kquitapp5 plasmashell 2>/dev/null ' +
            '|| qdbus6 org.kde.plasmashell /PlasmaShell org.qtproject.Qt.QCoreApplication.quit 2>/dev/null ' +
            '|| qdbus  org.kde.plasmashell /PlasmaShell org.qtproject.Qt.QCoreApplication.quit 2>/dev/null ' +
            '|| true',
            { timeout: 5000, stdio: 'pipe' }
        );
        execSync('sleep 0.4', { timeout: 2000 });
        console.log('[KWinBackend] plasmashell stopped');
    } catch (e) {
        console.warn('[KWinBackend] stopPlasmaShell:', e.message);
    }
}

function startPlasmaShell() {
    exec('plasmashell >/dev/null 2>&1 &', () => {});
}

// ─── KWin script loader ───────────────────────────────────────────────────────

function unloadScript(name) {
    try { kwinScripting('unloadScript', name); } catch (_) {}
}

function loadAndRunScript(scriptPath, name) {
    if (!fs.existsSync(scriptPath))
        throw new Error('KWin script not found: ' + scriptPath);
    unloadScript(name);
    kwinScripting('loadScript', scriptPath, name);
    kwinScripting('start');
}

// ─── One-shot KWin scripts ────────────────────────────────────────────────────
// KWin 6 Wayland only lets scripts change window state, so every action is a
// tiny script that is loaded, run and unloaded again.

function runKWinSnippet(label, code) {
    const scriptName = `taskbar${label}_${Date.now()}`;
    const scriptPath = path.join(TMP_DIR, scriptName + '.js');
    try {
        fs.writeFileSync(scriptPath, code);
        loadAndRunScript(scriptPath, scriptName);
        unloadScript(scriptName);
    } catch (e) {
        console.warn(`[KWinBackend] ${label} script error:`, e.message);
    } finally {
        try { fs.unlinkSync(scriptPath); } catch (_) {}
    }
}

// Run `action` (JS source, `w` is the window) on the window with this internalId.
function withWindow(label, internalId, action) {
    runKWinSnippet(label, `(function(){var wins=workspace.windowList();for(var i=0;i<wins.length;i++){`
        + `var w=wins[i];if(String(w.internalId)===${JSON.stringify(String(internalId))}){${action}return;}}})();`);
}

const WINDOW_ACTIONS = {
    Activate: 'if(w.minimized){w.minimized=false;}workspace.activeWindow=w;workspace.raiseWindow(w);',
    Minimize: 'w.minimized=true;',
    Close:    'w.closeWindow();',
    Maximize: 'w.setMaximize(true,true);',
    Above:    'w.keepAbove=true;',
    Below:    'w.keepAbove=false;w.keepBelow=true;workspace.lowerWindow(w);',
};

// Give keyboard focus to the shell's own "top" window so text inputs work.
function focusShellWindow() {
    runKWinSnippet('FocusShell', '(function(){var wins=workspace.windowList();for(var i=0;i<wins.length;i++){'
        + 'var w=wins[i];if(/^top(\\s*[-\u2014:]|$)/i.test(String(w.caption||""))||w.resourceName==="top"){'
        + 'workspace.activeWindow=w;return;}}})();');
}

// After "Show Desktop" hides every window, bring the shell's own windows (taskbar and
// desktop) back without activating them, so the desktop stays in show-desktop mode.
function raiseShellWindows() {
    runKWinSnippet('RaiseShell', '(function(){var wins=workspace.windowList();for(var i=0;i<wins.length;i++){'
        + 'var w=wins[i];var cap=String(w.caption||"");var res=String(w.resourceName||"");'
        + 'var isTop=/^top(\\s*[-\u2014:]|$)/i.test(cap)||res==="top";'
        + 'var isDesk=/^(desktop|desk2?)(\\s*[-\u2014:]|$)/i.test(cap);'
        + 'if(isTop||isDesk){if(w.minimized){w.minimized=false;}if(isTop){w.keepAbove=true;}workspace.raiseWindow(w);}}})();');
}

// ─── Thumbnail capture ────────────────────────────────────────────────────────
// Window thumbnails must come from a compositor capture provider. KWin does
// not expose a stable per-window image API through its scripting interface, so
// do not fall back to full-screen screenshots here. Deployments can provide a
// helper backed by ext-image-copy-capture-v1 through ELVE_WINDOW_THUMBNAIL_HELPER.

function captureThumbnail(win) {
    return new Promise(resolve => {
        if (!win) { resolve(null); return; }
        const helper = process.env.ELVE_WINDOW_THUMBNAIL_HELPER;
        if (!helper) { resolve(null); return; }
        execFile(helper, [String(win.id), String(win.width || 0), String(win.height || 0)],
            (error, stdout) => resolve(!error && stdout.trim() ? stdout.trim() : null));
    });
}

// ─── Window normalization ─────────────────────────────────────────────────────

function normalizeWindow(raw) {
    if (!raw) return null;
    const id = String(raw.internalId || '');
    if (!id || id === 'undefined' || id === '{}') return null;
    const appId = raw.desktopFile || raw.resourceClass || raw.resourceName || raw.iconName || '';
    const win = {
        id        : id,
        title     : String(raw.caption || ''),
        app_id    : appId,
        appId     : appId,
        class     : String(raw.resourceClass || appId),
        iconName  : String(raw.iconName || raw.resourceClass || ''),
        pid       : raw.pid ? Number(raw.pid) : null,
        focused   : Boolean(raw.active),
        minimized : Boolean(raw.minimized),
        maximized : Boolean(raw.maximized),
        fullscreen: Boolean(raw.fullscreen),
        x         : Number(raw.x      || 0),
        y         : Number(raw.y      || 0),
        resourceName : String(raw.resourceName || ''),
        resourceClass: String(raw.resourceClass || ''),
        desktopFile  : String(raw.desktopFile || ''),
        dock          : Boolean(raw.dock),
        desktopWindow : Boolean(raw.desktopWindow),
        skipSwitcher  : Boolean(raw.skipSwitcher),
        width     : Number(raw.width  || 0),
        height    : Number(raw.height || 0),
    };
    return win;
}

// ─── D-Bus interface ──────────────────────────────────────────────────────────

function buildInterface(backend) {
    if (!dbus) return null;

    class TaskBarIface extends dbus.interface.Interface {
        Snapshot(json) {
            try {
                const list = JSON.parse(json);
                console.log('[KWinBackend] Snapshot:', list.length, 'windows');
                backend._receiveSnapshot(list);
            } catch (e) {
                console.error('[KWinBackend] Snapshot error:', e.message);
            }
        }
        WindowAdded(json) {
            try {
                const w = normalizeWindow(JSON.parse(json));
                if (w) backend._onAdded(w);
            } catch (e) { console.error('[KWinBackend] WindowAdded:', e.message); }
        }
        WindowRemoved(json) {
            try {
                const id = String(JSON.parse(json).internalId || '');
                if (id) backend._onRemoved(id);
            } catch (e) {}
        }
        WindowActivated(json) {
            try {
                const raw = JSON.parse(json);
                backend._onActivated(raw.internalId ? String(raw.internalId) : null);
            } catch (e) {}
        }
        TitleChanged(json) {
            try { const w = normalizeWindow(JSON.parse(json)); if (w) backend._onTitleChanged(w); }
            catch (e) {}
        }
        StateChanged(json) {
            try { const w = normalizeWindow(JSON.parse(json)); if (w) backend._onStateChanged(w); }
            catch (e) {}
        }
        GeometryChanged(json) {
            try { const w = normalizeWindow(JSON.parse(json)); if (w) backend._onGeometryChanged(w); }
            catch (e) {}
        }
        Hotkey(name) {
            backend.emit('global_shortcut', String(name || ''));
        }
        Log(text) {
            text = String(text || '');
            elog('[script] ' + text);
            if (text.indexOf('pinned') === 0) backend._scriptPinned = true;
        }
        GetReservation() {
            return `${backend._reservation.edge}:${backend._reservation.size}`;
        }
    }

    TaskBarIface.configureMembers({ methods: {
        Snapshot       : { inSignature: 's', outSignature: '' },
        WindowAdded    : { inSignature: 's', outSignature: '' },
        WindowRemoved  : { inSignature: 's', outSignature: '' },
        WindowActivated: { inSignature: 's', outSignature: '' },
        TitleChanged   : { inSignature: 's', outSignature: '' },
        StateChanged   : { inSignature: 's', outSignature: '' },
        GeometryChanged: { inSignature: 's', outSignature: '' },
        Hotkey         : { inSignature: 's', outSignature: '' },
        Log            : { inSignature: 's', outSignature: '' },
        GetReservation : { inSignature: '', outSignature: 's' },
    }});

    return new TaskBarIface(DBUS_INTERFACE);
}

// ─── KWinBackend ──────────────────────────────────────────────────────────────

class KWinBackend extends EventEmitter {
    constructor() {
        super();
        this.name            = 'kwin';
        this._reservation    = { edge: 'bottom', size: 0 };
        this.windows         = new Map();
        this.connected       = false;
        this._bus            = null;
        this._pollTimer      = null;
        this._snapshotTimer  = null;
        this._hasSnapshot    = false;
        this._usingDbus      = false;
        this._snapshotSeq    = 0;  // used to ignore duplicate snapshots
    }

    connect() {
        if (this.connected) return;
        this._connectAsync().catch(err => console.error('[KWinBackend] connect error:', err.message));
    }

    async _connectAsync() {
        console.log('[KWinBackend] Starting...');

        // 1. Stop plasmashell
        stopPlasmaShell();

        // 2. Register D-Bus service BEFORE loading script
        if (dbus) {
            try {
                this._bus = dbus.sessionBus();
                await this._bus.requestName(DBUS_SERVICE, 0);
                this._bus.export(DBUS_OBJ_PATH, buildInterface(this));
                this._usingDbus = true;
                console.log('[KWinBackend] D-Bus service ready');
            } catch (err) {
                console.warn('[KWinBackend] D-Bus failed:', err.message);
                if (this._bus) { try { this._bus.disconnect(); } catch(_){} this._bus = null; }
            }
        }

        this._startPinFallback();

        // 3. Notify shell — listeners attach here
        this.connected = true;
        this.emit('connected');

        if (!this._usingDbus) {
            this._startPolling();
            return;
        }

        // 4. Load script — it finds our service already registered and sends Snapshot
        try {
            // kwin-taskbar.js registers whatever shortcuts shortcuts-table.js lists.
            fs.writeFileSync(KWIN_SCRIPT_PATH, fs.readFileSync(KWIN_SCRIPT_SOURCE, 'utf8')
                .replace('/*__SHORTCUTS__*/[]', JSON.stringify(SHORTCUTS)));
            loadAndRunScript(KWIN_SCRIPT_PATH, SCRIPT_NAME);
            console.log('[KWinBackend] KWin script loaded');
        } catch (err) {
            console.error('[KWinBackend] Script load failed:', err.message);
            this._startPolling();
            return;
        }

        // 5. Watchdog — fall back to polling if no snapshot arrives
        this._snapshotTimer = setTimeout(() => {
            if (!this._hasSnapshot) {
                console.warn('[KWinBackend] No snapshot — falling back to polling');
                this._startPolling();
            }
        }, SNAPSHOT_TIMEOUT_MS);
    }

    // Safety net for the keep-above / keep-below rules: when the long-lived script has not reported that it
    // pinned the Taskbar and Desktop windows (script not loaded, D-Bus trouble, identity set late), pin them
    // with small one-shot scripts until it does.
    _startPinFallback() {
        if (this._pinTimer) return;
        let runs = 0;
        const code = `(function(){function n(v){return String(v||'').trim().toLowerCase();}`
            + `var ws=workspace.windowList();for(var i=0;i<ws.length;i++){var w=ws[i];`
            + `var names=[w.resourceClass,w.resourceName,w.desktopFileName];`
            + `var desk=names.some(function(x){return n(x).indexOf('elve-desktop')===0;})||n(w.caption)==='desktop';`
            + `var top=n(w.resourceClass)==='elve-taskbar'||n(w.resourceName)==='top'||/^top(\\s*[-\u2014:]|$)/.test(n(w.caption));`
            + `if(desk){try{w.keepAbove=false;w.keepBelow=true;workspace.lowerWindow(w);}catch(e){}}`
            + `if(top){try{w.keepAbove=true;}catch(e){}}}})();`;
        this._pinTimer = setInterval(() => {
            if (!this.connected) return;
            if (this._scriptPinned && runs > 2) return;       // the script has it covered
            if (++runs > 400) { clearInterval(this._pinTimer); this._pinTimer = null; return; }
            runKWinSnippet('Pin', code);
        }, 5000);
    }

    disconnect() {
        if (this._pinTimer) { clearInterval(this._pinTimer); this._pinTimer = null; }
        this.connected = false;
        if (this._snapshotTimer) { clearTimeout(this._snapshotTimer);  this._snapshotTimer = null; }
        if (this._pollTimer)     { clearInterval(this._pollTimer);      this._pollTimer = null; }
        unloadScript(SCRIPT_NAME);
        if (this._bus) { try { this._bus.disconnect(); } catch (_) {} this._bus = null; }
        startPlasmaShell();
        this.emit('disconnected');
    }

    // ── Public API ────────────────────────────────────────────────────────────

    focusWindow(id)       { withWindow('Activate', id, WINDOW_ACTIONS.Activate); return true; }
    minimizeWindow(id)    { withWindow('Minimize', id, WINDOW_ACTIONS.Minimize); return true; }
    closeWindow(id)       { withWindow('Close', id, WINDOW_ACTIONS.Close); return true; }
    maximizeWindow(id)    { withWindow('Maximize', id, WINDOW_ACTIONS.Maximize); return true; }
    setAlwaysOnTop(id)    { withWindow('Above', id, WINDOW_ACTIONS.Above); return true; }
    setAlwaysOnBottom(id) { withWindow('Below', id, WINDOW_ACTIONS.Below); return true; }
    focusShell()          { focusShellWindow(); return true; }
    setReservation(edge, size) { this._reservation = { edge: String(edge), size: Math.max(0, Math.round(Number(size) || 0)) }; return true; }
    raiseShell()          { raiseShellWindows(); return true; }

    async requestThumbnail(windowId) {
        const win = this.windows.get(windowId);
        return captureThumbnail(win);
    }

    getCursorPosition() { return { x: 0, y: 0 }; }
    getWindows()        { return Array.from(this.windows.values()); }

    // ── Polling fallback ──────────────────────────────────────────────────────

    _startPolling() {
        if (this._pollTimer) return;
        console.log('[KWinBackend] Polling via wmctrl');
        this._pollOnce();
        this._pollTimer = setInterval(() => this._pollOnce(), 1400);
    }

    _pollOnce() {
        this._fetchWmctrl()
            .then(wins => this._diffAndEmit(wins))
            .catch(e => console.warn('[KWinBackend] Poll error:', e.message));
    }

    _fetchWmctrl() {
        return new Promise(resolve => {
            let psMap = new Map(), activeId = '', wmLines = [];
            let pending = 3;
            const done = () => {
                if (--pending > 0) return;
                resolve(wmLines.map(line => {
                    const m = line.trim().match(/^(\S+)\s+\S+\s+(\d+)\s+\S+\s+(.*)$/);
                    if (!m) return null;
                    const wid = m[1].toLowerCase(), pid = Number(m[2]);
                    return normalizeWindow({ internalId: wid, caption: m[3] || psMap.get(pid) || '',
                        resourceClass: psMap.get(pid) || '', pid, active: wid === activeId });
                }).filter(Boolean));
            };
            exec('ps -eo pid=,comm=', (e, o) => { if (!e) o.split('\n').forEach(l => { const m=l.trim().match(/^(\d+)\s+(.+)$/); if(m) psMap.set(Number(m[1]),m[2].trim()); }); done(); });
            exec('xprop -root _NET_ACTIVE_WINDOW 2>/dev/null', (e, o) => { if (!e) { const m=o.match(/0x[0-9a-f]+/i); if(m) activeId=m[0].toLowerCase(); } done(); });
            exec('wmctrl -lp 2>/dev/null', (e, o) => { if (!e && o) wmLines=o.split('\n').filter(Boolean); done(); });
        });
    }

    // ── Snapshot handling ─────────────────────────────────────────────────────

    _receiveSnapshot(rawList) {
        // Ignore duplicate snapshots (script sends once, but be safe)
        if (this._hasSnapshot) {
            console.log('[KWinBackend] Ignoring duplicate snapshot');
            return;
        }

        if (this._snapshotTimer) { clearTimeout(this._snapshotTimer); this._snapshotTimer = null; }

        const next = new Map();
        (rawList || []).forEach(raw => {
            const w = normalizeWindow(raw);
            if (w) next.set(w.id, w);
        });

        this.windows      = next;
        this._hasSnapshot = true;
        console.log('[KWinBackend] Applied snapshot:', this.windows.size, 'windows');
        this.emit('window_list', Array.from(this.windows.values()));
    }

    _diffAndEmit(rawList) {
        const next = new Map();
        (rawList || []).forEach(raw => { const w = normalizeWindow(raw); if (w) next.set(w.id, w); });

        if (!this._hasSnapshot) {
            this.windows = next; this._hasSnapshot = true;
            this.emit('window_list', Array.from(this.windows.values()));
            return;
        }

        for (const [id, prev] of this.windows)
            if (!next.has(id)) this.emit('window_closed', prev);

        let focused = null;
        for (const [id, win] of next) {
            const prev = this.windows.get(id);
            if (!prev) { this.emit('window_created', win); }
            else {
                if (prev.title !== win.title) { this.emit('window_title_changed', win); this.emit('title_changed', win); }
                if (prev.minimized !== win.minimized || prev.maximized !== win.maximized || prev.fullscreen !== win.fullscreen) {
                    this.emit('window_state_changed', win);
                    if (prev.minimized !== win.minimized) this.emit('minimized', win);
                    if (prev.maximized !== win.maximized) this.emit('maximized', win);
                }
                if (!prev.focused && win.focused) focused = win;
            }
            if (win.focused) focused = win;
        }
        this.windows = next;
        if (focused) { this.emit('window_focused', focused); this.emit('focused', focused); }
    }

    // ── D-Bus event handlers ──────────────────────────────────────────────────

    _onAdded(win) {
        if (this.windows.has(win.id)) { Object.assign(this.windows.get(win.id), win); return; }
        this.windows.set(win.id, win);
        this.emit('window_created', win);
    }

    _onRemoved(id) {
        const w = this.windows.get(id); if (!w) return;
        this.windows.delete(id);
        this.emit('window_closed', w);
    }

    _onActivated(id) {
        this.windows.forEach((w, wid) => { w.focused = (wid === id); });
        if (id && this.windows.has(id)) {
            this.emit('window_focused', this.windows.get(id));
            this.emit('focused', this.windows.get(id));
        }
    }

    _onTitleChanged(win) {
        const w = this.windows.get(win.id); if (!w) return;
        w.title = win.title;
        this.emit('window_title_changed', w); this.emit('title_changed', w);
    }

    _onStateChanged(win) {
        const w = this.windows.get(win.id); if (!w) return;
        const pm = w.minimized, px = w.maximized;
        Object.assign(w, { minimized: win.minimized, maximized: win.maximized, fullscreen: win.fullscreen });
        if (w.minimized) {
            w.focused = false;
        }
        this.emit('window_state_changed', w);
        if (pm !== w.minimized) this.emit('minimized', w);
        if (px !== w.maximized) this.emit('maximized', w);
    }

    _onGeometryChanged(win) {
        const w = this.windows.get(win.id); if (!w) return;
        Object.assign(w, { x: win.x, y: win.y, width: win.width, height: win.height });
        this.emit('window_moved', w); this.emit('moved', w);
    }
}

module.exports = KWinBackend;
