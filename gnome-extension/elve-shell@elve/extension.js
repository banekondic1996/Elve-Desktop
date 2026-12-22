// Elve Shell bridge for GNOME Shell 45-49 (Mutter).
// D-Bus: name org.elve.Shell, path /org/elve/Shell, interface org.elve.Shell
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import St from 'gi://St';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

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
    <signal name="WindowsChanged"/>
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

        this._dbus = Gio.DBusExportedObject.wrapJSObject(IFACE, this);
        this._dbus.export(Gio.DBus.session, '/org/elve/Shell');
        this._own = Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.elve.Shell',
            Gio.BusNameOwnerFlags.REPLACE, null, null);

        const d = global.display;
        this._conn(d, 'window-created', (_d, w) => { this._track(w); this._changed(); });
        this._conn(d, 'notify::focus-window', () => this._changed());
        this._conn(global.window_manager, 'minimize', () => this._changed());
        this._conn(global.window_manager, 'unminimize', () => this._changed());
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
        this._setStrut(null, 0);
        if (this._own) { Gio.bus_unown_name(this._own); this._own = 0; }
        if (this._dbus) { this._dbus.unexport(); this._dbus = null; }
    }

    _conn(o, sig, fn) { this._ids.push([o, o.connect(sig, fn)]); }

    _track(w) {
        if (!w || this._wsig.has(w)) return;
        const ids = [];
        for (const s of ['notify::title', 'notify::minimized', 'notify::maximized-horizontally',
                         'notify::fullscreen', 'notify::appears-focused', 'notify::wm-class'])
            try { ids.push(w.connect(s, () => this._changed())); } catch (_) {}
        ids.push(w.connect('unmanaged', () => {
            this._wsig.delete(w); this._layers.delete(w); this._changed();
        }));
        ids.push(w.connect('raised', () => {
            if (this._layers.get(w) === 'below') { try { w.lower(); } catch (_) {} }
        }));
        this._wsig.set(w, ids);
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
                x: r.x, y: r.y, width: r.width, height: r.height,
            });
        }
        const m = Main.layoutManager.primaryMonitor;
        return JSON.stringify({monitor: m ? {x: m.x, y: m.y, width: m.width, height: m.height} : null,
                               windows: out});
    }

    Activate(id) {
        const w = this._find(id); if (!w) return;
        if (w.minimized) w.unminimize();
        Main.activateWindow(w);
    }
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
        if (layer === 'above') { this._layers.set(w, 'above'); w.make_above(); w.stick(); }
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
        Main.layoutManager.panelBox.hide();
    }

    _detach() {
        if (this._watch) { Gio.bus_unwatch_name(this._watch); this._watch = 0; }
        if (!this._attached) return;
        this._attached = false;
        const ov = Main.overview;
        delete ov.show; delete ov.toggle;   // restore prototype methods
        this._saved = null;
        Main.layoutManager.panelBox.show();
        this._setStrut(null, 0);
    }
}
