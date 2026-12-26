// Synchronises a transparent wlr-layer-shell surface with the NW.js taskbar.
const { spawn } = require('child_process');
const fs = require('fs');
const layerPath = require('path');

class LayerShellReservation {
    constructor() { this.process = null; this.starting = false; this.last = ''; this.pending = null; this.restarts = 0; this.lastState = null; this.attempt = 0; }
    start() {
        if (this.process) return false;
        if (this.starting) return false;
        this.starting = true;
        window.ELVE.ensureNative('layer-shell-reservation', (error, binary) => {
            this.starting = false;
            if (error) return;
            try {
                const env = window.ELVE.waylandEnv(this.attempt);
                if (!env.__ELVE_WAYLAND_CANDIDATES) {
                    console.warn(`[LayerShell] no Wayland socket found (XDG_RUNTIME_DIR=${process.env.XDG_RUNTIME_DIR || '-'}, WAYLAND_DISPLAY=${process.env.WAYLAND_DISPLAY || '-'}); screen space cannot be reserved`);
                    return;
                }
                console.log(`[LayerShell] starting helper on ${env.WAYLAND_DISPLAY} (sockets: ${env.__ELVE_WAYLAND_CANDIDATES})`);
                this.process = spawn(binary, [], { stdio: ['pipe', 'ignore', 'pipe'], env });
                this.process.stderr.on('data', data => console.warn('[LayerShell]', data.toString().trim()));
                this.process.on('error', err => { console.warn('[LayerShell]', err.message); this.process = null; });
                this.process.on('exit', code => {
                    console.warn('[LayerShell] helper exited:', code);
                    if (code === 2) this.attempt++;   // could not connect: try the next socket
                    this.process = null;
                    this.last = '';
                    // Restart a few times so the reserved area does not silently vanish.
                    if (this.lastState && this.restarts++ < 5) {
                        setTimeout(() => this.update(this.lastState.position, this.lastState.thickness, this.lastState.enabled), 1000);
                    }
                });
                if (this.pending) {
                    const pending = this.pending;
                    this.last = '';
                    this.update(pending.position, pending.thickness, pending.enabled);
                }
            } catch (err) { console.warn('[LayerShell] start failed:', err.message); }
        });
        return false;
    }
    update(position, thickness, enabled = true) {
        const edge = ['top', 'bottom', 'left', 'right'].includes(position) ? position : 'bottom';
        const size = Math.max(1, Math.round(Number(thickness) || 1));
        this.lastState = { position: edge, thickness: size, enabled };
        // Tell the compositor backend too (KWin clamps maximized windows with it,
        // independently of the layer-shell helper).
        try { window.labwcClient && window.labwcClient.setReservation && window.labwcClient.setReservation(edge, enabled ? size : 0); } catch (_) {}
        this.pending = { position, thickness, enabled };
        if (!this.process && !this.start()) return false;
        const next = `${edge}:${size}:${enabled ? 1 : 0}`;
        if (next === this.last) return true;
        this.last = next;
        this.pending = null;
        try { this.process.stdin.write(`update ${edge} ${size} ${enabled ? 1 : 0}\n`); return true; } catch (_) { return false; }
    }
}

window.elveLayerShell = new LayerShellReservation();
window.updateLayerShellReservation = function() {
    const bar = document.getElementById('barID');
    if (!bar) return false;
    const position = window.barPosition || bar.dataset.position || 'bottom';
    const thickness = position === 'left' || position === 'right' ? bar.offsetWidth : bar.offsetHeight;
    // Resize permission is a UI preference; the compositor must reserve the
    // visible taskbar space in either mode.
    // Auto-hide: while the bar is collapsed nothing is reserved.
    if (bar.classList.contains('bar-collapsed')) return window.elveLayerShell.update(position, 1, false);
    return window.elveLayerShell.update(position, thickness, true);
};
window.addEventListener('load', () => setTimeout(window.updateLayerShellReservation, 120));
window.addEventListener('load', () => {
    const bar = document.getElementById('barID');
    if (bar && typeof ResizeObserver === 'function') {
        new ResizeObserver(() => window.updateLayerShellReservation()).observe(bar);
    }
});
