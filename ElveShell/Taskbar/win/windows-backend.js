// win/windows-backend.js — compositor backend for Windows (user32 through koffi).
// Same surface as the other backends: events window_list / window_created / window_closed /
// window_title_changed / window_state_changed / window_focused, and the focus/minimize/... methods.
const EventEmitter = require('events');
const path = require('path');

const SHELL_TITLES = /^(top|elve taskbar|desktop|elve desktop)$/i;
const TOP_RE = /^(top|elve taskbar)$/i, DESK_RE = /^(desktop|elve desktop)$/i;

const GWL_EXSTYLE = -20, WS_EX_TOOLWINDOW = 0x80, WS_EX_APPWINDOW = 0x40000, WS_EX_NOACTIVATE = 0x08000000;
const SW_HIDE = 0, SW_MAXIMIZE = 3, SW_SHOW = 5, SW_MINIMIZE = 6, SW_RESTORE = 9;
const SWP_NOSIZE = 1, SWP_NOMOVE = 2, SWP_NOACTIVATE = 0x10;
const HWND_BOTTOM = 1, HWND_TOPMOST = -1, HWND_NOTOPMOST = -2;
const WM_CLOSE = 0x10;
const SPI_GETWORKAREA = 0x30, SPI_SETWORKAREA = 0x2F, SPIF_UPDATE_SEND = 3;

class WindowsBackend extends EventEmitter {
    constructor() {
        super();
        this.name = 'windows';
        this.windows = new Map();
        this.connected = false;
        this._timer = null; this._focus = null;
        this._savedWork = null; this._taskbarHidden = false;
        this._layers = new Map();      // id -> 'above' | 'below'
        this._exitHook = () => this._restoreWindowsShell();
    }

    _load() {
        const koffi = require('koffi');
        this.koffi = koffi;
        const user32 = koffi.load('user32.dll');
        const kernel32 = koffi.load('kernel32.dll');
        let dwm = null; try { dwm = koffi.load('dwmapi.dll'); } catch (_) {}
        const RECT = koffi.struct('RECT', { left: 'int32', top: 'int32', right: 'int32', bottom: 'int32' });
        const Proc = koffi.proto('bool __stdcall EnumWindowsProc(intptr_t hwnd, intptr_t lParam)');
        this.RECT = RECT;
        this.f = {
            EnumWindows: user32.func('bool __stdcall EnumWindows(EnumWindowsProc *cb, intptr_t lParam)'),
            IsWindowVisible: user32.func('bool __stdcall IsWindowVisible(intptr_t h)'),
            IsIconic: user32.func('bool __stdcall IsIconic(intptr_t h)'),
            IsZoomed: user32.func('bool __stdcall IsZoomed(intptr_t h)'),
            GetWindowTextLengthW: user32.func('int __stdcall GetWindowTextLengthW(intptr_t h)'),
            GetWindowTextW: user32.func('int __stdcall GetWindowTextW(intptr_t h, _Out_ uint16_t *buf, int n)'),
            GetClassNameW: user32.func('int __stdcall GetClassNameW(intptr_t h, _Out_ uint16_t *buf, int n)'),
            GetWindowLongPtrW: user32.func('intptr_t __stdcall GetWindowLongPtrW(intptr_t h, int idx)'),
            GetWindow: user32.func('intptr_t __stdcall GetWindow(intptr_t h, uint32_t cmd)'),
            GetWindowThreadProcessId: user32.func('uint32_t __stdcall GetWindowThreadProcessId(intptr_t h, _Out_ uint32_t *pid)'),
            GetForegroundWindow: user32.func('intptr_t __stdcall GetForegroundWindow()'),
            SetForegroundWindow: user32.func('bool __stdcall SetForegroundWindow(intptr_t h)'),
            ShowWindow: user32.func('bool __stdcall ShowWindow(intptr_t h, int cmd)'),
            PostMessageW: user32.func('bool __stdcall PostMessageW(intptr_t h, uint32_t msg, uintptr_t w, intptr_t l)'),
            SetWindowPos: user32.func('bool __stdcall SetWindowPos(intptr_t h, intptr_t after, int x, int y, int cx, int cy, uint32_t flags)'),
            GetWindowRect: user32.func('bool __stdcall GetWindowRect(intptr_t h, _Out_ RECT *r)'),
            FindWindowW: user32.func('intptr_t __stdcall FindWindowW(str16 cls, str16 title)'),
            FindWindowExW: user32.func('intptr_t __stdcall FindWindowExW(intptr_t parent, intptr_t after, str16 cls, str16 title)'),
            GetSystemMetrics: user32.func('int __stdcall GetSystemMetrics(int i)'),
            SystemParametersInfoW: user32.func('bool __stdcall SystemParametersInfoW(uint32_t a, uint32_t b, _Inout_ RECT *c, uint32_t d)'),
            keybd_event: user32.func('void __stdcall keybd_event(uint8_t vk, uint8_t scan, uint32_t flags, uintptr_t extra)'),
            OpenProcess: kernel32.func('intptr_t __stdcall OpenProcess(uint32_t access, bool inherit, uint32_t pid)'),
            CloseHandle: kernel32.func('bool __stdcall CloseHandle(intptr_t h)'),
            QueryFullProcessImageNameW: kernel32.func('bool __stdcall QueryFullProcessImageNameW(intptr_t h, uint32_t flags, _Out_ uint16_t *buf, _Inout_ uint32_t *size)'),
            DwmGetWindowAttribute: dwm ? dwm.func('int32_t __stdcall DwmGetWindowAttribute(intptr_t h, uint32_t attr, _Out_ int32_t *v, uint32_t size)') : null
        };
        this.Proc = Proc;
        this._cb = koffi.register((h) => { this._tmp.push(h); return true; }, koffi.pointer(Proc));
    }

