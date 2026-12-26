// kwin-taskbar.js — KWin 6 script
// Sends window events to com.taskbar.KWin D-Bus service.
// Enforces new windows open within the usable area (above taskbar).

var SERVICE = "com.taskbar.KWin";
var OBJ     = "/TaskBar";
var IFACE   = "com.taskbar.KWin";

function send(method, json) {
    callDBus(SERVICE, OBJ, IFACE, method, json);
}

function elog(text) { try { callDBus(SERVICE, OBJ, IFACE, 'Log', String(text)); } catch (e) {} }

function winData(w) {
    var fg = w.frameGeometry || {};
    return {
        internalId   : String(w.internalId),
        caption      : w.caption,
        desktopFile  : w.desktopFileName,
        resourceName : w.resourceName,
        resourceClass: w.resourceClass,
        dock         : w.dock,
        desktopWindow: w.desktopWindow,
        skipSwitcher : w.skipSwitcher,
        iconName     : w.resourceClass || w.resourceName || w.desktopFileName || "",
        pid          : w.pid,
        active       : w.active,
        minimized    : w.minimized,
        maximized    : w.maximized,
        fullscreen   : w.fullScreen,
        x            : fg.x      !== undefined ? fg.x      : w.x,
        y            : fg.y      !== undefined ? fg.y      : w.y,
        width        : fg.width  !== undefined ? fg.width  : w.width,
        height       : fg.height !== undefined ? fg.height : w.height,
    };
}

function winJson(w) { return JSON.stringify(winData(w)); }

function isElveInfrastructureWindow(w) {
    if (!w) return false;
    var values = [w.caption, w.desktopFileName, w.resourceClass, w.resourceName];
    return values.some(function(value) {
        var name = String(value || '').trim().toLowerCase();
        // KWin may append a screen or application suffix to the caption.
        // Match those decorated panel captions while keeping app IDs exact.
        var panelCaption = value === w.caption && /^top(?:$|\s*[-—:]\s*)/.test(name);
        return panelCaption || name === 'top' || name === 'desktop' || name === 'elve desktop'
            || name === 'elve-desktop' || name === 'elve-taskbar';
    });
}

function isElveTopPanel(w) {
    if (!w) return false;
    var caption = String(w.caption || '').trim().toLowerCase();
    return /^top(?:$|\s*[-—:]\s*)/.test(caption)
        || String(w.resourceName || '').trim().toLowerCase() === 'top';
}

function isElveDesktopWindow(w) {
    if (!w) return false;
    return [w.resourceClass, w.resourceName, w.desktopFileName, w.caption].some(function(v) {
        var n = String(v || '').trim().toLowerCase();
        return n === 'desktop' || n === 'elve-desktop' || n === 'elve desktop' || n.indexOf('elve-desktop') === 0;
    });
}

// The Desktop must stay below every normal window, also after it was clicked or focused
// (a KWin window rule can do the same, but this works without any setup).
var pinnedDesktops = {};
function pinDesktopBelow(w) {
    try { if (w.keepAbove) w.keepAbove = false; } catch (e) {}
    try { if (!w.keepBelow) w.keepBelow = true; } catch (e) {}
    try { workspace.lowerWindow(w); } catch (e) {}
}
function hookDesktopWindow(w) {
    var id = String(w.internalId);
    pinDesktopBelow(w);
    elog('pinned desktop below: class=' + w.resourceClass + ' caption=' + w.caption + ' keepBelow=' + w.keepBelow);
    if (pinnedDesktops[id]) return;
    pinnedDesktops[id] = true;
    ['keepBelowChanged', 'keepAboveChanged', 'activeChanged', 'minimizedChanged'].forEach(function(sig) {
        try { if (w[sig]) w[sig].connect(function() { pinDesktopBelow(w); }); } catch (e) {}
    });
}

var pinnedTops = {};
function hookTopPanel(w) {
    var id = String(w.internalId);
    try { w.keepAbove = true; } catch (e) {}
    elog('pinned top above: class=' + w.resourceClass + ' caption=' + w.caption + ' keepAbove=' + w.keepAbove);
    if (pinnedTops[id]) return;
    pinnedTops[id] = true;
    ['keepAboveChanged', 'activeChanged', 'minimizedChanged'].forEach(function(sig) {
        try { if (w[sig]) w[sig].connect(function() { try { if (!w.keepAbove) w.keepAbove = true; } catch (e) {} }); } catch (e) {}
    });
}

