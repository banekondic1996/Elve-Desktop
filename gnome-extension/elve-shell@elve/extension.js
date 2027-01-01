// Elve Shell bridge for GNOME Shell 45-49 (Mutter).
// D-Bus: name org.elve.Shell, path /org/elve/Shell, interface org.elve.Shell
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Switcher} from './switcher.js';

// Extensions that draw their own panels/icons; they are switched off (not uninstalled, and the
// enabled-extensions setting is untouched) while the Elve taskbar is attached.
const HIDE_EXTENSIONS = ['ubuntu-dock@ubuntu.com', 'dash-to-dock@micxgx.gmail.com',
                         'dash-to-panel@jderose9.github.com', 'ding@rastersoft.com',
                         'gtk4-ding@smedius.gitlab.com', 'desktop-icons@csoriano'];

const IFACE = `
<node>
  <interface name="org.elve.Shell">
    <method name="GetWindows"><arg type="s" direction="out" name="json"/></method>
    <method name="Attach"/>
    <method name="Activate"><arg type="s" direction="in" name="id"/></method>
    <method name="Minimize"><arg type="s" direction="in" name="id"/></method>
    <method name="Close"><arg type="s" direction="in" name="id"/></method>
    <method name="ToggleMaximize"><arg type="s" direction="in" name="id"/></method>
    <method name="SetLayer">
      <arg type="s" direction="in" name="id"/><arg type="s" direction="in" name="layer"/>
    </method>
    <method name="MoveResize">
      <arg type="s" direction="in" name="id"/>
      <arg type="i" direction="in" name="x"/><arg type="i" direction="in" name="y"/>
      <arg type="i" direction="in" name="w"/><arg type="i" direction="in" name="h"/>
    </method>
    <method name="SetReservation">
      <arg type="s" direction="in" name="edge"/><arg type="i" direction="in" name="size"/>
    </method>
    <method name="SetRole">
      <arg type="s" direction="in" name="id"/><arg type="s" direction="in" name="role"/>
    </method>
    <signal name="WindowsChanged"/>
    <signal name="Shortcut"><arg type="s" name="id"/></signal>
    <signal name="Osd">
      <arg type="s" name="icon"/><arg type="s" name="label"/><arg type="d" name="level"/>
    </signal>
  </interface>
</node>`;

export default class ElveShellBridge extends Extension {
    enable() {
        this._ids = [];          // [obj, id] signal handles
        this._wsig = new Map();  // window -> [ids]
        this._layers = new Map();// window -> layer
        this._debounce = 0;
        this._watch = 0;
        this._attached = false;
        this._saved = null;
        this._strut = null;
        this._roles = new Map();   // window -> 'top' | 'desktop'
        this._fitting = new Set();
        this._disabledExt = [];
        this._attnIds = [];

        this._dbus = Gio.DBusExportedObject.wrapJSObject(IFACE, this);
        this._dbus.export(Gio.DBus.session, '/org/elve/Shell');
        this._own = Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.elve.Shell',
            Gio.BusNameOwnerFlags.REPLACE, null, null);