    _text(fn, h, n = 512) {
        const buf = new Uint16Array(n);
        const len = fn(h, buf, n);
        return len > 0 ? Buffer.from(buf.buffer, 0, len * 2).toString('utf16le') : '';
    }
    _exePath(pid) {
        if (!pid) return '';
        const h = this.f.OpenProcess(0x1000 /* QUERY_LIMITED_INFORMATION */, false, pid);
        if (!h) return '';
        try {
            const buf = new Uint16Array(1024), size = [1024];
            return this.f.QueryFullProcessImageNameW(h, 0, buf, size)
                ? Buffer.from(buf.buffer, 0, size[0] * 2).toString('utf16le') : '';
        } finally { this.f.CloseHandle(h); }
    }

    _eligible(h) {
        const f = this.f;
        if (!f.IsWindowVisible(h)) return false;
        const ex = Number(f.GetWindowLongPtrW(h, GWL_EXSTYLE));
        if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;
        if (f.GetWindow(h, 4 /* GW_OWNER */) && !(ex & WS_EX_APPWINDOW)) return false;
        if (f.DwmGetWindowAttribute) {                       // UWP apps in the background are "cloaked"
            const v = [0];
            if (f.DwmGetWindowAttribute(h, 14 /* DWMWA_CLOAKED */, v, 4) === 0 && v[0]) return false;
        }
        return true;
    }

    _snapshot() {
        const f = this.f;
        this._tmp = [];
        f.EnumWindows(this._cb, 0);
        const fg = Number(f.GetForegroundWindow());
        const out = [];
        for (const hRaw of this._tmp) {
            const h = Number(hRaw);
            if (!this._eligible(h)) continue;
            const title = this._text(f.GetWindowTextW, h);
            if (!title) continue;
            const cls = this._text(f.GetClassNameW, h, 256);
            if (cls === 'Progman' || cls === 'WorkerW' || cls === 'Shell_TrayWnd' || cls === 'Shell_SecondaryTrayWnd') continue;
            const pidBox = [0]; f.GetWindowThreadProcessId(h, pidBox);
            const exe = this._exePath(pidBox[0]);
            const exeBase = exe ? path.basename(exe).replace(/\.exe$/i, '') : cls;
            const r = {}; f.GetWindowRect(h, r);
            out.push({
                id: String(h), title, app_id: exeBase.toLowerCase(), class: exeBase, pid: pidBox[0], exe,
                focused: h === fg, minimized: !!f.IsIconic(h), maximized: !!f.IsZoomed(h), fullscreen: false,
                x: r.left, y: r.top, width: r.right - r.left, height: r.bottom - r.top
            });
        }
        return out;
    }

    connect() {
        try { this._load(); }
        catch (e) {
            console.warn('[windows] koffi unavailable (run: npm install koffi in ElveShell/Taskbar):', e.message);
            return false;
        }
        this.connected = true;
        process.on('exit', this._exitHook);
        try { window.addEventListener('beforeunload', this._exitHook); } catch (_) {}
        if (process.env.ELVE_KEEP_WIN_TASKBAR !== '1') this._hideWindowsTaskbar();
        this.emit('connected');
        this._refresh();
        this._timer = setInterval(() => this._refresh(), 600);
        return true;
    }

    disconnect() {
        clearInterval(this._timer); this._timer = null;
        this._restoreWindowsShell();
        process.removeListener('exit', this._exitHook);
        if (this.connected) { this.connected = false; this.emit('disconnected'); }
    }