function markElveInfrastructureWindow(w) {
    if (isElveDesktopWindow(w)) hookDesktopWindow(w);
    if (!isElveInfrastructureWindow(w)) return;
    try { w.skipSwitcher = true; } catch (e) {}
    try { w.skipTaskbar = true; } catch (e) {}
    if (isElveTopPanel(w)) hookTopPanel(w);
}

function isTaskbarWindow(w) {
    if (!w)                return false;
    if (isElveInfrastructureWindow(w)) return false;
    if (!w.managed)        return false;
    // Some applications launched through pkexec inherit KWin's skipTaskbar
    // hint even though their normal window is present in Alt+Tab. Keep normal
    // windows visible in this taskbar; transient/non-normal windows remain
    // filtered below.
    if (w.desktopWindow)   return false;
    if (w.dock)            return false;
    if (w.splash)          return false;
    if (w.tooltip)         return false;
    if (w.notification)    return false;
    if (w.onScreenDisplay) return false;
    if (w.appletPopup)     return false;
    return w.normalWindow || w.dialog;
}

// ── Enforce window fits in usable area ─────────────────────────────────────────
// workspace.clientArea(option, screen, desktop) — KWin 6 API
// KWin::ClientAreaOption enum values:
//   0 = PlacementArea  — where new windows may be placed (excludes panels/docks)
//   1 = MovementArea
//   2 = MaximizeArea
//   3 = MaximizeFullArea
//   4 = FullScreenArea
//   5 = WorkArea
// PlacementArea (0) is what KWin uses internally for auto-placement, so it
// already accounts for any struts registered by panels (including NW.js docks).

// The shell tells the backend how much of which screen edge the taskbar occupies
// (GetReservation returns "edge:size"). It is cached here and refreshed at most once
// a second, so maximized windows stay clear of the taskbar even when the compositor
// itself was not told to reserve the space.
var reserved = { edge: "bottom", size: 0 };
var reservedAt = 0;
function refreshReservation(done) {
    var now = Date.now();
    if (now - reservedAt < 1000) { if (done) done(); return; }
    reservedAt = now;
    try {
        callDBus(SERVICE, OBJ, IFACE, "GetReservation", function(reply) {
            if (reply) {
                var parts = String(reply).split(":");
                reserved = { edge: parts[0], size: parseInt(parts[1], 10) || 0 };
            }
            if (done) done();
        });
    } catch (e) { if (done) done(); }
}

function usableArea(area, screen, desktop) {
    if (!reserved.size) return area;
    var full = workspace.clientArea(4, screen, desktop);   // FullScreenArea = whole output
    var x1 = full.x, y1 = full.y, x2 = full.x + full.width, y2 = full.y + full.height;
    if (reserved.edge === "bottom") y2 -= reserved.size;
    else if (reserved.edge === "top") y1 += reserved.size;
    else if (reserved.edge === "left") x1 += reserved.size;
    else if (reserved.edge === "right") x2 -= reserved.size;
    x1 = Math.max(x1, area.x); y1 = Math.max(y1, area.y);
    x2 = Math.min(x2, area.x + area.width); y2 = Math.min(y2, area.y + area.height);
    return { x: x1, y: y1, width: x2 - x1, height: y2 - y1 };
}

function enforceUsableArea(w) {
    refreshReservation(function() { clampToUsableArea(w); });
}

function clampToUsableArea(w) {
    if (!w || !w.managed) return;
    if (w.fullScreen)     return;
    if (!w.maximized)     return;

    try {
        var screen  = w.output || workspace.activeScreen;
        var desktop = (typeof workspace.currentDesktop === 'object')
            ? workspace.currentDesktop   // KWin 6: VirtualDesktop object
            : workspace.currentDesktop;  // KWin 5: integer — both forms work
        // PlacementArea = 0
        var area = workspace.clientArea(0, screen, desktop);
        if (!area) return;
        area = usableArea(area, screen, desktop);

        var fg = w.frameGeometry;
        if (!fg) return;

        var x  = fg.x, y = fg.y, ww = fg.width, wh = fg.height;
        var dirty = false;

        // Clamp height so bottom doesn't go below usable area
        if (y + wh > area.y + area.height) {
            wh = area.y + area.height - y;
            dirty = true;
        }
        // Clamp top
        if (y < area.y) {
            y = area.y;
            dirty = true;
        }
        // Re-clamp height after y adjustment
        if (y + wh > area.y + area.height) {
            wh = area.y + area.height - y;
            dirty = true;
        }
        // Clamp width
        if (x + ww > area.x + area.width) {
            ww = area.x + area.width - x;
            dirty = true;
        }
        if (x < area.x) {
            x = area.x;
            dirty = true;
        }

        if (dirty) {
            w.frameGeometry = { x: x, y: y, width: ww, height: wh };
        }
    } catch(e) {
        // clientArea may throw if screen/desktop is invalid — ignore silently
    }
}