        const d = global.display;
        this._conn(d, 'window-created', (_d, w) => { this._track(w); this._changed(); });
        this._conn(d, 'notify::focus-window', () => { this._changed(); this._reassertSoon(); });
        this._conn(d, 'restacked', () => this._reassertSoon());
        this._conn(global.window_manager, 'minimize', () => this._changed());
        this._conn(global.workspace_manager, 'active-workspace-changed', () => this._changed());
        this._conn(global.window_manager, 'unminimize', () => this._changed());
        this._conn(Main.layoutManager, 'monitors-changed', () => this._fitAll());
        this._conn(global.display, 'window-demands-attention', (_d, w) => this._attention(w));
        this._conn(global.display, 'window-marked-urgent', (_d, w) => this._attention(w));
        for (const a of global.get_window_actors()) this._track(a.meta_window);
    }

    disable() {
        this._detach();
        if (this._debounce) { GLib.source_remove(this._debounce); this._debounce = 0; }
        for (const [o, id] of this._ids) try { o.disconnect(id); } catch (_) {}
        this._ids = [];
        for (const [w, ids] of this._wsig) for (const id of ids) try { w.disconnect(id); } catch (_) {}
        this._wsig.clear();
        for (const w of this._layers.keys()) try { w.unmake_above(); w.unstick(); } catch (_) {}
        this._layers.clear();
        this._roles.clear(); this._fitting.clear();
        if (this._reasserting) { GLib.source_remove(this._reasserting); this._reasserting = 0; }
        this._setStrut(null, 0);
        if (this._own) { Gio.bus_unown_name(this._own); this._own = 0; }
        if (this._dbus) { this._dbus.unexport(); this._dbus = null; }
    }

    _conn(o, sig, fn) { this._ids.push([o, o.connect(sig, fn)]); }

    _track(w) {
        if (!w || this._wsig.has(w)) return;
        const ids = [];
        for (const s of ['notify::title', 'notify::minimized', 'notify::maximized-horizontally',
                         'notify::fullscreen', 'notify::appears-focused', 'notify::wm-class',
                         'workspace-changed'])
            try { ids.push(w.connect(s, () => this._changed())); } catch (_) {}
        ids.push(w.connect('unmanaged', () => {
            this._wsig.delete(w); this._layers.delete(w); this._roles.delete(w); this._changed();
        }));
        for (const sig of ['size-changed', 'position-changed'])
            ids.push(w.connect(sig, () => { if (this._roles.has(w)) this._fitSoon(w); }));
        try { ids.push(w.connect('notify::above', () => this._reassertSoon())); } catch (_) {}
        ids.push(w.connect('raised', () => {
            if (this._layers.get(w) === 'below') { try { w.lower(); } catch (_) {} }
        }));
        this._wsig.set(w, ids);
    }

    // The taskbar must stay above application windows (thumbnails/popups live inside it).
    _reassertSoon() {
        if (this._reasserting) return;
        this._reasserting = GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
            try {
                const wins = global.get_window_actors().map(a => a.meta_window);
                for (const [w, layer] of this._layers) {
                    if (layer !== 'above' || !wins.includes(w)) continue;
                    if (!w.above) { w.make_above(); continue; }
                    const order = global.display.sort_windows_by_stacking(wins);
                    const later = order.slice(order.indexOf(w) + 1);
                    if (later.some(o => !o.above && !o.minimized)) w.raise();
                }
            } catch (_) {}
            this._reasserting = 0;
            return GLib.SOURCE_REMOVE;
        });
    }

    _changed() {
        if (this._debounce || !this._dbus) return;
        this._debounce = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 40, () => {
            this._debounce = 0;
            try { this._dbus.emit_signal('WindowsChanged', null); } catch (_) {}
            return GLib.SOURCE_REMOVE;
        });
    }

    _find(id) {
        for (const a of global.get_window_actors()) {
            const w = a.meta_window;
            if (String(w.get_id()) === String(id)) return w;
        }
        return null;
    }

    _listed(w) {
        const t = w.get_window_type();
        return (t === Meta.WindowType.NORMAL || t === Meta.WindowType.DIALOG ||
                t === Meta.WindowType.MODAL_DIALOG) && !w.skip_taskbar;
    }

    _maximized(w) {
        try { if (typeof w.is_maximized === 'function') return w.is_maximized(); } catch (_) {}
        try { return w.maximized_horizontally && w.maximized_vertically; } catch (_) { return false; }
    }

    // ── D-Bus methods ──
    GetWindows() {
        const focus = global.display.focus_window;
        const out = [];
        for (const a of global.get_window_actors()) {
            const w = a.meta_window;
            if (!this._listed(w)) continue;
            const r = w.get_frame_rect();
            out.push({
                id: String(w.get_id()), title: w.get_title() || '',
                app_id: w.get_gtk_application_id() || w.get_wm_class() || '',
                class: w.get_wm_class() || '', pid: w.get_pid(),
                focused: w === focus, minimized: w.minimized,
                maximized: this._maximized(w), fullscreen: w.is_fullscreen(),
                elsewhere: !w.located_on_workspace(global.workspace_manager.get_active_workspace()),
                x: r.x, y: r.y, width: r.width, height: r.height,
            });
        }
        const m = Main.layoutManager.primaryMonitor;
        return JSON.stringify({monitor: m ? {x: m.x, y: m.y, width: m.width, height: m.height} : null,
                               windows: out});
    }

    Activate(id) {
        const w = this._find(id); if (!w) return;
        this._activate(w);
    }
    _activate(w) {
        if (w.minimized) w.unminimize();
        Main.activateWindow(w);
        // Clicking the (focusable) taskbar surface can leave focus on it: make sure the app got it.
        GLib.timeout_add(GLib.PRIORITY_DEFAULT, 70, () => {
            try {
                if (global.display.focus_window !== w) w.activate(global.get_current_time());
            } catch (_) {}
            return GLib.SOURCE_REMOVE;
        });
    }
    _attention(w) {   // "X is ready": bring the window up instead of only notifying
        if (!w || !this._attached || !this._listed(w)) return;
        this._activate(w);
    }
    SetRole(id, role) {
        const w = this._find(id); if (!w) return;
        this._track(w);
        this.SetLayer(id, role === 'top' ? 'above' : 'below');
        // Both windows are fitted exactly to their monitor (not maximized: GNOME drops always-on-top for maximized windows).
        this._roles.set(w, role);
        this._fit(w);
    }
    _monitorRect(w) {
        let i = -1;
        try { i = w.get_monitor(); } catch (_) {}
        const mons = Main.layoutManager.monitors || [];
        return mons[i] || Main.layoutManager.primaryMonitor;
    }
    _fit(w) {
        const m = this._monitorRect(w); if (!m) return;
        try { w.unmaximize(Meta.MaximizeFlags.BOTH); } catch (_) {}
        const r = w.get_frame_rect();
        if (r.x === m.x && r.y === m.y && r.width === m.width && r.height === m.height) return;
        w.move_resize_frame(true, m.x, m.y, m.width, m.height);
    }
    _fitSoon(w) {
        if (this._fitting.has(w)) return;
        this._fitting.add(w);
        GLib.timeout_add(GLib.PRIORITY_DEFAULT, 40, () => {
            this._fitting.delete(w);
            if (this._roles.has(w)) { try { this._fit(w); } catch (_) {} }
            return GLib.SOURCE_REMOVE;
        });
    }
    _fitAll() { for (const w of this._roles.keys()) this._fitSoon(w); }
    Minimize(id) { const w = this._find(id); if (w) { w.minimized ? w.unminimize() : w.minimize(); } }
    Close(id) { const w = this._find(id); if (w) w.delete(global.get_current_time()); }
    ToggleMaximize(id) {
        const w = this._find(id); if (!w) return;
        const B = Meta.MaximizeFlags.BOTH;
        if (this._maximized(w)) { try { w.unmaximize(B); } catch (_) { w.unmaximize(); } }
        else { try { w.maximize(B); } catch (_) { w.maximize(); } }
    }
    SetLayer(id, layer) {
        const w = this._find(id); if (!w) return;
        this._track(w);
        if (layer === 'above') {
            if (this._layers.get(w) === 'above' && w.above) return;   // already there: do not re-stack on every call
            this._layers.set(w, 'above'); w.make_above(); w.stick();
        }
        else if (layer === 'below') { this._layers.set(w, 'below'); w.unmake_above(); w.stick(); w.lower(); }
        else { this._layers.delete(w); w.unmake_above(); w.unstick(); }
    }
    MoveResize(id, x, y, ww, hh) {
        const w = this._find(id); if (!w) return;
        try { w.unmaximize(Meta.MaximizeFlags.BOTH); } catch (_) {}
        w.move_resize_frame(true, x, y, ww, hh);
    }
    SetReservation(edge, size) { this._setStrut(edge, size); }

    _setStrut(edge, size) {
        if (this._strut) { Main.layoutManager.removeChrome(this._strut); this._strut.destroy(); this._strut = null; }
        if (!edge || size <= 0) return;
        const m = Main.layoutManager.primaryMonitor; if (!m) return;
        let x = m.x, y = m.y, w = m.width, h = size;
        if (edge === 'bottom') y = m.y + m.height - size;
        else if (edge === 'left') { w = size; h = m.height; }
        else if (edge === 'right') { w = size; h = m.height; x = m.x + m.width - size; }
        const a = new St.Widget({x, y, width: w, height: h, reactive: false});
        Main.layoutManager.addChrome(a, {affectsStruts: true, affectsInputRegion: false, trackFullscreen: false});
        this._strut = a;
    }

    // Attach: hide GNOME UI while the calling client stays on the bus.
    AttachAsync(_params, invocation) {
        const sender = invocation.get_sender();
        invocation.return_value(null);
        this._hideUI();
        if (this._watch) Gio.bus_unwatch_name(this._watch);
        this._watch = Gio.bus_watch_name_on_connection(Gio.DBus.session, sender,
            Gio.BusNameWatcherFlags.NONE, null, () => this._detach());
    }

    _hideUI() {
        if (this._attached) return;
        this._attached = true;
        const ov = Main.overview;
        this._saved = {show: ov.show, toggle: ov.toggle};
        ov.hide();
        ov.show = () => {}; ov.toggle = () => {};
        const pb = Main.layoutManager.panelBox;
        pb.hide();
        try { Main.layoutManager._queueUpdateRegions(); } catch (_) {}

        // Other extensions that paint docks / desktop icons.
        const em = Main.extensionManager;
        for (const uuid of HIDE_EXTENSIONS) {
            try {
                const ext = em.lookup(uuid);
                if (ext && ext.state === 1 /* ENABLED */) {
                    em._callExtensionDisable(uuid);
                    this._disabledExt.push(uuid);
                }
            } catch (_) {}
        }

        // GNOME's own OSD and "window is ready" notifications are replaced by the Elve ones.
        const osd = Main.osdWindowManager;
        this._origOsd = osd.show;
        osd.show = (_monitor, icon, label, level, _max) => {
            let name = '';
            try { name = icon && icon.get_names ? icon.get_names().join(',') : (icon ? icon.to_string() : ''); } catch (_) {}
            try {
                this._dbus.emit_signal('Osd', GLib.Variant.new('(ssd)', [name, label || '', Number(level) || 0]));
            } catch (_) {}
        };
        try {
            const h = Main.windowAttentionHandler;
            for (const sig of ['window-demands-attention', 'window-marked-urgent']) {
                const key = sig === 'window-demands-attention' ? '_windowDemandsAttentionId' : '_windowMarkedUrgentId';
                if (h && h[key]) { global.display.disconnect(h[key]); h[key] = 0; this._attnIds.push(sig); }
            }
        } catch (_) {}
        this._addShortcuts();
    }

    // Global shortcuts for native Wayland (the X11 hotkey listener cannot see them there).
    _emitShortcut(id) {
        try { this._dbus.emit_signal('Shortcut', GLib.Variant.new('(s)', [id])); } catch (_) {}
    }
    _addShortcuts() {
        this._kbNames = [];
        try {
            this._settings = this.getSettings();
            // GNOME binds Super+V to its notification list; free it while the Elve shell runs.
            this._shellKb = new Gio.Settings({ schema_id: 'org.gnome.shell.keybindings' });
            this._savedTray = this._shellKb.get_value('toggle-message-tray');
            this._shellKb.set_strv('toggle-message-tray', []);
            for (const name of ['clipboard', 'search']) {
                Main.wm.addKeybinding(name, this._settings, Meta.KeyBindingFlags.IGNORE_AUTOREPEAT,
                    Shell.ActionMode.ALL, () => this._emitShortcut(name));
                this._kbNames.push(name);
            }
        } catch (e) { console.warn('[elve-shell] shortcuts unavailable:', e.message); }
        try {
            this._switcher = new Switcher();
            this._switcher.enable();
        } catch (e) { console.warn('[elve-shell] switcher unavailable:', e.message); }
        try {
            this._overlayId = global.display.connect('overlay-key', () => this._emitShortcut('launcher'));
        } catch (_) {}
    }
    _removeShortcuts() {
        for (const name of this._kbNames || []) { try { Main.wm.removeKeybinding(name); } catch (_) {} }
        this._kbNames = [];
        try { this._switcher?.disable(); } catch (_) {}
        this._switcher = null;
        if (this._overlayId) { try { global.display.disconnect(this._overlayId); } catch (_) {} this._overlayId = 0; }
        try { if (this._shellKb && this._savedTray) this._shellKb.set_value('toggle-message-tray', this._savedTray); } catch (_) {}
        this._shellKb = null; this._savedTray = null; this._settings = null;
    }

    _detach() {
        if (this._watch) { Gio.bus_unwatch_name(this._watch); this._watch = 0; }
        if (!this._attached) return;
        this._attached = false;
        this._removeShortcuts();
        const ov = Main.overview;
        delete ov.show; delete ov.toggle;   // restore prototype methods
        this._saved = null;
        Main.layoutManager.panelBox.show();
        try { Main.layoutManager._queueUpdateRegions(); } catch (_) {}
        this._setStrut(null, 0);
        if (this._origOsd) { delete Main.osdWindowManager.show; this._origOsd = null; }
        const em = Main.extensionManager;
        for (const uuid of this._disabledExt) { try { em._callExtensionEnable(uuid); } catch (_) {} }
        this._disabledExt = [];
        try {
            const h = Main.windowAttentionHandler;
            if (this._attnIds.includes('window-demands-attention'))
                h._windowDemandsAttentionId = global.display.connect('window-demands-attention', h._onWindowDemandsAttention.bind(h));
            if (this._attnIds.includes('window-marked-urgent'))
                h._windowMarkedUrgentId = global.display.connect('window-marked-urgent', h._onWindowDemandsAttention.bind(h));
        } catch (_) {}
        this._attnIds = [];
    }
}