    _refresh() {
        let list;
        try { list = this._snapshot(); } catch (e) { console.warn('[windows] enumerate failed:', e.message); return; }
        const next = new Map(list.map(w => [w.id, w]));
        for (const id of Array.from(this.windows.keys())) {
            if (!next.has(id)) { this.windows.delete(id); this._layers.delete(id); this.emit('window_closed', id); this.emit('unmapped', id); }
        }
        for (const [id, w] of next) {
            const old = this.windows.get(id);
            this.windows.set(id, w);
            if (!old) { this.emit('window_created', w); this._applyRole(w); continue; }
            if (old.title !== w.title) { this.emit('window_title_changed', w); this.emit('title_changed', w); this._applyRole(w); }
            if (old.minimized !== w.minimized || old.maximized !== w.maximized) this.emit('window_state_changed', w);
            if (old.minimized !== w.minimized) this.emit('minimized', w);
            if (old.maximized !== w.maximized) this.emit('maximized', w);
        }
        const f = list.find(w => w.focused && !SHELL_TITLES.test(w.title)) || list.find(w => w.focused);
        if (f && f.id !== this._focus) { this._focus = f.id; this.emit('window_focused', f); this.emit('focused', f); }
        // The Desktop stays at the bottom, the taskbar on top, whatever was clicked.
        for (const w of list) {
            if (DESK_RE.test(w.title) && this._layers.get(w.id) === 'below') this._setPos(w.id, HWND_BOTTOM);
        }
        this.emit('window_list', Array.from(this.windows.values()));
    }

    _setPos(id, after) {
        try { this.f.SetWindowPos(Number(id), after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); } catch (_) {}
    }

    _applyRole(w) {
        if (DESK_RE.test(w.title)) this.setAlwaysOnBottom(w.id);
        else if (TOP_RE.test(w.title)) this.setAlwaysOnTop(w.id);
    }

    // ── actions ──
    focusWindow(id) {
        const h = Number(id), f = this.f;
        if (f.IsIconic(h)) f.ShowWindow(h, SW_RESTORE);
        f.keybd_event(0x12, 0, 0, 0); f.keybd_event(0x12, 0, 2, 0);   // Alt tap lifts the foreground lock
        return !!f.SetForegroundWindow(h);
    }
    minimizeWindow(id) {
        const h = Number(id);
        if (this.f.IsIconic(h)) return this.focusWindow(id);
        return !!this.f.ShowWindow(h, SW_MINIMIZE);
    }
    maximizeWindow(id) {
        const h = Number(id);
        return !!this.f.ShowWindow(h, this.f.IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
    }
    closeWindow(id) { return !!this.f.PostMessageW(Number(id), WM_CLOSE, 0, 0); }
    setAlwaysOnTop(id) { this._layers.set(String(id), 'above'); this._setPos(id, HWND_TOPMOST); return true; }
    setAlwaysOnBottom(id) {
        this._layers.set(String(id), 'below');
        this._setPos(id, HWND_NOTOPMOST); this._setPos(id, HWND_BOTTOM); return true;
    }
    raiseShell() {
        for (const w of this.windows.values()) if (TOP_RE.test(w.title)) this.setAlwaysOnTop(w.id);
        return true;
    }
    focusShell() { return this.raiseShell(); }
    requestThumbnail() { return Promise.resolve(null); }
    getWindows() { return Array.from(this.windows.values()); }

    // ── screen space: shrink the work area so maximized windows stop at the taskbar ──
    setReservation(edge, size) {
        if (!this.f) return false;
        const f = this.f;
        if (!this._savedWork) { const r = {}; f.SystemParametersInfoW(SPI_GETWORKAREA, 0, r, 0); this._savedWork = r; }
        const W = f.GetSystemMetrics(0), H = f.GetSystemMetrics(1);
        const dpi = (typeof window !== 'undefined' && window.devicePixelRatio) || 1;
        const s = Math.max(0, Math.round((Number(size) || 0) * dpi));
        const r = { left: 0, top: 0, right: W, bottom: H };
        if (s > 0) {
            if (edge === 'top') r.top = s; else if (edge === 'left') r.left = s;
            else if (edge === 'right') r.right = W - s; else r.bottom = H - s;
        }
        return !!f.SystemParametersInfoW(SPI_SETWORKAREA, 0, r, SPIF_UPDATE_SEND);
    }

    // ── the stock Windows taskbar ──
    _hideWindowsTaskbar() {
        const f = this.f;
        const tray = f.FindWindowW('Shell_TrayWnd', null);
        if (tray) { f.ShowWindow(Number(tray), SW_HIDE); this._taskbarHidden = true; }
        let sec = 0;
        while ((sec = Number(f.FindWindowExW(0, sec, 'Shell_SecondaryTrayWnd', null)))) f.ShowWindow(sec, SW_HIDE);
    }
    _restoreWindowsShell() {
        try {
            const f = this.f; if (!f) return;
            if (this._taskbarHidden) {
                const tray = f.FindWindowW('Shell_TrayWnd', null);
                if (tray) f.ShowWindow(Number(tray), SW_SHOW);
                let sec = 0;
                while ((sec = Number(f.FindWindowExW(0, sec, 'Shell_SecondaryTrayWnd', null)))) f.ShowWindow(sec, SW_SHOW);
                this._taskbarHidden = false;
            }
            if (this._savedWork) { f.SystemParametersInfoW(SPI_SETWORKAREA, 0, this._savedWork, SPIF_UPDATE_SEND); this._savedWork = null; }
        } catch (_) {}
    }
}

module.exports = WindowsBackend;
