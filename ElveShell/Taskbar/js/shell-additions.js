// shell-additions.js — shortcut handlers, clipboard manager, volume OSD and the
// show-desktop button. The shortcut combos themselves live in shortcuts-table.js;
// this file only says what each shortcut id does.
(function () {
    const { exec, spawn } = require('child_process');
    const Shortcuts = window.Shortcuts;

    // ── Launcher / search ──────────────────────────────────────────────────
    function launcherAnchor() {
        const button = document.querySelector('[onclick="openAppMenu(event)"]');
        return button ? { currentTarget: button } : null;
    }

    function menuFrame() { return document.getElementById('appMenuID'); }

    function toggleLauncher() {
        window.openAppMenu(launcherAnchor());
    }

    // A bare Win tap opens the launcher. Win+Space (layout switch), Win+V ... also end with the
    // Win key being released; when the compositor consumed the other key the helper cannot tell,
    // so a launcher tap right after any other shortcut or layout change is ignored.
    Shortcuts.on('launcher', () => {
        if (Date.now() - (window.__elveLastChordAt || 0) < 1500) return;
        toggleLauncher();
    });
    Shortcuts.on('clipboard', () => toggleClipboardManager());
    Shortcuts.on('window-next', () => window.cycleShellWindow?.(false));
    Shortcuts.on('window-prev', () => window.cycleShellWindow?.(true));
    Shortcuts.on('show-desktop', () => showDesktop());

    // ── Show desktop ───────────────────────────────────────────────────────
    // The compositor's own Win+D hides every window, the taskbar and desktop included, and
    // there is no portable way to bring only those back. So the shell does it itself: the
    // desktop window is raised over the other windows (or they are minimized when there is no
    // desktop window) while the taskbar stays on top. Pressing again restores everything.
    function showDesktop() {
        window.focusDesktop?.();
    }

    // ── Clipboard manager ──────────────────────────────────────────────────
    const clipboardHistory = [];
    const MAX_CLIPS = 30;
    let clipOpen = false;
    let lastSignature = '';
    let returnWindowId = null;
    let clipEl = null;

    const escapeHtml = (text) => text.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');

    function captureClipboard() {
        try {
            const clip = nw.Clipboard.get();
            const types = clip.readAvailableTypes();
            const imageType = types.includes('png') ? 'png' : (types.includes('jpeg') ? 'jpeg' : null);
            let item = null;
            if (imageType) {
                const data = clip.get(imageType, true);
                if (data) item = { type: imageType, data, content: 'Image', ts: Date.now() };
            } else if (types.includes('text')) {
                const text = clip.get('text');
                if (text) item = { type: 'text', data: text, content: text, ts: Date.now() };
            }
            if (!item) return;
            const signature = `${item.type}:${item.data}`;
            if (signature === lastSignature) return;
            lastSignature = signature;
            clipboardHistory.unshift(item);
            if (clipboardHistory.length > MAX_CLIPS) clipboardHistory.pop();
            if (clipOpen) { renderClipboardList(); window.Panels.reposition('clipboardManagerID'); }
        } catch (error) {
            console.warn('[Clipboard] capture failed:', error.message);
        }
    }

    function buildClipboardWindow() {
        clipEl = document.createElement('div');
        clipEl.id = 'clipboardManagerID';
        clipEl.style.cssText = 'position:fixed;width:480px;max-height:60vh;display:none;flex-direction:column;overflow:hidden;box-sizing:border-box;'
            + 'background:rgba(18,18,20,0.94);backdrop-filter:blur(30px);border:1px solid rgba(255,255,255,0.15);'
            + 'border-radius:14px;padding:12px;z-index:200000;box-shadow:0 8px 40px rgba(0,0,0,0.6)';
        clipEl.innerHTML = `
            <div style="display:flex;align-items:center;justify-content:space-between;margin-bottom:10px;flex:0 0 auto">
                <span style="color:white;font-size:14px;font-weight:600">Clipboard History</span>
                <button data-act="close" style="background:transparent;border:none;color:rgba(255,255,255,0.5);cursor:pointer;font-size:18px">x</button>
            </div>
            <div id="clipboardListID" style="overflow-y:auto;flex:1 1 auto;min-height:0"></div>
            <div style="margin-top:8px;text-align:right;flex:0 0 auto">
                <button data-act="clear" style="background:rgba(255,255,255,0.08);border:1px solid rgba(255,255,255,0.15);color:rgba(255,255,255,0.6);padding:4px 12px;border-radius:6px;cursor:pointer;font-size:11px">Clear all</button>
            </div>`;
        document.body.appendChild(clipEl);

        clipEl.addEventListener('click', (event) => {
            const action = event.target.closest('[data-act]')?.dataset.act;
            if (action === 'close') closeClipboard();
            else if (action === 'del') {
                const row = event.target.closest('[data-index]');
                if (row) { clipboardHistory.splice(Number(row.dataset.index), 1); renderClipboardList(); window.Panels.reposition('clipboardManagerID'); }
            }
            else if (action === 'clear') { clipboardHistory.length = 0; renderClipboardList(); window.Panels.reposition('clipboardManagerID'); }
            else {
                const row = event.target.closest('[data-index]');
                if (row) pasteClip(Number(row.dataset.index));
            }
        });

        window.Panels.register('clipboardManagerID', { el: clipEl, isOpen: () => clipOpen, close: closeClipboard });
    }

    function renderClipboardList() {
        const list = document.getElementById('clipboardListID');
        if (!list) return;
        if (!clipboardHistory.length) {
            list.innerHTML = '<div style="color:rgba(255,255,255,0.3);text-align:center;padding:20px;font-size:12px">Nothing copied yet</div>';
            return;
        }
        const rowStyle = 'padding:8px 10px;margin:3px 0;border-radius:8px;cursor:pointer;overflow-wrap:anywhere;background:rgba(255,255,255,0.05);border:1px solid rgba(255,255,255,0.08)';
        list.innerHTML = clipboardHistory.map((item, index) => {
            const time = new Date(item.ts).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
            const body = item.type === 'text'
                ? `<div style="color:white;font-size:12px;white-space:pre-wrap;word-break:break-all;line-height:1.4">${escapeHtml(item.content.length > 120 ? item.content.slice(0, 120) + '...' : item.content)}</div>`
                : `<img src="data:image/${item.type};base64,${item.data}" alt="Clipboard image" style="display:block;max-height:80px;max-width:100%;object-fit:contain;border-radius:4px">`;
            return `<div data-index="${index}" style="${rowStyle};position:relative;padding-right:28px"><button data-act="del" title="Remove" style="position:absolute;top:5px;right:6px;width:18px;height:18px;line-height:16px;padding:0;border:0;border-radius:50%;background:rgba(255,255,255,0.10);color:rgba(255,255,255,0.75);cursor:pointer;font-size:12px">✕</button>${body}<div style="color:rgba(255,255,255,0.35);font-size:10px;margin-top:4px">${time}</div></div>`;
        }).join('');
    }

    function closeClipboard() {
        clipOpen = false;
        if (clipEl) clipEl.style.display = 'none';
    }

    // Clicking an entry: put it on the clipboard, close the window, give focus
    // back to the window that had it and send Ctrl+V.
    function pasteClip(index) {
        const item = clipboardHistory[index];
        if (!item) return;
        const targetWindowId = returnWindowId || window.getLastFocusedWindowId?.() || null;
        try {
            const clip = nw.Clipboard.get();
            if (item.type === 'text') clip.set(item.data, 'text');
            else clip.set(item.data, item.type, true);
            lastSignature = `${item.type}:${item.data}`;
        } catch (error) {
            console.warn('[Clipboard] set failed:', error.message);
        }
        closeClipboard();
        if (targetWindowId) window.labwcClient?.focusWindow(targetWindowId);
        else console.warn('[Clipboard] no previous window known; pasting into whatever has focus');
        // Wait for the compositor to move focus, then press Ctrl+V. Fallbacks, in order:
        // send-keys (KWin fake input / virtual keyboard / XTest), wtype, ydotool, xdotool.
        setTimeout(() => {
            window.sendKeys('ctrl+v', () => {
                exec('wtype -M ctrl v -m ctrl 2>/dev/null || ydotool key 29:1 47:1 47:0 29:0 2>/dev/null || xdotool key --clearmodifiers ctrl+v 2>/dev/null', (error) => {
                    if (error) console.warn('[Clipboard] no tool could press Ctrl+V (send-keys, wtype, ydotool, xdotool all failed)');
                });
            });
        }, 260);
    }

    function toggleClipboardManager() {
        if (!clipEl) buildClipboardWindow();
        if (clipOpen) { closeClipboard(); return; }
        returnWindowId = window.getLastFocusedWindowId?.() || null;
        window.Panels.markOpened('clipboardManagerID');
        clipOpen = true;
        clipEl.style.display = 'flex';
        renderClipboardList();
        const bar = document.getElementById('barID');
        window.Panels.get('clipboardManagerID').placeOptions = { gap: 14 };
        window.Panels.place(clipEl, bar ? { currentTarget: bar } : null, { gap: 14 });
        window.Panels.focusShell();
    }

    window.addEventListener('keydown', (event) => {
        if (!clipOpen || event.ctrlKey || event.altKey || event.metaKey || !/^[1-9]$/.test(event.key)) return;
        if (!clipboardHistory[Number(event.key) - 1]) return;
        event.preventDefault();
        pasteClip(Number(event.key) - 1);
    });

    window.toggleClipboardManager = toggleClipboardManager;
    captureClipboard();
    setInterval(captureClipboard, 2000);

    // GNOME (native Wayland): the shell extension grabs Super+V etc. and reports them over D-Bus.
    if (!window.__elveShortcutHooked) {
        window.__elveShortcutHooked = true;
        const wait = setInterval(() => {
            const comp = window.__elveCompositor;
            if (!comp || !comp.on) return;
            clearInterval(wait);
            comp.on('shortcut', (id) => window.dispatchEvent(new CustomEvent('shell-global-shortcut', { detail: id })));
        }, 500);
    }

    // ── Volume OSD (same commands and behaviour as the original shell) ─────
    const osd = document.createElement('div');
    osd.id = 'volumeOSD';
    osd.innerHTML = '<div id="volumeOSDIcon" aria-hidden="true"><svg viewBox="0 0 24 24" focusable="false"><path d="M4 9v6h4l5 4V5L8 9H4Zm12.5 3a4.5 4.5 0 0 0-2.1-3.8v7.6a4.5 4.5 0 0 0 2.1-3.8Zm0-8.2v2.1A7.5 7.5 0 0 1 20 12a7.5 7.5 0 0 1-3.5 6.1v2.1A9.5 9.5 0 0 0 22 12a9.5 9.5 0 0 0-5.5-8.2Z"/></svg></div><div class="volume-osd-slider"><div class="volume-osd-track"><div id="volumeOSDFill"></div></div><input id="volumeOSDSlider" type="range" min="0" max="150" value="50" aria-label="Volume"></div><span id="volumeOSDValue">50%</span>';
    osd.style.cssText = 'position:fixed;left:50%;bottom:100px;top:auto;transform:translateX(-50%);display:none;align-items:center;gap:12px;padding:14px 18px;border-radius:14px;background:rgba(20,20,24,.92);border:1px solid rgba(255,255,255,.18);box-shadow:0 10px 38px rgba(0,0,0,.55);z-index:2147483001;color:white;font:13px sans-serif;backdrop-filter:blur(20px)';
    document.body.appendChild(osd);
    const slider = osd.querySelector('#volumeOSDSlider');
    const valueLabel = osd.querySelector('#volumeOSDValue');
    const fill = osd.querySelector('#volumeOSDFill');
    let hideTimer = null;
    let hovered = false;

    const WINV = (window.ELVE_WIN && window.ELVE_WIN.system.volume) || null;   // Windows edition
    const GET_VOLUME_COMMAND = 'wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null || pactl get-sink-volume @DEFAULT_SINK@';
    const TOGGLE_MUTE_COMMAND = 'wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle 2>/dev/null || pactl set-sink-mute @DEFAULT_SINK@ toggle';

    function scheduleOsdHide() {
        clearTimeout(hideTimer);
        if (!hovered) hideTimer = setTimeout(() => { osd.style.display = 'none'; }, 2000);
    }
    function showVolumeOSD(value) {
        const v = Math.max(0, Math.min(150, Math.round(Number(value))));
        window.__elveLastVolume = v;
        if (window.MediaOSD && window.MediaOSD.enabled()) {        // Settings → Taskbar: media controls popup
            osd.style.display = 'none';
            window.MediaOSD.show(v);
            return;
        }
        slider.value = v;
        valueLabel.textContent = `${v}%`;
        fill.style.width = `${(v / 150) * 100}%`;
        osd.style.display = 'flex';
        scheduleOsdHide();
    }
    function parseVolume(stdout) {
        const percent = (stdout.match(/(\d+(?:\.\d+)?)%/) || [])[1];
        const decimal = (stdout.match(/Volume:\s*(\d+(?:\.\d+)?)/) || [])[1];
        const muted = /\[MUTED\]/i.test(stdout);
        return muted ? 0 : (percent ? Number(percent) : (decimal ? Number(decimal) * 100 : 50));
    }
    function setVolume(value) {
        const v = Math.max(0, Math.min(150, Math.round(Number(value))));
        ownChangeUntil = Date.now() + 400;
        lastObservedVolume = v;
        if (WINV) { WINV.set(Math.min(100, v)); showVolumeOSD(v); return; }
        exec(`wpctl set-volume @DEFAULT_AUDIO_SINK@ ${v}% 2>/dev/null || pactl set-sink-volume @DEFAULT_SINK@ ${v}%`, () => {});
        showVolumeOSD(v);
    }
    function adjustVolume(delta) {
        if (WINV) { WINV.start(); return setVolume((WINV.state.muted ? 0 : WINV.state.volume) + delta); }
        exec(GET_VOLUME_COMMAND, (error, stdout) => {
            const percent = (stdout.match(/(\d+(?:\.\d+)?)%/) || [])[1];
            const decimal = (stdout.match(/Volume:\s*(\d+(?:\.\d+)?)/) || [])[1];
            const current = percent ? Number(percent) : (decimal ? Number(decimal) * 100 : 50);
            setVolume(current + delta);
        });
    }
    slider.addEventListener('input', () => setVolume(slider.value));
    if (window.MediaOSD) window.MediaOSD.setVolumeSetter(setVolume);
    osd.addEventListener('mouseenter', () => { hovered = true; clearTimeout(hideTimer); });
    osd.addEventListener('mouseleave', () => { hovered = false; scheduleOsdHide(); });

    Shortcuts.on('volume-up', () => adjustVolume(5));
    Shortcuts.on('volume-down', () => adjustVolume(-5));
    Shortcuts.on('mute', () => {
        if (WINV) { WINV.toggleMute(); return; }
        exec(TOGGLE_MUTE_COMMAND, () => showVolumeOSD(0));
    });

    // Watch the audio server so changes made by media keys, another application or the system
    // mixer show the OSD. `pactl subscribe` prints one line per event for EVERY object (every
    // stream, source, client and card), which is a flood while anything plays audio. Only two
    // kinds of line can change the output volume, so everything else is dropped before it costs
    // a read:   Event 'change' on sink #N   and   Event 'change' on server
    const { execFile } = require('child_process');
    const VOLUME_EVENT = /'change' on (?:sink #\d+|server)\b/;
    let volumeMonitor = null;
    let volumeMonitorRetry = null;
    let volumePoll = null;
    let volumeEventTimer = null;
    let volumeReading = false;
    let volumeDirty = false;
    let lastObservedVolume = null;
    let ownChangeUntil = 0;      // events caused by our own setVolume are not shown a second time

    function readVolume(callback) {
        // No shell: wpctl first, pactl as the fallback.
        execFile('wpctl', ['get-volume', '@DEFAULT_AUDIO_SINK@'], { timeout: 3000 }, (error, stdout) => {
            if (!error && stdout) return callback(stdout);
            execFile('pactl', ['get-sink-volume', '@DEFAULT_SINK@'], { timeout: 3000 }, (error2, stdout2) => callback(error2 ? null : stdout2));
        });
    }
    function refreshVolumeModal() {
        if (Date.now() < ownChangeUntil) return;
        clearTimeout(volumeEventTimer);
        volumeEventTimer = setTimeout(() => {
            if (volumeReading) { volumeDirty = true; return; }   // at most one read in flight
            volumeReading = true;
            readVolume(stdout => {
                volumeReading = false;
                if (stdout) {
                    const current = parseVolume(stdout);
                    if (current !== lastObservedVolume) {
                        lastObservedVolume = current;
                        showVolumeOSD(current);
                    }
                }
                if (volumeDirty) { volumeDirty = false; refreshVolumeModal(); }
            });
        }, 120);   // a dragged slider or key repeat sends dozens of events; read once afterwards
    }
    // If `pactl subscribe` is unavailable (pactl missing, audio server down), poll slowly so the
    // OSD still follows hardware keys. The poll only runs while no monitor is alive.
    function setVolumePolling(on) {
        if (on && !volumePoll) volumePoll = setInterval(refreshVolumeModal, 2000);
        else if (!on && volumePoll) { clearInterval(volumePoll); volumePoll = null; }
    }
    function startVolumeMonitor() {
        if (WINV) {
            if (WINV._osdHooked) return;
            WINV._osdHooked = true;
            let first = true;
            WINV.on('change', (st) => {
                const shown = st.muted ? 0 : st.volume;
                if (first) { first = false; lastObservedVolume = shown; return; }   // initial read: no OSD
                if (shown === lastObservedVolume) return;
                lastObservedVolume = shown;
                showVolumeOSD(shown);
            });
            WINV.start();
            return;
        }
        // GNOME: gnome-settings-daemon handles the volume keys and asks the Shell to draw its OSD;
        // the Elve extension forwards that request, so show ours (works whatever the audio server).
        if (!window.__elveOsdHooked) {
            window.__elveOsdHooked = true;
            const hook = setInterval(() => {
                const comp = window.__elveCompositor;
                if (!comp || !comp.on) return;
                clearInterval(hook);
                comp.on('osd', ({ icon, level }) => {
                    if (!/audio-volume/.test(icon || '')) return;
                    const shown = /muted/.test(icon) ? 0 : Math.round((Number(level) || 0) * 100);
                    if (Date.now() < ownChangeUntil) return;
                    lastObservedVolume = shown;
                    showVolumeOSD(shown);
                });
            }, 500);
        }
        if (volumeMonitor || volumeMonitorRetry) return;
        let monitor;
        try {
            monitor = spawn('pactl', ['subscribe'], { stdio: ['ignore', 'pipe', 'ignore'], env: process.env });
        } catch (_) { monitor = null; }
        if (!monitor) { setVolumePolling(true); return; }
        volumeMonitor = monitor;
        let pending = '';
        monitor.stdout.on('data', chunk => {
            setVolumePolling(false);
            pending += chunk.toString();
            const lines = pending.split('\n');
            pending = lines.pop();
            if (pending.length > 4096) pending = '';
            for (const line of lines) {
                if (VOLUME_EVENT.test(line)) { refreshVolumeModal(); break; }
            }
        });
        const restart = () => {
            if (volumeMonitor !== monitor) return;
            volumeMonitor = null;
            setVolumePolling(true);
            volumeMonitorRetry = setTimeout(() => { volumeMonitorRetry = null; startVolumeMonitor(); }, 5000);
        };
        monitor.on('error', restart);
        monitor.on('exit', restart);
        window.addEventListener('beforeunload', () => { try { monitor.kill(); } catch (_) {} });
    }
    readVolume(stdout => {
        if (stdout) lastObservedVolume = parseVolume(stdout);
        startVolumeMonitor();
    });

    // ── Show desktop button ────────────────────────────────────────────────
    const bar = document.getElementById('barID');
    if (bar) {
        const button = document.createElement('div');
        button.id = 'showDesktopBtn';
        button.className = 'taskbutton color';
        button.title = 'Show Desktop';
        button.addEventListener('click', showDesktop);
        bar.appendChild(button);
    }

    window.showDesktop = showDesktop;
})();
