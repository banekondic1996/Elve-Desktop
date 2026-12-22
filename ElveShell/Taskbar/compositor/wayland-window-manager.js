// wayland-window-manager.js
// Window list and control for generic wlroots compositors (plain labwc, sway ...)
// through the wlr-foreign-toplevel-management helper `foreign-toplevel-listener`.
// KWin and the custom labwc IPC have their own backends.

const { spawn } = require('child_process');
const EventEmitter = require('events');
const fs = require('fs');
const path = require('path');

class WaylandWindowManager extends EventEmitter {
    constructor() {
        super();
        this.windows = new Map();
        this.compositor = 'wlroots';
        this.listenerProcess = null;
        this.start();
    }

    start() {
        const binary = path.join(__dirname, '..', 'native', 'bin', 'foreign-toplevel-listener');
        if (fs.existsSync(binary)) return this.spawnListener(binary);
        const build = spawn('sh', [path.join(__dirname, '..', 'native', 'build.sh'), 'foreign-toplevel-listener'], { stdio: ['ignore', 'ignore', 'pipe'] });
        let stderr = '';
        build.stderr.on('data', data => { stderr += data; });
        build.on('close', code => {
            if (code === 0) this.spawnListener(binary);
            else console.warn('[WindowManager] wlr-foreign-toplevel-management listener could not be built:\n' + stderr.trim());
        });
    }

    spawnListener(binary) {
        this.listenerProcess = spawn(binary, [], { stdio: ['pipe', 'pipe', 'pipe'] });
        let pending = '';
        this.listenerProcess.stdout.on('data', data => {
            pending += data;
            const lines = pending.split('\n');
            pending = lines.pop();
            for (const line of lines.filter(Boolean)) {
                try { this.handleEvent(JSON.parse(line)); } catch (_) {}
            }
        });
        this.listenerProcess.stderr.on('data', data => console.error('[WindowManager]', String(data).trim()));
        this.listenerProcess.on('close', code => {
            this.listenerProcess = null;
            if (code !== 0) console.warn('[WindowManager] listener exited with code', code);
        });
        this.listenerProcess.on('error', error => console.error('[WindowManager] listener failed:', error.message));
    }

    handleEvent(event) {
        const id = event.handle || event.id;
        switch (event.type) {
            case 'window_added':
            case 'new_toplevel': {
                const info = {
                    id,
                    caption: event.title || '',
                    appId: event.app_id || '',
                    pid: event.pid || null,
                    minimized: Boolean(event.minimized),
                    maximized: Boolean(event.maximized),
                    fullscreen: Boolean(event.fullscreen),
                    focused: Boolean(event.active)
                };
                this.windows.set(id, info);
                this.emit('window-added', info);
                break;
            }
            case 'title_changed':
            case 'app_id_changed':
            case 'state_changed': {
                const info = this.windows.get(id);
                if (!info) break;
                if (event.title !== undefined) info.caption = event.title;
                if (event.app_id !== undefined) info.appId = event.app_id;
                if (event.minimized !== undefined) info.minimized = Boolean(event.minimized);
                if (event.maximized !== undefined) info.maximized = Boolean(event.maximized);
                if (event.fullscreen !== undefined) info.fullscreen = Boolean(event.fullscreen);
                if (event.active !== undefined) info.focused = Boolean(event.active);
                this.emit('window-updated', info);
                break;
            }
            case 'window_closed':
            case 'closed': {
                const info = this.windows.get(id);
                if (!info) break;
                this.windows.delete(id);
                this.emit('window-removed', info);
                break;
            }
        }
    }

    send(verb, windowId) {
        if (this.listenerProcess) this.listenerProcess.stdin.write(`${verb} ${windowId}\n`);
    }
    activateWindow(windowId) { this.send('activate', windowId); }
    minimizeWindow(windowId) { this.send('minimize', windowId); }
    closeWindow(windowId)    { this.send('close', windowId); }

    getWindows() { return Array.from(this.windows.values()); }

    destroy() {
        if (this.listenerProcess) this.listenerProcess.kill();
    }
}

module.exports = WaylandWindowManager;