// ── Snapshot ───────────────────────────────────────────────────────────────────
function sendSnapshot() {
    var wins = workspace.windowList();
    var list = [];
    for (var i = 0; i < wins.length; i++) {
        if (isTaskbarWindow(wins[i])) list.push(winData(wins[i]));
    }
    send("Snapshot", JSON.stringify(list));
}

sendSnapshot();

// ── Workspace signals ──────────────────────────────────────────────────────────
// A window can be mapped before its title / app id is known (NW.js sets the title once the page has
// loaded, which is late on a slow machine or VM). Re-evaluate whenever that identity changes.
var announced = {}, identityWatched = {};
function reevaluateWindow(w) {
    var id = String(w.internalId);
    markElveInfrastructureWindow(w);
    var should = isTaskbarWindow(w);
    if (should && !announced[id]) { announced[id] = true; send("WindowAdded", winJson(w)); hookWindow(w); }
    else if (!should && announced[id]) { announced[id] = false; send("WindowRemoved", JSON.stringify({ internalId: id })); }
}
function watchIdentity(w) {
    var id = String(w.internalId);
    if (identityWatched[id]) return;
    identityWatched[id] = true;
    ['captionChanged', 'windowClassChanged', 'desktopFileNameChanged', 'windowRoleChanged'].forEach(function(sig) {
        try { if (w[sig]) w[sig].connect(function() { reevaluateWindow(w); }); } catch (e) {}
    });
}

workspace.windowAdded.connect(function(w) {
    watchIdentity(w);
    markElveInfrastructureWindow(w);
    if (!isTaskbarWindow(w)) return;
    announced[String(w.internalId)] = true;
    send("WindowAdded", winJson(w));
    hookWindow(w);

    if (w.maximized) {
        var enforced = false;
        function doEnforce() {
            if (enforced) return;
            enforced = true;
            try { enforceUsableArea(w); } catch(_) {}
            try { w.windowShown.disconnect(doEnforce); } catch(_) {}
            try { w.frameGeometryChanged.disconnect(onGeom); } catch(_) {}
        }
        function onGeom() { doEnforce(); }
        if (w.windowShown) {
            try { w.windowShown.connect(doEnforce); } catch(_) {}
        }
        try { w.frameGeometryChanged.connect(onGeom); } catch(_) {}
    }
});

workspace.windowRemoved.connect(function(w) {
    send("WindowRemoved", JSON.stringify({ internalId: String(w.internalId) }));
});

workspace.windowActivated.connect(function(w) {
    if (w && isElveDesktopWindow(w)) pinDesktopBelow(w);
    send("WindowActivated", w ? winJson(w) : "{}");
});

// ── Per-window signals ─────────────────────────────────────────────────────────
function hookWindow(w) {
    if (!w) return;
    w.captionChanged.connect(function()      { send("TitleChanged",    winJson(w)); });
    // A maximized window must never extend under the taskbar.
    w.frameGeometryChanged.connect(function() { if (w.maximized && !w.fullScreen) enforceUsableArea(w); });
    w.minimizedChanged.connect(function()    { send("StateChanged",    winJson(w)); });
    w.fullScreenChanged.connect(function()   { send("StateChanged",    winJson(w)); });
    w.maximizedChanged.connect(function()    {
        if (w.maximized) {
            try { enforceUsableArea(w); } catch(_) {}
        }
        send("StateChanged", winJson(w));
    });
    w.frameGeometryChanged.connect(function(){
        if (w.maximized) {
            try { enforceUsableArea(w); } catch(_) {}
        }
        send("GeometryChanged", winJson(w));
    });
}

var existing = workspace.windowList();
for (var i = 0; i < existing.length; i++) {
    watchIdentity(existing[i]);
    markElveInfrastructureWindow(existing[i]);
    if (isTaskbarWindow(existing[i])) { announced[String(existing[i].internalId)] = true; hookWindow(existing[i]); }
}

// Shortcuts come from shortcuts-table.js (injected by kwin-backend.js).
var SHORTCUTS = /*__SHORTCUTS__*/[];
SHORTCUTS.forEach(function(shortcut) {
    if (shortcut.kwin === false) return;
    shortcut.combos.forEach(function(combo, index) {
        try {
            registerShortcut('Elve ' + shortcut.id + (index ? ' ' + (index + 1) : ''),
                'Elve shell: ' + shortcut.id, combo,
                function() { callDBus(SERVICE, OBJ, IFACE, 'Hotkey', shortcut.id); });
        } catch (e) {}
    });
});
