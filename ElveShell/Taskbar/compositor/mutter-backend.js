// mutter-backend.js — GNOME Shell / Mutter backend.
// Talks to the "Elve Shell bridge" GNOME extension (gnome-extension/elve-shell@elve)
// over the session bus (org.elve.Shell).
const EventEmitter = require('events');
const _fs = require('fs'), _path = require('path'), _os = require('os');
function elog(msg) {
    try {
        const f = _path.join(process.env.XDG_CACHE_HOME || _path.join(_os.homedir(), '.cache'), 'elve', 'mutter.log');
        _fs.mkdirSync(_path.dirname(f), { recursive: true });
        _fs.appendFileSync(f, `${new Date().toISOString()} ${msg}\n`);
    } catch (_) {}
}

const NAME = 'org.elve.Shell', PATH = '/org/elve/Shell', IFACE = 'org.elve.Shell';
const TOP_RE = /^(top|elve taskbar)$/i, DESK_RE = /^(desktop|elve desktop)$/i;
// Identify our own windows by title or by the class/app-id given with --class (titles can differ, e.g. in VMs).
const isTopWin = (w) => TOP_RE.test(w.title || '') || /^elve-taskbar$/i.test(w.class || '') || /^elve-taskbar$/i.test(w.app_id || '');
const isDeskWin = (w) => DESK_RE.test(w.title || '') || /^elve-desktop$/i.test(w.class || '') || /^elve-desktop$/i.test(w.app_id || '');

class MutterBackend extends EventEmitter {
    constructor() {
        super();
        this.name = 'mutter';
        this.windows = new Map();
        this.connected = false;
        this.monitor = null;
        this._applied = new Map();
        this._timer = null; this._poll = null; this._retry = null; this._stopped = false;
        this._bus = null; this._iface = null; this._busy = false; this._again = false;
    }

    async connect() {
        this._stopped = false;
        let dbus;
        try { dbus = require('dbus-next'); }
        catch (e) { console.warn('[mutter] dbus-next not installed (npm install dbus-next):', e.message); return false; }
        try {
            this._bus = dbus.sessionBus();
            const obj = await this._bus.getProxyObject(NAME, PATH);
            this._iface = obj.getInterface(IFACE);
            this._iface.on('WindowsChanged', () => this._refresh());
            this._iface.on('Shortcut', (id) => this.emit('shortcut', id));
            this._iface.on('Osd', (icon, label, level) => this.emit('osd', { icon, label, level }));
            await this._iface.Attach();
            this.connected = true;
            this.emit('connected');
            this._poll = setInterval(() => this._refresh(), 3000);
            await this._refresh();
            return true;
        } catch (e) {
            console.warn('[mutter] bridge unavailable (' + e.message + '). Install/enable the extension: scripts/install-gnome.sh');
            elog('bridge unavailable: ' + e.message + ' (is the elve-shell@elve extension installed AND enabled? log out/in after install-gnome.sh)');
            try { this._bus && this._bus.disconnect(); } catch (_) {}
            this._bus = null; this._iface = null;
            if (!this._stopped) this._retry = setTimeout(() => this.connect(), 3000);
            return false;
        }
    }

    disconnect() {
        this._stopped = true;
        clearInterval(this._poll); clearTimeout(this._retry);
        try { this._bus && this._bus.disconnect(); } catch (_) {}
        this._bus = null; this._iface = null;
        if (this.connected) { this.connected = false; this.emit('disconnected'); }
    }

    async _refresh() {
        if (!this._iface) return;
        if (this._busy) { this._again = true; return; }
        this._busy = true;
        try {
            const data = JSON.parse(await this._iface.GetWindows());
            this.monitor = data.monitor;
            this._diff(data.windows || []);
        } catch (e) {
            if (!this._stopped) {
                console.warn('[mutter] lost bridge:', e.message);
                this._iface = null; clearInterval(this._poll);
                try { this._bus.disconnect(); } catch (_) {}
                if (this.connected) { this.connected = false; this.emit('disconnected'); }
                this._retry = setTimeout(() => this.connect(), 2000);
            }
        } finally {
            this._busy = false;
            if (this._again) { this._again = false; setTimeout(() => this._refresh(), 10); }
        }
    }

    _diff(list) {
        const next = new Map(list.map(w => [String(w.id), w]));
        for (const [id, old] of this.windows) {
            if (!next.has(id)) { this.windows.delete(id); this._applied.delete(id); this.emit('window_closed', id); this.emit('unmapped', id); }
        }
        for (const [id, w] of next) {
            const old = this.windows.get(id);
            this.windows.set(id, w);
            if (!old) { this.emit('window_created', w); this._applyRole(w); continue; }
            if (old.title !== w.title) { this.emit('window_title_changed', w); this.emit('title_changed', w); this._applyRole(w); }
            else if (old.class !== w.class || old.app_id !== w.app_id) this._applyRole(w);   // identity set late (slow VM)
            if (old.minimized !== w.minimized || old.maximized !== w.maximized || old.fullscreen !== w.fullscreen)
                this.emit('window_state_changed', w);
            if (old.minimized !== w.minimized) this.emit('minimized', w);
            if (old.maximized !== w.maximized) this.emit('maximized', w);
        }
        // The taskbar/desktop surfaces take focus when clicked; that is not "the active app".
        const f = list.find(w => w.focused && !isTopWin(w) && !isDeskWin(w));
        if (f && f.id !== this._focus) { this._focus = f.id; this.emit('window_focused', f); this.emit('focused', f); }
        this.emit('window_list', Array.from(this.windows.values()));
    }

    _applyRole(w) {
        const m = this.monitor; if (!m || !this._iface) return;
        const role = isTopWin(w) ? 'top' : isDeskWin(w) ? 'desktop' : null;
        if (!role || this._applied.get(w.id) === w.title + '|' + w.class) return;
        this._applied.set(w.id, w.title + '|' + w.class);
        // The extension pins layer and geometry (and re-fits on monitor/size changes) for a role.
        elog(`SetRole ${role}: title="${w.title}" class=${w.class} app_id=${w.app_id}`);
        this._iface.SetRole(w.id, role).catch(e => { console.warn('[mutter] SetRole failed:', e.message); elog('SetRole failed: ' + e.message); });
    }

    _call(m, ...a) { return this._iface ? this._iface[m](...a).then(() => true, () => false) : false; }
    getWindows() { return Array.from(this.windows.values()); }
    focusWindow(id) { return this._call('Activate', String(id)); }
    minimizeWindow(id) { return this._call('Minimize', String(id)); }
    closeWindow(id) { return this._call('Close', String(id)); }
    maximizeWindow(id) { return this._call('ToggleMaximize', String(id)); }
    setAlwaysOnTop(id) { return this._call('SetLayer', String(id), 'above'); }
    setAlwaysOnBottom(id) { return this._call('SetLayer', String(id), 'below'); }
    raiseShell() {
        const t = this.getWindows().find(w => isTopWin(w));
        return t ? this._call('SetLayer', t.id, 'above') : false;
    }
    focusShell() { return this.raiseShell(); }
    setReservation(edge, size) { return this._call('SetReservation', String(edge || ''), Math.round(size || 0)); }
    requestThumbnail() { return Promise.resolve(null); }
}

module.exports = MutterBackend;
