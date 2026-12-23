// panels.js — the one place that opens, places and closes popup panels
// (app menu, calendar, control center, search, clipboard, tray overflow).
//
// A panel is dismissed when:
//   * the user presses the pointer anywhere else inside the shell window,
//   * the shell window loses focus (nw "blur"),
//   * the compositor reports that a non-shell window got focus
//     (the shell is click-through, so clicks on other apps never reach the DOM),
//   * Escape is pressed.
//
// It also owns "requestShellFocus": the transparent, click-through shell window
// does not always receive keyboard focus on its own, so anything that needs
// typing asks for it explicitly.
(function () {
    const GAP = 10;
    const MARGIN = 8;
    const GRACE_MS = 350;      // ignore focus churn right after opening a panel

    const panels = new Map();  // id -> { id, el, isOpen, close, anchorEl }
    let lastOpenAt = 0;

    // ── Focus ───────────────────────────────────────────────────────────────
    function focusShell() {
        try { nw.Window.get().focus(); } catch (_) {}
        try { window.labwcClient?.focusShell?.(); } catch (_) {}
    }

    // Give keyboard focus to the shell and then to `element` (an input).
    function requestShellFocus(element) {
        focusShell();
        if (!element) return;
        const apply = () => { try { element.focus({ preventScroll: true }); } catch (_) {} };
        apply();
        setTimeout(apply, 60);
        setTimeout(apply, 200);
    }

    // ── Registration ────────────────────────────────────────────────────────
    function register(id, options = {}) {
        const el = options.el || document.getElementById(id);
        const entry = {
            id,
            el,
            anchorEl: null,
            isPinned: options.isPinned || null,
            isOpen: options.isOpen || (() => !!el && !el.classList.contains('hide')),
            close: options.close || (() => { if (el) el.classList.add('hide'); }),
        };
        panels.set(id, entry);
        return entry;
    }

    function get(id) {
        return panels.get(id) || register(id);
    }

    function isOpen(id) { return !!panels.get(id)?.isOpen(); }

    function close(id) {
        const entry = panels.get(id);
        if (entry && entry.isOpen()) {
            entry.close();
            entry.anchorEl = null;
        }
    }

    function closeAll(exceptId) {
        // A pinned panel (Edgy sidebar) stays until it is closed explicitly.
        panels.forEach((entry, id) => { if (id !== exceptId && !(entry.isPinned && entry.isPinned())) close(id); });
    }

    // ── Placement ───────────────────────────────────────────────────────────
    function taskbarPosition() {
        return String(window.barPosition || document.getElementById('barID')?.dataset.position || 'bottom');
    }

    function anchorRect(anchor) {
        if (!anchor) return null;
        const el = anchor.currentTarget || anchor.target || anchor;
        if (el && typeof el.getBoundingClientRect === 'function') return el.getBoundingClientRect();
        if (anchor.clientX !== undefined) {
            const x = anchor.clientX, y = anchor.clientY;
            return { left: x, right: x, top: y, bottom: y, width: 0, height: 0 };
        }
        return null;
    }

    function place(el, anchor, options = {}) {
        const rect = anchorRect(anchor);
        const w = el.offsetWidth;
        const h = el.offsetHeight;
        const vw = window.innerWidth;
        const vh = window.innerHeight;
        let left, top;
        if (!rect) {
            left = (vw - w) / 2;
            top = vh - h - 80;
        } else {
            const gap = options.gap ?? GAP;
            const cx = (rect.left + rect.right) / 2;
            const cy = (rect.top + rect.bottom) / 2;
            const start = options.align === 'start';
            switch (options.placement || taskbarPosition()) {
                case 'top':    left = start ? rect.left : cx - w / 2; top = rect.bottom + gap; break;
                case 'left':   left = rect.right + gap; top = start ? rect.top : cy - h / 2;   break;
                case 'right':  left = rect.left - w - gap; top = start ? rect.top : cy - h / 2; break;
                case 'bottom':
                default:       left = start ? rect.left : cx - w / 2; top = rect.top - h - gap; break;
            }
        }
        left = Math.min(Math.max(MARGIN, left), Math.max(MARGIN, vw - w - MARGIN));
        top = Math.min(Math.max(MARGIN, top), Math.max(MARGIN, vh - h - MARGIN));
        el.style.position = 'fixed';
        el.style.right = 'auto';
        el.style.bottom = 'auto';
        el.style.left = `${Math.round(left)}px`;
        el.style.top = `${Math.round(top)}px`;
    }

    // ── Open / toggle for class-based (.hide) panels ───────────────────────
    function open(id, anchor, options = {}) {
        const entry = get(id);
        const el = entry.el || (entry.el = document.getElementById(id));
        if (!el) return false;

        if (typeof window.ensureEmbeddedPanel === 'function') window.ensureEmbeddedPanel(id);

        if (entry.isOpen()) { close(id); return false; }
        closeAll(id);

        if (options.width) el.style.width = `${Math.round(options.width)}px`;
        if (options.height) el.style.height = `${Math.round(options.height)}px`;

        el.classList.remove('hide');
        el.style.visibility = 'hidden';
        place(el, anchor, options);
        el.style.visibility = '';

        entry.anchorEl = anchor?.currentTarget || anchor?.target || null;
        entry.placeOptions = options;
        lastOpenAt = Date.now();
        window.notifyPanelShown?.(id);
        if (options.focus !== false) focusShell();
        return true;
    }

    // Re-run placement after the panel changed size (it must stay clear of the taskbar).
    function reposition(id) {
        const entry = panels.get(id);
        if (!entry || !entry.isOpen() || !entry.el) return;
        const anchor = entry.anchorEl || document.getElementById('barID');
        place(entry.el, anchor ? { currentTarget: anchor } : null, entry.placeOptions || { gap: 14 });
    }

    // For panels with their own show/hide (search overlay, clipboard, tray popup).
    function markOpened(id, anchorEl) {
        closeAll(id);
        const entry = panels.get(id);
        if (entry) entry.anchorEl = anchorEl || null;
        lastOpenAt = Date.now();
    }

    // ── Dismissal triggers ──────────────────────────────────────────────────
    function insideOpenPanel(event) {
        const path = typeof event.composedPath === 'function' ? event.composedPath() : [event.target];
        for (const entry of panels.values()) {
            if (!entry.isOpen()) continue;
            if (entry.el && path.includes(entry.el)) return true;
            // The button that opened the panel toggles it itself on click.
            if (entry.anchorEl && path.includes(entry.anchorEl)) return true;
        }
        return path.some(node => node.classList && (node.classList.contains('shell-ctx-menu') || node.classList.contains('elve-color-popup')));
    }

    function anyOpen() {
        for (const entry of panels.values()) if (entry.isOpen()) return true;
        return false;
    }

    function dismissIfStale() {
        if (!anyOpen()) return;
        const appMenu = document.getElementById('appMenuID');
        if (appMenu && appMenu._isBeingResized && appMenu._isBeingResized()) return;
        if (Date.now() - lastOpenAt < GRACE_MS) return;
        closeAll();
    }

    document.addEventListener('pointerdown', (event) => {
        // Typing support: clicking a text field makes sure the shell owns the keyboard.
        const path = typeof event.composedPath === 'function' ? event.composedPath() : [event.target];
        const field = path.find(node => node.tagName && (
            node.tagName === 'INPUT' || node.tagName === 'TEXTAREA' || node.isContentEditable));
        if (field) {
            requestShellFocus(field);
        }
        if (!anyOpen() || insideOpenPanel(event)) return;
        closeAll();
    }, true);

    document.addEventListener('keydown', (event) => {
        if (event.key === 'Escape' && anyOpen()) {
            closeAll();
            event.stopPropagation();
        }
    }, true);

    try {
        nw.Window.get().on('blur', dismissIfStale);
    } catch (_) {
        window.addEventListener('blur', dismissIfStale);
    }

    // Fired by integrated-shell.js when the compositor focuses a window that is not the shell.
    window.addEventListener('shell-foreign-focus', dismissIfStale);

    // Panels hosted in iframes/webviews can ask for focus or dismissal.
    window.addEventListener('message', (event) => {
        const data = event && event.data;
        if (!data || typeof data !== 'object') return;
        if (data.action === 'requestFocus') focusShell();
    });

    window.Panels = {
        register, get, open, close, closeAll, isOpen, anyOpen, markOpened, place, reposition,
        focusShell, requestShellFocus, taskbarPosition,
    };
    window.requestShellFocus = requestShellFocus;
})();
