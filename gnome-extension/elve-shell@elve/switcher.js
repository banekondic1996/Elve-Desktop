// Alt+Tab (windows) and Super+Tab (desktops), drawn by GNOME Shell itself: only it can blur the screen and show live windows.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const CARD_W = 300, CARD_H = 232, GAP = 22, PAD = 36, HEAD = 46;
const BINDINGS = ['switch-applications', 'switch-applications-backward',
                  'switch-windows', 'switch-windows-backward'];

function accentColor() {
    try {
        const file = GLib.build_filenamev([GLib.get_user_config_dir(), 'elve', 'accent-color.json']);
        const [, bytes] = GLib.file_get_contents(file);
        const c = JSON.parse(new TextDecoder().decode(bytes)).accentColor;
        if (/^#[0-9a-f]{6}$/i.test(c)) return c;
    } catch (_) {}
    return '#e53935';
}

export class Switcher {
    enable() {
        const modes = Shell.ActionMode.NORMAL;
        for (const name of BINDINGS)
            Main.wm.setCustomKeybindingHandler(name, modes, (...args) => this._start(args[args.length - 1]));
    }

    disable() {
        this._close();
        try {       // workspaces as the user had them
            if (this._wasDynamic) new Gio.Settings({schema_id: 'org.gnome.mutter'}).set_boolean('dynamic-workspaces', true);
        } catch (_) {}
        this._wasDynamic = false;
        for (const name of BINDINGS)
            Main.wm.setCustomKeybindingHandler(name, Shell.ActionMode.NORMAL, Main.wm._startSwitcher.bind(Main.wm));
    }

    _start(binding) {
        try {
            const backward = binding.is_reversed() || binding.get_name().endsWith('-backward');
            if (this._root) return;
            const M = Clutter.ModifierType;
            const held = global.get_pointer()[2];
            const superKeys = M.MOD4_MASK | M.SUPER_MASK;
            this._desktops = !!(held & superKeys);
            this._mask = held & (M.MOD1_MASK | superKeys | M.CONTROL_MASK);
            const manager = global.workspace_manager;
            this._windows = this._desktops ? this._workspaces() : global.display
                .get_tab_list(Meta.TabList.NORMAL_ALL, manager.get_active_workspace())
                .filter(w => !w.skip_taskbar);
            const windows = this._windows;
            if (!windows.length) return;
            this._index = this._desktops ? manager.get_active_workspace_index() : 0;
            this._build();
            this._grab = Main.pushModal(this._root);
            this._root.grab_key_focus();
            this._move(!this._desktops && windows[0].minimized ? 0 : (backward ? -1 : 1));
            // Let go before we had the keyboard: switch straight away.
            this._poll = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 40, () => {
                if (this._mask && !(global.get_pointer()[2] & this._mask)) {
                    this._poll = 0;
                    this._commit();
                    return GLib.SOURCE_REMOVE;
                }
                return GLib.SOURCE_CONTINUE;
            });
        } catch (e) {
            console.warn('[elve-shell] switcher:', e.message);
            this._close();
        }
    }

    _build() {
        const monitor = Main.layoutManager.currentMonitor;
        const factor = St.ThemeContext.get_for_stage(global.stage).scale_factor;
        const n = this._windows.length + (this._desktops ? 1 : 0);     // and "new desktop"
        let s = factor, columns, rows;
        for (;; s -= 0.05 * factor) {
            columns = Math.max(1, Math.min(n, Math.floor((monitor.width * 0.9 - (2 * PAD - GAP) * s) / ((CARD_W + GAP) * s))));
            rows = Math.ceil(n / columns);
            if ((rows * (CARD_H + GAP) - GAP + 2 * PAD) * s <= monitor.height * 0.9 || s <= 0.3 * factor) break;
        }
        this._columns = columns;
        const k = v => Math.round(v * s);
        const px = v => Math.round(v * s / factor);      // CSS pixels are scaled by St

        this._root = new St.Widget({reactive: true, x: monitor.x, y: monitor.y,
            width: monitor.width, height: monitor.height, style: 'background-color: rgba(0,0,0,0.25);'});
        const blur = new Shell.BlurEffect({brightness: 0.75, mode: Shell.BlurMode.BACKGROUND});
        if ('radius' in blur) blur.radius = 60 * factor; else blur.sigma = 30 * factor;
        this._root.add_effect(blur);

        const width = k(columns * (CARD_W + GAP) - GAP + 2 * PAD), height = k(rows * (CARD_H + GAP) - GAP + 2 * PAD);
        const panel = new St.Widget({x: Math.round((monitor.width - width) / 2), y: Math.round((monitor.height - height) / 2),
            width, height, style: `background-color: rgba(30,32,40,0.55); border-radius: ${px(18)}px; border: 1px solid rgba(255,255,255,0.12);`});
        this._root.add_child(panel);

        const tracker = Shell.WindowTracker.get_default();
        this._buttons = [];
        const items = this._desktops ? [...this._windows, null] : this._windows;
        this._cards = items.map((win, i) => {
            const row = Math.floor(i / columns), inRow = Math.min(columns, n - row * columns);
            const left = (width - k(inRow * (CARD_W + GAP) - GAP)) / 2 + k((i % columns) * (CARD_W + GAP));
            const card = new St.Widget({reactive: true, x: Math.round(left) - k(5), y: k(PAD + row * (CARD_H + GAP) - 5),
                width: k(CARD_W + 10), height: k(CARD_H + 10)});
            const face = new St.Widget({x: k(5), y: k(5), width: k(CARD_W), height: k(CARD_H),
                style: `background-color: rgba(24,26,32,0.9); border-radius: ${px(14)}px;`});
            card.add_child(face);
            const text = (t, x, y, w, size = 15, color = 'white') => card.add_child(new St.Label({
                text: t, x: k(x), y: k(y), width: k(w), style: `color: ${color}; font-size: ${px(size)}px;`}));
            if (this._desktops) {
                if (win === null) {
                    text('+', 135, 60, 60, 60, '#ccc');
                    text('New desktop', 108, 160, 150);
                } else {
                    text(`Desktop ${win.index() + 1}`, 19, 18, CARD_W - 60);
                    const inside = global.display.get_tab_list(Meta.TabList.NORMAL_ALL, win)
                        .filter(w => !w.skip_taskbar && !w.is_on_all_workspaces());
                    inside.slice(0, 5).forEach((w, row) => {
                        const icon = tracker.get_window_app(w)?.create_icon_texture(px(20));
                        if (icon) { icon.set_position(k(19), k(58 + row * 33)); card.add_child(icon); }
                        text(row === 4 && inside.length > 5 ? `+ ${inside.length - 4} more` : w.get_title() || '',
                             49, 58 + row * 33, CARD_W - 60, 14);
                    });
                    if (!inside.length) text('Empty', 130, 120, 80, 15, '#999');
                }
            } else {
            const app = tracker.get_window_app(win);
            if (app) {
                const icon = app.create_icon_texture(px(24));
                icon.set_position(k(19), k(5 + (HEAD - 24) / 2));
                card.add_child(icon);
            }
            const title = new St.Label({text: win.get_title() || '', x: k(53), y: k(18), width: k(CARD_W - 90),
                style: `color: white; font-size: ${px(15)}px;`});
            card.add_child(title);
            const actor = win.get_compositor_private();
            if (actor && actor.width && actor.height) {
                const fit = Math.min(k(CARD_W - 16) / actor.width, k(CARD_H - HEAD - 8) / actor.height);
                const w = Math.round(actor.width * fit), h = Math.round(actor.height * fit);
                card.add_child(new Clutter.Clone({source: actor, width: w, height: h,
                    x: Math.round(k(5) + (k(CARD_W) - w) / 2), y: Math.round(k(5 + HEAD) + (k(CARD_H - HEAD - 8) - h) / 2)}));
            }
            }
            const frame = new St.Widget({width: k(CARD_W + 10), height: k(CARD_H + 10)});
            card.add_child(frame);
            const close = new St.Button({label: '\u2715', reactive: true, visible: false,
                x: k(CARD_W - 27), y: k(5 + (HEAD - 20) / 2), width: k(20), height: k(20),
                style: `background-color: #e53935; color: white; border-radius: ${px(10)}px; font-size: ${px(10)}px; padding: 0;`});
            close.connect('clicked', () => this._closeWindow(win));
            card.add_child(close);
            if (win === null || (this._desktops && this._windows.length < 2)) close.opacity = 0, close.reactive = false;
            this._buttons.push(close);
            card.connect('motion-event', () => {
                this._select(i);
                this._buttons.forEach(b => { b.visible = b === close; });
                return Clutter.EVENT_PROPAGATE;
            });
            card.connect('button-release-event', () => {
                if (win === null) this._addDesktop(); else { this._index = i; this._commit(); }
                return Clutter.EVENT_STOP;
            });
            panel.add_child(card);
            return frame;
        });
        this._frame = `border: ${Math.max(2, px(4))}px solid ${accentColor()}; border-radius: ${px(18)}px;`;

        this._root.connect('button-release-event', () => { this._close(); return Clutter.EVENT_STOP; });
        this._root.connect('key-press-event', (_a, event) => {
            const key = event.get_key_symbol();
            const shift = event.get_state() & Clutter.ModifierType.SHIFT_MASK;
            if (key === Clutter.KEY_Tab || key === Clutter.KEY_Above_Tab) this._move(shift ? -1 : 1);
            else if (this._desktops && (key === Clutter.KEY_plus || key === Clutter.KEY_Insert)) this._addDesktop();
            else if (key === Clutter.KEY_ISO_Left_Tab || key === Clutter.KEY_Left) this._move(-1);
            else if (key === Clutter.KEY_Right) this._move(1);
            else if (key === Clutter.KEY_Up && this._index >= this._columns) this._select(this._index - this._columns);
            else if (key === Clutter.KEY_Down && this._index + this._columns < n) this._select(this._index + this._columns);
            else if (key === Clutter.KEY_Return) this._commit();
            else if (key === Clutter.KEY_Escape) this._close();
            return Clutter.EVENT_STOP;
        });
        Main.layoutManager.uiGroup.add_child(this._root);
    }

    _closeWindow(win) {
        if (this._desktops) {
            if (this._windows.length < 2) return;
            global.workspace_manager.remove_workspace(win, global.get_current_time());
            this._windows = this._workspaces();
            this._index = Math.min(this._index, this._windows.length - 1);
            this._rebuild();
            return;
        }
        const left = this._windows.filter(w => w !== win);
        win.delete(global.get_current_time());
        if (!left.length) { this._close(); return; }
        this._windows = left;
        this._index = Math.min(this._index, left.length - 1);
        this._rebuild();
    }

    _select(i) {
        this._index = i;
        this._cards.forEach((frame, at) => { frame.style = at === i ? this._frame : null; });
    }

    _workspaces() {
        const manager = global.workspace_manager;
        return Array.from({length: manager.n_workspaces}, (_, i) => manager.get_workspace_by_index(i));
    }

    _commit() {
        const target = this._windows?.[this._index];
        const desktops = this._desktops;
        this._close();
        if (!target) return;
        if (desktops) target.activate(global.get_current_time());
        else Main.activateWindow(target);
    }

    _rebuild() {
        Main.popModal(this._grab);
        this._root.destroy();
        this._build();
        this._grab = Main.pushModal(this._root);
        this._root.grab_key_focus();
        this._select(this._index);
    }

    _addDesktop() {
        // GNOME's automatic workspaces drop empty ones at once: fix their number while Elve runs.
        const mutter = new Gio.Settings({schema_id: 'org.gnome.mutter'});
        const n = global.workspace_manager.n_workspaces;
        if (mutter.get_boolean('dynamic-workspaces')) {
            this._wasDynamic = true;
            new Gio.Settings({schema_id: 'org.gnome.desktop.wm.preferences'}).set_int('num-workspaces', n);
            mutter.set_boolean('dynamic-workspaces', false);
        }
        global.workspace_manager.append_new_workspace(false, global.get_current_time());
        this._windows = this._workspaces();
        this._index = this._windows.length - 1;
        this._rebuild();
    }

    _move(step) {
        const n = this._windows.length;
        this._select(((this._index + step) % n + n) % n);
    }

    _close(win = null) {
        if (this._poll) { GLib.source_remove(this._poll); this._poll = 0; }
        if (this._grab) { Main.popModal(this._grab); this._grab = null; }
        if (this._root) { this._root.destroy(); this._root = null; }
        this._windows = this._cards = this._buttons = null;
        if (win) Main.activateWindow(win);
    }
}
