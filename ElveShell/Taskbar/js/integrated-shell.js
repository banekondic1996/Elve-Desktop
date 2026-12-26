// integrated-shell.js
// Integrates compositor IPC with your taskbar shell

(function integratedShell() {
const createCompositorBackend = require('./compositor/compositor-backend');
const path = require('path');
const fs = require('fs');
const { spawn } = require('child_process');
// Windows edition (win/*.js, loaded by win/platform.js). null on every other platform.
const WIN = window.ELVE_WIN || null;
// Open a folder in the platform file manager.
window.openFolder = window.openFolder || function (dir) {
    try {
        if (WIN) return WIN.apps.openPath(dir);
        require('child_process').execFile('xdg-open', [dir], () => {});
        return true;
    } catch (_) { return false; }
};
const zlib = require('zlib');

console.log('[Shell] Initializing integrated shell...');

const labwcClient = createCompositorBackend();
window.__elveCompositor = labwcClient;
const barAppsElement  = document.getElementById('barAppsID');
const trayIconsElement = document.getElementById('trayIconsID');

const windowButtons = new Map();   // windowId → button element
const windowStates  = new Map();   // windowId → { minimized, focused, maximized, appId }
const trayRegistry  = new Map();   // trayId   → { name, icon, visible, onClick }
const appGroups     = new Map();   // appId → { pinnedButton, windowIds: Set, groupElement }

let desktopFileCache = {};
let lastFocusedWindowId = null;   // track the most recently focused window
let showingDesktop = false;
let desktopRestoreFocusId = null;
let desktopRestoreWindowIds = [];

window.cycleShellWindow = function(reverse = false) {
    const windows = labwcClient.getWindows().filter((win) => !isShellWindow(win) && !win.minimized);
    if (!windows.length) return false;
    const current = windows.findIndex((win) => win.id === lastFocusedWindowId);
    const offset = reverse ? -1 : 1;
    const next = windows[(current + offset + windows.length) % windows.length];
    exitShowDesktop();
    labwcClient.focusWindow(next.id);
    return true;
};

// ─── Persistence ─────────────────────────────────────────────────────────────
const dataDir     = nw.App.dataPath;
const pinnedFile  = path.join(dataDir, 'pinned_apps.json');
const trayVisFile = path.join(dataDir, 'tray_visibility.json');
const sortOrderFile = path.join(dataDir, 'taskbar_order.json');

function readJSON(file, def) {
    try { return JSON.parse(fs.readFileSync(file, 'utf8')); } catch(e) { return def; }
}
function writeJSON(file, obj) {
    try { fs.writeFileSync(file, JSON.stringify(obj, null, 2)); } catch(e) {}
}

// ─── StatusNotifierItem tray bridge ──────────────────────────────────────────
// The shell owns org.kde.StatusNotifierWatcher so applications such as
// Viber can register over the session bus. This is intentionally independent of
// the compositor backend: SNI is the tray protocol on both KWin and wlroots.
let statusNotifierBus = null;
let statusNotifierWatcher = null;
let pendingSniRegistrationSender = null;
const statusNotifierItems = new Map();
let notificationServer = null;
let notificationDnd = false;
let nextNotificationId = 1;
const notificationCards = new Map();
let notificationNameClaimed = false;
let notificationNameClaimPending = false;

function claimNotificationBusName() {
    if (!statusNotifierBus || notificationNameClaimed || notificationNameClaimPending) return;
    notificationNameClaimPending = true;
    statusNotifierBus.requestName('org.freedesktop.Notifications', 6).then(result => {
        notificationNameClaimPending = false;
        notificationNameClaimed = result === 1 || result === 4;
        if (notificationNameClaimed) console.log('[Notifications] Shell notification bubbles are ready');
        else console.warn('[Notifications] Could not own org.freedesktop.Notifications (result:', result, ')');
    }).catch(error => {
        notificationNameClaimPending = false;
        console.warn('[Notifications] D-Bus name unavailable:', error.message);
    });
}

function showNotificationBubble(id, appName, appIcon, summary, body, timeout) {
    if (notificationDnd) return;
    const host = document.getElementById('shellNotificationStack') || (() => {
        const element = document.createElement('div');
        element.id = 'shellNotificationStack';
        element.style.cssText = 'position:fixed;top:16px;left:16px;display:flex;flex-direction:column;gap:10px;width:min(360px,calc(100vw - 32px));z-index:2147483000;pointer-events:none';
        document.body.appendChild(element);
        return element;
    })();
    const replacedCard = notificationCards.get(id);
    if (replacedCard) {
        clearTimeout(replacedCard._expiry);
        replacedCard.remove();
    }
    const card = document.createElement('div');
    card.style.cssText = 'pointer-events:auto;display:flex;gap:10px;align-items:flex-start;padding:12px 14px;border-radius:12px;background:rgba(30,30,34,.97);border:1px solid rgba(255,255,255,.18);box-shadow:0 8px 28px rgba(0,0,0,.45);color:#fff;font:13px/1.4 sans-serif';
    if (appIcon) {
        const icon = document.createElement('img');
        icon.src = iconSrc(appIcon);
        icon.style.cssText = 'width:32px;height:32px;object-fit:contain;flex:0 0 32px';
        icon.onerror = () => icon.remove();
        card.appendChild(icon);
    }
    const content = document.createElement('div');
    content.style.cssText = 'min-width:0;flex:1';
    const source = document.createElement('div');
    source.textContent = appName || 'Notification';
    source.style.cssText = 'font-size:11px;color:rgba(255,255,255,.55);margin-bottom:3px';
    const title = document.createElement('div');
    title.textContent = summary || '';
    title.style.cssText = 'font-weight:600;overflow-wrap:anywhere';
    const message = document.createElement('div');
    message.textContent = String(body || '').replace(/<[^>]*>/g, ' ').replace(/\s+/g, ' ').trim();
    message.style.cssText = 'color:rgba(255,255,255,.82);overflow-wrap:anywhere;margin-top:3px';
    content.append(source, title);
    if (message.textContent) content.appendChild(message);
    card.appendChild(content);
    const close = document.createElement('button');
    close.textContent = '×';
    close.setAttribute('aria-label', 'Dismiss notification');
    close.style.cssText = 'border:0;background:transparent;color:rgba(255,255,255,.55);font-size:18px;cursor:pointer;padding:0 0 0 4px';
    close.onclick = () => closeNotificationBubble(id, 2);
    card.appendChild(close);
    host.appendChild(card);
    notificationCards.set(id, card);
    if (timeout > 0) card._expiry = setTimeout(() => closeNotificationBubble(id, 1), timeout);
}

function closeNotificationBubble(id, reason = 3) {
    const card = notificationCards.get(Number(id));
    if (!card) return;
    clearTimeout(card._expiry);
    card.remove();
    notificationCards.delete(Number(id));
    try { notificationServer?.NotificationClosed(Number(id), reason); } catch (_) {}
}

function startNotificationServer(dbus) {
    const { Interface } = dbus.interface;
    class Notifications extends Interface {
        Notify(appName, replacesId, appIcon, summary, body, actions, hints, expireTimeout) {
            const id = Number(replacesId) || nextNotificationId++;
            if (id >= nextNotificationId) nextNotificationId = id + 1;
            const timeout = Number(expireTimeout) < 0 ? 5000 : (Number(expireTimeout) === 0 ? 0 : Number(expireTimeout));
            showNotificationBubble(id, String(appName || ''), String(appIcon || ''), String(summary || ''), String(body || ''), timeout);
            return id;
        }
        CloseNotification(id) { closeNotificationBubble(id); }
        GetCapabilities() { return ['body', 'icon-static']; }
        GetServerInformation() { return ['Elve Desktop', 'Elve', '1.0', '1.2']; }
    }
    Notifications.configureMembers({ methods: {
        Notify: { inSignature: 'susssasa{sv}i', outSignature: 'u' },
        CloseNotification: { inSignature: 'u', outSignature: '' },
        GetCapabilities: { inSignature: '', outSignature: 'as' },
        GetServerInformation: { inSignature: '', outSignature: 'ssss' }
    }, signals: { NotificationClosed: { signature: 'uu' }, ActionInvoked: { signature: 'us' } }});
    notificationServer = new Notifications('org.freedesktop.Notifications');
    statusNotifierBus.export('/org/freedesktop/Notifications', notificationServer);
    // Mako was the old notification host. Stop it so this shell can own the
    // standard D-Bus notification name and draw its own bubbles.
    try {
        const stopper = spawn('pkill', ['-x', 'mako'], { stdio: 'ignore' });
        stopper.once('exit', claimNotificationBusName);
        stopper.once('error', claimNotificationBusName);
    } catch (_) { claimNotificationBusName(); }
}

function pngChunk(type, data) {
    const typeBuffer = Buffer.from(type);
    const body = Buffer.concat([typeBuffer, data]);
    let crc = 0xffffffff;
    for (const byte of body) {
        crc ^= byte;
        for (let i = 0; i < 8; i++) crc = (crc >>> 1) ^ (0xedb88320 & -(crc & 1));
    }
    const result = Buffer.alloc(12 + data.length);
    result.writeUInt32BE(data.length, 0);
    typeBuffer.copy(result, 4);
    data.copy(result, 8);
    result.writeUInt32BE((crc ^ 0xffffffff) >>> 0, data.length + 8);
    return result;
}

function iconPixmapToDataUrl(pixmap) {
    pixmap = dbusValue(pixmap);
    if (!Array.isArray(pixmap) || !pixmap.length) return null;
    const candidate = pixmap.slice().sort((a, b) => Number(b[0]) - Number(a[0]))[0];
    const width = Number(candidate[0]), height = Number(candidate[1]);
    if (!width || !height) return null;
    const source = Buffer.from(candidate[2] || []);
    if (source.length < width * height * 4) return null;
    const scanlines = Buffer.alloc((width * 4 + 1) * height);
    for (let y = 0; y < height; y++) {
        scanlines[y * (width * 4 + 1)] = 0;
        for (let x = 0; x < width; x++) {
            const si = (y * width + x) * 4;
            const di = y * (width * 4 + 1) + 1 + x * 4;
            // StatusNotifierItem pixmaps are ARGB32; PNG wants RGBA.
            scanlines[di] = source[si + 1];
            scanlines[di + 1] = source[si + 2];
            scanlines[di + 2] = source[si + 3];
            scanlines[di + 3] = source[si];
        }
    }
    const header = Buffer.alloc(13);
    header.writeUInt32BE(width, 0); header.writeUInt32BE(height, 4);
    header[8] = 8; header[9] = 6;
    return 'data:image/png;base64,' + Buffer.concat([
        Buffer.from('\x89PNG\r\n\x1a\n', 'binary'),
        pngChunk('IHDR', header), pngChunk('IDAT', zlib.deflateSync(scanlines)), pngChunk('IEND', Buffer.alloc(0))
    ]).toString('base64');
}

function dbusValue(value) {
    while (value && Object.prototype.hasOwnProperty.call(value, 'value')) value = value.value;
    return value;
}

// Some apps ship their tray icons in a private theme directory (IconThemePath).
function findInThemePath(root, name, depth = 4) {
    if (!root || !name) return null;
    if (String(name).startsWith('/')) return fs.existsSync(name) ? name : null;
    const walk = (dir, level) => {
        let entries;
        try { entries = fs.readdirSync(dir, { withFileTypes: true }); } catch (_) { return null; }
        for (const entry of entries) {
            if (entry.isFile() && (entry.name === `${name}.png` || entry.name === `${name}.svg`)) return path.join(dir, entry.name);
        }
        if (level <= 0) return null;
        for (const entry of entries) {
            if (!entry.isDirectory()) continue;
            const found = walk(path.join(dir, entry.name), level - 1);
            if (found) return found;
        }
        return null;
    };
    return walk(String(root), depth);
}

function removeStatusNotifierItem(id) {
    if (!statusNotifierItems.delete(id)) return;
    if (statusNotifierWatcher) statusNotifierWatcher.StatusNotifierItemUnregistered(id);
    renderTrayIcons();
}

async function refreshStatusNotifierItem(id) {
    const item = statusNotifierItems.get(id);
    if (!item || !statusNotifierBus) return;
    try {
        const object = await statusNotifierBus.getProxyObject(item.service, item.path);
        const props = object.getInterface('org.freedesktop.DBus.Properties');
        const [iconName, iconPixmap, title, themePath, sniId] = await Promise.all([
            props.Get('org.kde.StatusNotifierItem', 'IconName').catch(() => null),
            props.Get('org.kde.StatusNotifierItem', 'IconPixmap').catch(() => null),
            props.Get('org.kde.StatusNotifierItem', 'Title').catch(() => null),
            props.Get('org.kde.StatusNotifierItem', 'IconThemePath').catch(() => null),
            props.Get('org.kde.StatusNotifierItem', 'Id').catch(() => null)
        ]);
        // The bus name (":1.234") changes every launch; the item's Id / title is what stays the same.
        item.key = 'sni:' + String(dbusValue(sniId) || dbusValue(title) || item.service).toLowerCase();
        item.name = String(dbusValue(title) || item.service);
        const iconIdentity = String(dbusValue(iconName) || item.service || item.name);
        item.icon = findInThemePath(dbusValue(themePath), dbusValue(iconName))
            || iconPixmapToDataUrl(dbusValue(iconPixmap))
            || getIconForApp(iconIdentity);
        const sni = object.getInterface('org.kde.StatusNotifierItem');
        item.activate = () => sni.Activate(0, 0).catch(() => {});
        item.secondary = () => sni.SecondaryActivate(0, 0).catch(() => {});
        item.context = () => sni.ContextMenu(0, 0).catch(() => {});
        if (sni.on && !item.signalsBound) {
            item.signalsBound = true;
            sni.on('NewIcon', () => refreshStatusNotifierItem(id));
            sni.on('NewStatus', () => refreshStatusNotifierItem(id));
        }
    } catch (error) {
        console.warn('[Tray] Unable to read', item.service, error.message);
    }
    renderTrayIcons();
}

function addStatusNotifierItem(service, objectPath) {
    const id = `${service}${objectPath}`;
    if (statusNotifierItems.has(id)) return;
    statusNotifierItems.set(id, {
        id, service, path: objectPath, name: service, icon: getIconForApp(service), visible: true, signalsBound: false,
        // Ask the bus which process owns the item and terminate it ("Exit" in the tray menu).
        exit: async () => {
            try {
                const bus = await statusNotifierBus.getProxyObject('org.freedesktop.DBus', '/org/freedesktop/DBus');
                const pid = Number(await bus.getInterface('org.freedesktop.DBus').GetConnectionUnixProcessID(service));
                if (pid > 1 && pid !== process.pid) process.kill(pid, 'SIGTERM');
            } catch (error) {
                console.warn('[Tray] Could not exit', service, error.message);
            }
            setTimeout(() => removeStatusNotifierItem(id), 800);
        }
    });
    console.log('[Tray] Registered StatusNotifierItem:', service, objectPath);
    if (statusNotifierWatcher) statusNotifierWatcher.StatusNotifierItemRegistered(`${service}${objectPath}`);
    refreshStatusNotifierItem(id);
}

function splitItemId(entry) {
    const text = String(entry);
    const slash = text.indexOf('/');
    return slash < 0 ? [text, '/StatusNotifierItem'] : [text.slice(0, slash), text.slice(slash)];
}

async function attachToExistingWatcher() {
    const object = await statusNotifierBus.getProxyObject('org.kde.StatusNotifierWatcher', '/StatusNotifierWatcher');
    const watcher = object.getInterface('org.kde.StatusNotifierWatcher');
    const props = object.getInterface('org.freedesktop.DBus.Properties');
    watcher.on('StatusNotifierItemRegistered', (entry) => addStatusNotifierItem(...splitItemId(entry)));
    watcher.on('StatusNotifierItemUnregistered', (entry) => removeStatusNotifierItem(String(entry)));
    watcher.RegisterStatusNotifierHost('org.elve.Shell').catch(() => {});
    const existing = dbusValue(await props.Get('org.kde.StatusNotifierWatcher', 'RegisteredStatusNotifierItems').catch(() => null)) || [];
    existing.forEach(entry => addStatusNotifierItem(...splitItemId(entry)));
    console.log('[Tray] Attached to the existing StatusNotifierWatcher');
}

// org.elve.Shell.Trigger(id): lets compositor keybinds run shell actions (see elve-ctl).
function startElveService(dbus) {
    const { Interface } = dbus.interface;
    class ElveShell extends Interface {
        Trigger(id) { window.Shortcuts?.trigger(String(id), 'dbus'); }
    }
    ElveShell.configureMembers({ methods: { Trigger: { inSignature: 's', outSignature: '' } } });
    statusNotifierBus.requestName('org.elve.Shell', 4).then(() => {
        statusNotifierBus.export('/org/elve/Shell', new ElveShell('org.elve.Shell'));
    }).catch(error => console.warn('[Shell] org.elve.Shell unavailable:', error.message));
}

async function startStatusNotifierWatcher() {
    if (WIN) return;   // D-Bus tray / notification services are Linux-only
    let dbus;
    try { dbus = require('dbus-next'); } catch (_) { return; }
    try {
        statusNotifierBus = dbus.sessionBus();
        startNotificationServer(dbus);
        const { Interface, ACCESS_READ } = dbus.interface;
        class Watcher extends Interface {
            RegisterStatusNotifierItem(service) {
                const path = String(service).startsWith('/') ? String(service) : '/StatusNotifierItem';
                // dbus-next does not pass the Message into service methods. Its
                // low-level message event fires synchronously immediately before
                // dispatch, so capture the caller for the path-form API.
                const owner = String(service).startsWith('/')
                    ? (pendingSniRegistrationSender || String(service))
                    : String(service);
                addStatusNotifierItem(owner, path);
                pendingSniRegistrationSender = null;
            }
            RegisterStatusNotifierHost(service) { this.hostRegistered = true; }
            StatusNotifierItemRegistered(item) { return item; }
            StatusNotifierItemUnregistered(item) { return item; }
            get RegisteredStatusNotifierItems() { return Array.from(statusNotifierItems.values()).map(item => `${item.service}${item.path}`); }
            get IsStatusNotifierHostRegistered() { return true; }
        }
        Watcher.configureMembers({ methods: {
            RegisterStatusNotifierItem: { inSignature: 's', outSignature: '' },
            RegisterStatusNotifierHost: { inSignature: 's', outSignature: '' }
        }, signals: {
            StatusNotifierItemRegistered: { signature: 's' },
            StatusNotifierItemUnregistered: { signature: 's' }
        }, properties: {
            RegisteredStatusNotifierItems: { signature: 'as', access: ACCESS_READ },
            IsStatusNotifierHostRegistered: { signature: 'b', access: ACCESS_READ }
        }});
        startElveService(dbus);

        // The SNI specification uses the KDE names even on non-KDE desktops.
        // Under KDE Plasma another process already owns the watcher; then this
        // shell attaches to it as a tray host instead of replacing it.
        const reply = await statusNotifierBus.requestName('org.kde.StatusNotifierWatcher', 4 /* do not queue */);
        const ownsWatcher = reply === 1 || reply === 4;
        if (ownsWatcher) {
            statusNotifierBus.on('message', (message) => {
                if (message.type === 1 && message.path === '/StatusNotifierWatcher'
                    && message.interface === 'org.kde.StatusNotifierWatcher'
                    && message.member === 'RegisterStatusNotifierItem') {
                    pendingSniRegistrationSender = message.sender || null;
                }
            });
            statusNotifierWatcher = new Watcher('org.kde.StatusNotifierWatcher');
            statusNotifierBus.export('/StatusNotifierWatcher', statusNotifierWatcher);
        } else {
            await attachToExistingWatcher();
        }

        // Drop items whose owner left the bus.
        const busObject = await statusNotifierBus.getProxyObject('org.freedesktop.DBus', '/org/freedesktop/DBus');
        busObject.getInterface('org.freedesktop.DBus').on('NameOwnerChanged', (name, _old, owner) => {
            if (owner) return;
            for (const [id, item] of statusNotifierItems) if (item.service === name) removeStatusNotifierItem(id);
        });
        console.log('[Tray] StatusNotifierWatcher is ready');
    } catch (error) {
        console.warn('[Tray] StatusNotifierWatcher unavailable:', error.message);
        if (statusNotifierBus) { try { statusNotifierBus.disconnect(); } catch (_) {} statusNotifierBus = null; }
    }
}

pinnedApps = readJSON(pinnedFile,  []);
let trayVis    = readJSON(trayVisFile, {});
let taskbarOrder = readJSON(sortOrderFile, []);

const SHELL_WINDOW_KEYS = new Set([
    'top',
    'desk',
    'desktop',
    'elve',
    'elve desktop',
    'elve desktop1',
    'elve-desktop'
]);

function normalizeAppKey(raw) {
    if (!raw) return 'unknown';
    let key = String(raw).trim().toLowerCase();
    // Strip desktop-file field codes (%f, %F, %u, %U, etc.) before anything else
    key = key.replace(/%[a-zA-Z]/g, '').trim();
    key = key.split(' ')[0];
    key = key.split('/').pop();
    key = key.replace(/\.desktop$/i, '').replace(/\.sh$/i, '');
    key = key.replace(/^flatpak:/, '');
    key = key.replace(/^org\.(kde|gnome|freedesktop)\./, '');
    const parts = key.split('.');
    if (parts.length > 1) {
        key = parts[parts.length - 1];
    }
    return key || 'unknown';
}

function isShellWindow(window) {
    if (!window) return false;
    if (window.dock || window.desktopWindow || window.skipSwitcher) return true;
    const title = String(window.title || '').trim().toLowerCase();
    if (/^(?:top|desktop)(?:$|\s*[-—:]\s*)/.test(title)) return true;
    const candidates = [
        window.app_id,
        window.appId,
        window.title,
        window.class,
        window.role,
        window.resourceName,
        window.resourceClass,
        window.desktopFile,
        window.desktopFileName
    ];
    return candidates.some((value) => {
        const literal = String(value || '').trim().toLowerCase();
        if (['top', 'desktop', 'elve desktop', 'elve-desktop', 'elve-taskbar'].includes(literal)) return true;
        const key = normalizeAppKey(value);
        return SHELL_WINDOW_KEYS.has(key);
    });
}

function getPinnedIdentity(pinnedApp) {
    if (!pinnedApp) return '';
    return pinnedApp.desktopFile
        || pinnedApp.appId
        || (pinnedApp.exec ? pinnedApp.exec.split(' ')[0] : '')
        || pinnedApp.name
        || '';
}

function findPinnedIndexForApp(appId) {
    if (!appId) return -1;
    // Build a set of candidate keys: the full normalised key, plus the last
    // dot-segment so "org.kde.dolphin" and "dolphin" both match each other.
    const appKey    = normalizeAppKey(appId);
    const simpleKey = normalizeAppKey(String(appId).split('.').pop());

    return pinnedApps.findIndex((pinnedApp) => {
        const identity     = getPinnedIdentity(pinnedApp);
        const pinnedKey    = normalizeAppKey(identity);
        const pinnedSimple = normalizeAppKey(String(identity).split('.').pop());
        return pinnedKey === appKey
            || pinnedKey === simpleKey
            || pinnedSimple === appKey
            || pinnedSimple === simpleKey;
    });
}

function isPinnedApp(appId) {
    return findPinnedIndexForApp(appId) !== -1;
}

// ─── Resolve the canonical group ID for any window ────────────────────────────
// Tries every identity field the compositor sends, in priority order.
// If it matches a pinned entry, returns that entry's identity so running
// windows always merge into the same slot as the pinned button.
function resolveGroupId(window) {
    const candidates = [
        window.appId,
        window.app_id,
        window.desktopFile,
        window.class,
        window.resourceClass,
        window.resourceName,
    ].filter(Boolean);

    for (const candidate of candidates) {
        const idx = findPinnedIndexForApp(candidate);
        if (idx !== -1) {
            const pinned = pinnedApps[idx];
            return getPinnedIdentity(pinned) || normalizeAppKey(candidate);
        }
    }
    // Same application name -> same icon. An AppImage runs from /tmp/.mount_XXXX with a different
    // executable / class than the pinned launcher, but it still calls itself "Rakuten Viber".
    const names = windowNameKeys(window, true);
    const nameMatch = (a) => { for (const n of names) { if (a === n || (a.length >= 5 && n.length >= 5 && (a.includes(n) || n.includes(a)))) return true; } return false; };
    for (const pinned of pinnedApps) {
        const pn = [nameKey(pinned.name), nameKey(getPinnedIdentity(pinned))].filter(Boolean);
        if (pn.some(nameMatch)) return getPinnedIdentity(pinned) || candidates[0];
    }
    for (const [gid, group] of appGroups.entries()) {
        if (!group.windowIds.size || !group.names) continue;
        for (const gn of group.names) if (nameMatch(gn)) return gid;
    }
    // No pinned match — use the best available raw id
    return candidates[0] || 'unknown';
}

function nameKey(raw) { return String(raw || '').toLowerCase().replace(/\.desktop$/, '').replace(/[^a-z0-9]/g, ''); }
// Keys that name an application (not a document): class / app id / desktop-file name, plus the
// window title when `withTitle` is set (it is only ever compared against app names, never other titles).
function windowNameKeys(window, withTitle) {
    const raw = [window.appId, window.app_id, window.class, window.resourceClass, window.resourceName, window.desktopFile, window.appName];
    try {
        const info = desktopFileCache[window.appId] || desktopFileCache[window.app_id] || desktopFileCache[window.class];
        if (info && info.name) raw.push(info.name);
    } catch (_) {}
    if (withTitle) raw.push(window.title);
    return new Set(raw.map(nameKey).filter(k => k && k !== 'unknown' && k.length >= 3));
}

function savePinned()  { writeJSON(pinnedFile,   pinnedApps); }
function saveTrayVis() { writeJSON(trayVisFile,  trayVis);   }
function saveTaskbarOrder() { 
    // Save current order of buttons
    const order = Array.from(barAppsElement.children).map(el => {
        return el.dataset.taskbarOrderId || el.dataset.appId || el.dataset.windowId || el.dataset.pinnedId;
    }).filter(Boolean);
    taskbarOrder = order;
    writeJSON(sortOrderFile, order);
}

function applyTaskbarOrder() {
    if (!barAppsElement || !Array.isArray(taskbarOrder) || !taskbarOrder.length) return;
    const children = Array.from(barAppsElement.children);
    const used = new Set();
    const identity = (element) => element.dataset.taskbarOrderId || element.dataset.appId || element.dataset.windowId || element.dataset.pinnedId || '';
    const findForOrder = (wanted) => children.find((element, index) => {
        if (used.has(index)) return false;
        const actual = identity(element);
        return actual === String(wanted) || normalizeAppKey(actual) === normalizeAppKey(wanted);
    });
    const ordered = [];
    for (const wanted of taskbarOrder) {
        const element = findForOrder(wanted);
        if (!element) continue;
        used.add(children.indexOf(element));
        ordered.push(element);
    }
    // Older saved orders do not include the launcher, which is a static child
    // of barAppsElement. Keep it at its initial leading position until the user
    // next drags and saves the complete order.
    const launcher = children.find(element => element.id === 'appMenuButtonID');
    if (launcher && !ordered.includes(launcher)) {
        used.add(children.indexOf(launcher));
        ordered.unshift(launcher);
    }
    children.forEach((element, index) => {
        if (!used.has(index)) ordered.push(element);
    });
    ordered.forEach(element => barAppsElement.appendChild(element));
    centerAppMenuButton();
}

// The launcher always sits in the middle of the icons: n icons -> after ceil(n/2) of them
// (5 apps -> 3 before it, 6 apps -> 3 before it).
let _centerQueued = false;
function centerAppMenuButton() {
    const launcher = document.getElementById('appMenuButtonID');
    if (!launcher || launcher.parentElement !== barAppsElement) return;
    const kids = Array.from(barAppsElement.children);
    const others = kids.filter(el => el !== launcher && el.getClientRects().length > 0);
    const want = Math.ceil(others.length / 2);
    const before = kids.slice(0, kids.indexOf(launcher)).filter(el => others.includes(el)).length;
    if (before === want) return;
    const ref = others[want] || null;
    barAppsElement.insertBefore(launcher, ref);
}
function queueCenterAppMenu() {
    if (_centerQueued) return;
    _centerQueued = true;
    requestAnimationFrame(() => { _centerQueued = false; try { centerAppMenuButton(); } catch (_) {} });
}
new MutationObserver(queueCenterAppMenu).observe(barAppsElement, { childList: true });
window.addEventListener('load', queueCenterAppMenu);

// ─── Connect ──────────────────────────────────────────────────────────────────
// Claim the SNI watcher before the KWin backend can stop plasmashell. This
// lets existing tray applications register with this shell during startup.
startStatusNotifierWatcher().finally(() => labwcClient.connect());

labwcClient.on('connected', () => {
    console.log('[Shell] Connected to compositor backend:', labwcClient.name || 'unknown');
    claimNotificationBusName();
    scanDesktopFiles();
    renderPinnedApps();
    renderTrayIcons();
});

labwcClient.on('disconnected', () => {
    console.log('[Shell] Disconnected from compositor backend:', labwcClient.name || 'unknown');
});

labwcClient.on('window_list', (windows) => {
    refreshTaskbar(windows);
});

labwcClient.on('global_shortcut', (name) => {
    window.Shortcuts?.trigger(name, 'compositor');
});

labwcClient.on('window_created', (window) => {
    addWindowToTaskbar(window);
    applyTaskbarOrder();
    if (!isShellWindow(window)) {
        exitShowDesktop();
        setTimeout(() => {
            if (labwcClient.getWindows().some(win => win.id === window.id && !isShellWindow(win))) {
                labwcClient.focusWindow(window.id);
            }
        }, 120);
    }
});

function loadDesktopAccentColor() {
    try {
        const desktopConfig = JSON.parse(fs.readFileSync(path.join(process.env.HOME, '.config', 'elve', 'accent-color.json'), 'utf8'));
        const color = /^#[0-9a-f]{6}$/i.test(desktopConfig.accentColor || '') ? desktopConfig.accentColor : null;
        if (!color) return;
        document.documentElement.style.setProperty('--desktop-accent', color);
        document.documentElement.style.setProperty('--desktop-accent-soft', `${color}26`);
        localStorage.setItem('elveDesktopAccentColor', color);
    } catch (_) {}
}
loadDesktopAccentColor();
try { fs.watchFile(path.join(process.env.HOME, '.config', 'elve', 'accent-color.json'), { interval: 1500 }, loadDesktopAccentColor); } catch (_) {}

labwcClient.on('window_closed', (window) => {
    console.log('[Shell] Window closed:', window.id);
    // Wait a bit to ensure the window is fully gone
    setTimeout(() => {
        removeWindowFromTaskbar(window.id);
    }, 50);
});

labwcClient.on('unmapped', (window) => {
    console.log('[Shell] Window unmapped:', window.id);
    const state = windowStates.get(window.id);
    if (state) {
        state.minimized = true;
        state.focused = false;
        windowStates.set(window.id, state);
        applyButtonState(window.id);
    }
});

labwcClient.on('window_title_changed', (w) => updateWindowTitle(w.id, w.title));
labwcClient.on('title_changed',        (w) => updateWindowTitle(w.id, w.title));
// KDE/GNOME: keep the Desktop pinned below everything, also if a click or a new
// geometry (VM resize, display change) raised it. Not for labwc, whose client may toggle.
let desktopPinTimer = null;
function pinDesktopSoon(w) {
    if (!['kwin', 'mutter'].includes(labwcClient.name)) return;
    const key = normalizeAppKey(w && (w.app_id || w.appId || w.title || ''));
    if (!['desk', 'desktop', 'elve-desktop', 'elve desktop'].includes(key)) return;
    clearTimeout(desktopPinTimer);
    desktopPinTimer = setTimeout(sendDesktopToBottom, 60);
}
['window_created', 'window_focused', 'focused', 'window_state_changed', 'window_title_changed']
    .forEach(ev => labwcClient.on(ev, pinDesktopSoon));
labwcClient.on('window_focused',       (w) => updateActiveWindow(w.id));
labwcClient.on('focused',              (w) => updateActiveWindow(w.id));
labwcClient.on('window_state_changed', (w) => updateWindowState(w.id, w));

labwcClient.on('minimized', (w) => {
    const state = windowStates.get(w.id);
    if (state) {
        state.minimized = w.minimized !== undefined ? w.minimized : true;
        if (state.minimized) state.focused = false;
        windowStates.set(w.id, state);
        applyButtonState(w.id);
    }
});

labwcClient.on('maximized', (w) => {
    const state = windowStates.get(w.id);
    if (state) {
        state.minimized = false;
        state.maximized = w.maximized !== undefined ? w.maximized : true;
        windowStates.set(w.id, state);
        applyButtonState(w.id);
    }
});

labwcClient.on('moved', () => {});

// ─── Thumbnail shared state (INSTANT SWITCH) ──────────────────────────────────
let currentThumbId       = null;
let thumbHideTimer       = null;
let activeThumbContainer = null;

function showThumb(windowId, thumbContainer, thumbTitle, thumbPreview) {
    // INSTANT SWITCH: Immediately hide previous thumbnail without delay
    if (activeThumbContainer && activeThumbContainer !== thumbContainer) {
        activeThumbContainer.classList.add('hide');
    }
    
    // Clear any pending hide timer
    clearTimeout(thumbHideTimer);
    thumbHideTimer = null;

    currentThumbId       = windowId;
    activeThumbContainer = thumbContainer;

    const winData = labwcClient.windows.get(windowId);
    thumbTitle.textContent = (winData && winData.title) || windowId;
    thumbContainer.classList.remove('hide');
    
    // Show placeholder for now (implement thumbnail in labwc-ipc later)
    displayPlaceholder(thumbPreview, winData);
}

function scheduleHideThumb(thumbContainer) {
    thumbHideTimer = setTimeout(() => {
        thumbContainer.classList.add('hide');
        currentThumbId       = null;
        activeThumbContainer = null;
    }, 400);
}

// ─── Desktop file / icon scanning ────────────────────────────────────────────
function scanDesktopFiles() {
    if (WIN) {
        const load = (list) => { list.forEach(info => { desktopFileCache[info.id] = info; }); };
        load(WIN.apps.scan());
        WIN.apps.refresh((list) => { load(list); try { window.dispatchEvent(new Event('elve-apps-updated')); } catch (_) {} });
        console.log('[Shell] Cached', Object.keys(desktopFileCache).length, 'Windows apps');
        return;
    }
    const dirs = window.elveDesktopDirs ? window.elveDesktopDirs() : [
        '/usr/share/applications',
        '/usr/local/share/applications',
        path.join(process.env.HOME, '.local/share/applications')
    ];
    if (!window.__elveDesktopWatch && window.elveWatchDesktopDirs) {
        window.__elveDesktopWatch = true;
        window.elveWatchDesktopDirs(() => { scanDesktopFiles(); try { window.dispatchEvent(new Event('elve-apps-updated')); } catch (_) {} });
    }
    dirs.forEach(dir => {
        if (!fs.existsSync(dir)) return;
        try {
            fs.readdirSync(dir).forEach(f => {
                if (!f.endsWith('.desktop')) return;
                const info = parseDesktopFile(path.join(dir, f));
                if (info) desktopFileCache[info.id] = info;
            });
        } catch(e) {}
    });
    console.log('[Shell] Cached', Object.keys(desktopFileCache).length, 'desktop files');
}

function parseDesktopFile(filePath) {
    try {
        const info = {
            id: path.basename(filePath, '.desktop'),
            filePath,
            name: '',
            icon: '',
            exec: '',
            tryExec: '',
            startupWMClass: '',
            desktopEntry: '',
            terminal: false
        };
        let inEntry = false;
        for (let line of fs.readFileSync(filePath, 'utf8').split('\n')) {
            line = line.trim();
            if (line === '[Desktop Entry]')      { inEntry = true; continue; }
            if (line.startsWith('[') && inEntry) break;
            if (!inEntry) continue;
            if (line.startsWith('Name=') && !line.startsWith('Name[')) info.name = line.slice(5);
            else if (line.startsWith('Icon='))  info.icon = line.slice(5);
            else if (line.startsWith('Exec='))  info.exec = line.slice(5).trim();
            else if (line.startsWith('TryExec=')) info.tryExec = line.slice(8).trim();
            else if (line.startsWith('StartupWMClass=')) info.startupWMClass = line.slice(15).trim();
            else if (line.startsWith('X-GNOME-WMClass=')) info.startupWMClass = line.slice(16).trim();
            else if (line.startsWith('Terminal=')) info.terminal = line.slice(9).trim().toLowerCase() === 'true';
        }
        info.exec = cleanExecCommand(info.exec);
        info.tryExec = cleanExecCommand(info.tryExec);
        if (info.icon) { const p = findIconPath(info.icon); if (p) info.iconPath = p; }
        return info;
    } catch(e) { return null; }
}

function findIconPath(iconName) {
    if (!iconName) return null;
    if (iconName.startsWith('/')) {
        const absoluteCandidates = [iconName];
        if (!/\.(png|svg|xpm)$/i.test(iconName)) {
            absoluteCandidates.push(...['.png', '.svg', '.xpm'].map(ext => iconName + ext));
        }
        for (const candidate of absoluteCandidates) {
            if (fs.existsSync(candidate)) return candidate;
        }
    }
    const base = iconName.replace(/\.(png|svg|xpm)$/, '');
    const sizes = ['16','22','24','32','48','64','128','256','scalable','16x16','22x22','24x24','32x32','48x48','64x64','128x128','256x256'];
    const exts  = ['.png','.svg','.xpm'];
    const themes = [
        '/usr/share/icons/hicolor',
        '/usr/share/icons/breeze',
        '/usr/share/icons/breeze-dark',
        '/usr/share/icons/oxygen',
        '/usr/share/icons/Papirus',
        '/usr/share/icons/Papirus-Dark',
        '/usr/share/icons/gnome',
        '/usr/share/icons/Adwaita',
        '/usr/share/pixmaps',
        path.join(process.env.HOME, '.local/share/icons'),
        path.join(process.env.HOME, '.icons')
    ];
    
    // First try: exact match in pixmaps
    for (const ext of exts) { 
        const p = '/usr/share/pixmaps/' + base + ext; 
        if (fs.existsSync(p)) return p; 
    }
    
    for (const t of themes) {
        if (!fs.existsSync(t)) continue;

        // Icon themes use both hicolor's <size>/<category> layout and KDE's
        // <category>/<size> layout (for example breeze/apps/24/...).
        const directories = [t, path.join(t, 'apps'), path.join(t, 'applications')];
        sizes.forEach(size => {
            directories.push(path.join(t, size, 'apps'), path.join(t, size, 'applications'));
            directories.push(path.join(t, 'apps', size), path.join(t, 'applications', size));
        });
        directories.push(path.join(t, 'scalable', 'apps'), path.join(t, 'scalable', 'applications'));
        for (const directory of directories) {
            for (const ext of exts) {
                const p = path.join(directory, base + ext);
                if (fs.existsSync(p)) return p;
            }
        }
    }
    return null;
}

function getIconForApp(appId) {
    if (!appId) return '/icons/testWindow.png';
    if (desktopFileCache[appId]?.iconPath) return desktopFileCache[appId].iconPath;
    const simple = appId.split('.').pop();
    const lower  = appId.toLowerCase();
    const compact = lower.replace(/[^a-z0-9]/g, '');
    const executable = lower.split(/[\\/]/).pop().replace(/\.appimage$/i, '').replace(/[^a-z0-9]/g, '');
    for (const [id, info] of Object.entries(desktopFileCache)) {
        const identity = `${id} ${info.name || ''} ${info.exec || ''} ${info.tryExec || ''} ${info.startupWMClass || ''}`.toLowerCase();
        const identityCompact = identity.replace(/[^a-z0-9]/g, '');
        const wmClass = String(info.startupWMClass || '').toLowerCase().replace(/[^a-z0-9]/g, '');
        const execName = String(info.exec || info.tryExec || '').split(/[\\/\s]/).pop().replace(/\.appimage$/i, '').replace(/[^a-z0-9]/g, '');
        if ((id.toLowerCase().includes(lower) || lower.includes(id.toLowerCase()) ||
             simple.toLowerCase() === id.split('.').pop().toLowerCase() ||
             identityCompact.includes(compact) || compact.includes(id.toLowerCase().replace(/[^a-z0-9]/g, '')) ||
             (executable && (wmClass === executable || execName === executable || identityCompact.includes(executable)))) &&
            info.iconPath && fs.existsSync(info.iconPath))
            return info.iconPath;
    }
    for (const v of [appId, simple, appId.toLowerCase(), simple.toLowerCase(),
                     appId.replace('org.kde.',''), appId.replace('org.gnome.','')]) {
        const p = findIconPath(v); if (p) return p;
    }
    return '/icons/testWindow.png';
}

// Always use file:// for absolute paths
function iconSrc(p) {
    if (!p) return '/icons/testWindow.png';
    // '/icons/…' is the shell's own icon folder (served from the app root), not a system path.
    if (p.startsWith('/icons/')) return p;
    if (/^[A-Za-z]:[\\/]/.test(p)) return 'file:///' + p.replace(/\\/g, '/');   // Windows path
    return p.startsWith('/') ? 'file://' + p : p;
}

function cleanExecCommand(raw) {
    return String(raw || '')
        .replace(/%[a-zA-Z]/g, '')
        .replace(/\s+/g, ' ')
        .trim();
}

function shellQuote(value) {
    return `'${String(value || '').replace(/'/g, `'\\''`)}'`;
}

function findDesktopInfoForApp(app) {
    const candidates = [
        app?.desktopFile,
        app?.appId,
        app?.id,
        app?.name,
        app?.exec
    ].filter(Boolean);

    for (const candidate of candidates) {
        if (desktopFileCache[candidate]) return desktopFileCache[candidate];
        const normalized = normalizeAppKey(candidate);
        const match = Object.values(desktopFileCache).find((info) => {
            return normalizeAppKey(info.id) === normalized
                || normalizeAppKey(info.name) === normalized
                || normalizeAppKey(info.exec) === normalized
                || normalizeAppKey(info.tryExec) === normalized;
        });
        if (match) return match;
    }

    return null;
}

function isVSCodeDescriptor(app, desktopInfo) {
    const identity = [
        app?.desktopFile, app?.appId, app?.name, app?.exec,
        desktopInfo?.id, desktopInfo?.name, desktopInfo?.exec
    ].filter(Boolean).join(' ').toLowerCase();
    return /(^|[\s/_.-])(code|code-oss|vscode|vscodium|codium)(?=$|[\s/_.-])/.test(identity);
}

function buildLaunchCommand(app, desktopInfo, options = {}) {
    const execLine = cleanExecCommand(app?.exec || desktopInfo?.exec || '');
    const extraArgs = String(app?.args || '').trim();
    const tryExec = cleanExecCommand(desktopInfo?.tryExec || '');
    const terminal = Boolean(app?.terminal || desktopInfo?.terminal);

    let command = execLine || tryExec;
    if (!command) return null;
    if (extraArgs) command += ' ' + extraArgs;
    if (Array.isArray(options.files) && options.files.length) {
        command += ' ' + options.files.map(file => shellQuote(file)).join(' ');
    }
    if (options.newWindow && isVSCodeDescriptor(app, desktopInfo) && !/--new-window\b/.test(command)) {
        command += ' --new-window';
    }

    if (!terminal) {
        return command;
    }

    return [
        'if command -v x-terminal-emulator >/dev/null 2>&1; then',
        `  x-terminal-emulator -e /bin/sh -lc ${shellQuote(command)};`,
        'elif command -v konsole >/dev/null 2>&1; then',
        `  konsole -e /bin/sh -lc ${shellQuote(command)};`,
        'else',
        `  /bin/sh -lc ${shellQuote(command)};`,
        'fi'
    ].join(' ');
}

// Run a shell command fully detached with a sanitized environment (see
// window.cleanEnv). Electron apps such as VSCodium that die immediately with a
// sandbox error are retried once with --no-sandbox.
function launchDetachedCommand(command, allowRetry = true) {
    if (!command) return false;
    if (WIN) return WIN.launchCommand(command);
    try {
        const startedAt = Date.now();
        let stderrTail = '';
        const child = spawn('/bin/sh', ['-lc', command], {
            detached: true,
            stdio: ['ignore', 'ignore', 'pipe'],
            env: window.cleanEnv()
        });
        child.stderr.on('data', (chunk) => { stderrTail = (stderrTail + chunk).slice(-2000); });
        child.on('exit', (code) => {
            const quick = Date.now() - startedAt < 5000;
            if (code && quick) {
                console.warn(`[Shell] "${command}" exited with ${code}: ${stderrTail.trim().split('\n').pop()}`);
                if (allowRetry && /sandbox|SUID|setuid|zygote/i.test(stderrTail) && !/--no-sandbox/.test(command)) {
                    launchDetachedCommand(`${command} --no-sandbox`, false);
                }
            }
        });
        child.unref();
        return true;
    } catch (error) {
        console.error('[Shell] Detached launch error:', error.message);
        return false;
    }
}
window.launchShellCommand = (command) => launchDetachedCommand(command);

function launchAppDescriptor(app, options = {}) {
    if (!app) return;

    const appKey = normalizeAppKey(getPinnedIdentity(app));
    for (const [groupId, group] of appGroups) {
        if (normalizeAppKey(groupId) !== appKey || !group.windowIds.size) continue;
        const existingId = Array.from(group.windowIds)[0];
        if (labwcClient.getWindows().some(win => win.id === existingId)) {
            exitShowDesktop();
            labwcClient.focusWindow(existingId);
        }
        break;
    }

    if (WIN) {
        const info = app.customCommand ? null : findDesktopInfoForApp(app);
        if (info) { if (WIN.apps.launch(info, options.files)) return; }
        const cmd = app.customCommand || app.exec || '';
        if (cmd) launchDetachedCommand(cmd);
        return;
    }

    const desktopInfo = app.customCommand ? null : findDesktopInfoForApp(app);
    const desktopId = app.customCommand ? '' : String(app.desktopFile || app.appId || desktopInfo?.id || '').trim();
    const launchCommand = buildLaunchCommand(app, desktopInfo, options);

    // gtk-launch reuses VS Code's existing single-instance process. Use the
    // CLI for an explicit new-window request so VS Code receives its switch.
    if (options.newWindow && !app.customCommand && isVSCodeDescriptor(app, desktopInfo)) {
        if (!launchDetachedCommand(launchCommand)) {
            console.error('[Shell] New window error: unable to launch VS Code');
        }
        return;
    }

    if (desktopId && !(options.files && options.files.length)) {
        const cmd = `gtk-launch "${desktopId.replace(/"/g, '\\"')}"`;
        exec(cmd, { env: window.cleanEnv() }, (gtkErr) => {
            if (!gtkErr) return;
            if (!launchCommand) {
                console.error('[Shell] gtk-launch failed:', gtkErr.message);
                return;
            }
            if (!launchDetachedCommand(launchCommand)) {
                console.error('[Shell] Launch fallback error: unable to spawn launcher');
            }
        });
        return;
    }

    if (!launchCommand) return;
    if (!launchDetachedCommand(launchCommand)) {
        console.error('[Shell] Launch error: unable to spawn launcher');
    }
}

function requestAndRenderThumbnail(windowId, previewElement, winData) {
    displayPlaceholder(previewElement, winData);
    labwcClient.requestThumbnail(windowId, { width: 200, height: 120 })
        .then((thumbPath) => {
            if (!thumbPath || !previewElement.isConnected) {
                return;
            }
            const img = document.createElement('img');
            img.src = iconSrc(thumbPath) + '?t=' + Date.now();
            img.style.cssText = 'width:100%;height:100%;object-fit:cover;border-radius:4px';
            img.onerror = () => displayPlaceholder(previewElement, winData);
            previewElement.innerHTML = '';
            previewElement.appendChild(img);
        })
        .catch(() => {
            displayPlaceholder(previewElement, winData);
        });
}

function getLiveWindowState(windowId) {
    const cached = windowStates.get(windowId) || {};
    const live = labwcClient.windows.get(windowId) || {};

    return {
        minimized: live.minimized !== undefined ? Boolean(live.minimized) : Boolean(cached.minimized),
        focused: live.focused !== undefined ? Boolean(live.focused) : (Boolean(cached.focused) || lastFocusedWindowId === windowId),
        maximized: live.maximized !== undefined ? Boolean(live.maximized) : Boolean(cached.maximized),
        appId: cached.appId || live.appId || live.app_id || null
    };
}

function syncWindowState(windowId, patch = {}) {
    const prev = windowStates.get(windowId) || {};
    const next = Object.assign({}, prev, patch);
    windowStates.set(windowId, next);
    return next;
}

// ─── App Grouping Logic ───────────────────────────────────────────────────────
// ─── File drag over taskbar apps ──────────────────────────────────────────────
let dragHover = null;   // { appId, windowId, wasMinimized, at }
document.addEventListener('drop', () => { dragHover = null; }, true);
document.addEventListener('dragend', () => { dragHover = null; }, true);
function dragHoverFocus(appId, group, explicitWindowId) {
    const target = explicitWindowId || (group.windowIds.size === 1 ? Array.from(group.windowIds)[0] : null);
    if (dragHover && dragHover.windowId === target) return;
    if (dragHover && Date.now() - dragHover.at < 30000 && dragHover.wasMinimized) {
        labwcClient.minimizeWindow(dragHover.windowId);   // not chosen: back to how it was
    }
    dragHover = null;
    const windowId = target;
    if (!windowId) return;
    const live = getLiveWindowState(windowId);
    dragHover = { appId, windowId, wasMinimized: Boolean(live.minimized), at: Date.now() };
    exitShowDesktop();
    labwcClient.focusWindow(windowId);
}

function getOrCreateGroupElement(appId, iconPath) {
    const newKey = normalizeAppKey(appId);

    // ── 1. Return any existing group whose normalised key matches ─────────────
    for (const [existingId, group] of appGroups.entries()) {
        if (existingId === appId || normalizeAppKey(existingId) === newKey) {
            return group;
        }
    }

    // ── 2. Create a fresh group entry ─────────────────────────────────────────
    const group = { pinnedButton: null, windowIds: new Set(), groupElement: null };
    appGroups.set(appId, group);

    const groupEl = document.createElement('div');
    groupEl.className = 'taskbutton color darkMode app-group';
    groupEl.dataset.appId = appId;
    groupEl.style.cssText = 'cursor:pointer;position:relative';

    const img = document.createElement('img');
    img.src = iconSrc(iconPath || getIconForApp(appId));
    img.className = 'darkMode';
    img.style.cssText = 'height:100%;width:100%;object-fit:contain';
    img.onerror = () => { img.src = '/icons/testWindow.png'; };

    const indicator = document.createElement('div');
    indicator.className = 'window-count-indicator';
    indicator.style.cssText = 'position:absolute;bottom:2px;right:2px;background:rgba(59,130,246,0.9);color:white;font-size:9px;padding:1px 4px;border-radius:3px;display:none';

    groupEl.append(img, indicator);
    group.groupElement = groupEl;
    const groupLaunchInfo = findDesktopInfoForApp({ appId, desktopFile: appId });
    const groupLaunchDescriptor = {
        name: groupLaunchInfo?.name || appId,
        exec: groupLaunchInfo?.exec || appId,
        desktopFile: groupLaunchInfo?.id || '',
        appId: groupLaunchInfo?.id || appId,
        args: ''
    };
    groupEl.addEventListener('dragover', event => {
        if (event.dataTransfer?.types?.includes('Files')) {
            event.preventDefault();
            event.dataTransfer.dropEffect = 'copy';
        }
    });
    // Dragging files over a running app brings its window forward so the files can be dropped
    // into it. Moving on to another taskbar app puts the previous one back (minimized again if
    // it had been minimized; a window that was already visible stays as it was).
    groupEl.addEventListener('dragenter', event => {
        if (!event.dataTransfer?.types?.includes('Files')) return;
        clearTimeout(groupEl._dragTimer);
        clearTimeout(groupEl._dragHideTimer);
        if (group.windowIds.size > 1) {
            // Several windows: show their thumbnails so the files can be dragged onto one.
            document.querySelectorAll('.group-appThumb').forEach(t => { if (t.parentElement !== groupEl) t.classList.add('hide'); });
            groupEl.querySelector('.group-appThumb')?.classList.remove('hide');
        } else {
            groupEl._dragTimer = setTimeout(() => dragHoverFocus(appId, group), 250);
        }
    });
    groupEl.addEventListener('dragleave', event => {
        if (groupEl.contains(event.relatedTarget)) return;
        clearTimeout(groupEl._dragTimer);
        if (group.windowIds.size > 1) {
            clearTimeout(groupEl._dragHideTimer);
            groupEl._dragHideTimer = setTimeout(() => groupEl.querySelector('.group-appThumb')?.classList.add('hide'), 700);
        }
    });
    groupEl.addEventListener('drop', event => {
        clearTimeout(groupEl._dragTimer);
        dragHover = null;   // decided: keep this window
        event.preventDefault();
        const files = Array.from(event.dataTransfer?.files || []).map(file => file.path).filter(Boolean);
        if (files.length) launchAppDescriptor(groupLaunchDescriptor, { files });
    });

    // ── 3. Replace the matching pinned-button in-place, or append ─────────────
    let placed = false;
    for (const btn of Array.from(barAppsElement.querySelectorAll('.pinned-app-btn'))) {
        const btnKey = normalizeAppKey(btn.dataset.appId || '');
        if (btnKey === newKey || btnKey === normalizeAppKey(btn.dataset.appId || '')) {
            // More precise: check every pinned candidate
            const btnAppId = btn.dataset.appId || '';
            if (normalizeAppKey(btnAppId) === newKey) {
                barAppsElement.insertBefore(groupEl, btn);
                btn.remove();
                placed = true;
                break;
            }
        }
    }
    if (!placed) {
        barAppsElement.appendChild(groupEl);
    }

    return group;
}

function updateGroupIndicator(appId) {
    const group = appGroups.get(appId);
    if (!group || !group.groupElement) return;
    
    const count = group.windowIds.size;
    const indicator = group.groupElement.querySelector('.window-count-indicator');
    
    if (count > 1) {
        indicator.textContent = count;
        indicator.style.display = 'block';
    } else {
        indicator.style.display = 'none';
    }
}

function createGroupThumbnail(appId) {
    const group = appGroups.get(appId);
    if (!group || !group.groupElement) return;
    
    // Remove old thumbnail if exists
    // A rebuild (for example after closing one window) keeps the popup open.
    const oldThumb = group.groupElement.querySelector('.group-appThumb');
    const keepVisible = Boolean(oldThumb && !oldThumb.classList.contains('hide'));
    if (oldThumb) oldThumb.remove();
    
    const thumbContainer = document.createElement('div');
    thumbContainer.className = 'group-appThumb darkMode' + (keepVisible ? '' : ' hide');
    Object.assign(thumbContainer.style, {
        position:'absolute', bottom:'100%', left:'50%',
        transform:'translateX(-50%)', marginBottom:'10px',
        background:'#1e1e1e',
        border:'1px solid rgba(255,255,255,0.2)',
        borderRadius:'8px', padding:'8px',
        minWidth:'220px', maxWidth:'calc(100vw - 16px)', zIndex:'100000',
        display:'flex', flexDirection:'row', alignItems:'stretch', gap:'8px',
        maxHeight:'none', overflowX:'auto', overflowY:'hidden'
    });
    
    // Add all windows in this group
    group.windowIds.forEach(windowId => {
        const winData = labwcClient.windows.get(windowId);
        if (!winData) return;
        
        const winThumb = document.createElement('div');
        winThumb.className = 'win-thumb';
        // File drag: hovering a thumbnail brings that window forward.
        let thumbDragTimer = null;
        winThumb.addEventListener('dragenter', (event) => {
            if (!event.dataTransfer?.types?.includes('Files')) return;
            clearTimeout(thumbDragTimer);
            thumbDragTimer = setTimeout(() => dragHoverFocus(appId, group, windowId), 250);
        });
        winThumb.addEventListener('dragover', (event) => {
            if (event.dataTransfer?.types?.includes('Files')) { event.preventDefault(); event.dataTransfer.dropEffect = 'copy'; }
        });
        winThumb.addEventListener('dragleave', (event) => { if (!winThumb.contains(event.relatedTarget)) clearTimeout(thumbDragTimer); });
        winThumb.addEventListener('drop', () => { clearTimeout(thumbDragTimer); });
        winThumb.style.cssText = 'box-sizing:border-box;width:212px;padding:6px;margin:0;background:#2b2b2b;border-radius:6px;cursor:pointer;transition:background 0.15s;flex:0 0 212px;overflow:hidden';
        winThumb.onmouseenter = () => { winThumb.style.background = '#414141'; };
        winThumb.onmouseleave = () => { winThumb.style.background = '#2b2b2b'; };
        winThumb.onclick = (e) => {
            e.stopPropagation();
            exitShowDesktop();
            const freshState = getLiveWindowState(windowId);
            if (freshState.minimized) {
                labwcClient.focusWindow(windowId);
            } else if (freshState.focused || lastFocusedWindowId === windowId) {
                labwcClient.minimizeWindow(windowId);
            } else {
                labwcClient.focusWindow(windowId);
            }
            thumbContainer.classList.add('hide');
        };
        
        const header = document.createElement('div');
        header.style.cssText = 'display:flex;align-items:center;gap:6px;margin-bottom:6px';
        const title = document.createElement('div');
        title.className = 'win-thumb-title';
        title.style.cssText = 'color:white;font-size:11px;font-weight:500;flex:1;min-width:0;white-space:nowrap;overflow:hidden';
        // Long titles scroll back and forth instead of widening the thumbnail.
        const titleText = document.createElement('span');
        titleText.style.cssText = 'display:inline-block;white-space:nowrap';
        titleText.textContent = winData.title || 'Window';
        title.appendChild(titleText);
        if (typeof ResizeObserver === 'function') {
            new ResizeObserver(() => {
                const overflow = titleText.scrollWidth - title.clientWidth;
                if (title.clientWidth > 0 && overflow > 2) {
                    titleText.style.setProperty('--shift', `-${overflow + 4}px`);
                    titleText.style.animation = `thumbMarquee ${Math.max(3, overflow / 25 + 2)}s ease-in-out infinite alternate`;
                } else {
                    titleText.style.animation = '';
                }
            }).observe(title);
        }
        const closeButton = document.createElement('button');
        closeButton.type = 'button';
        closeButton.className = 'win-thumb-close';
        closeButton.title = 'Close window';
        closeButton.textContent = '×';
        closeButton.style.cssText = 'flex:0 0 auto;width:20px;height:20px;line-height:18px;padding:0;border:0;border-radius:50%;background:transparent;color:rgba(255,255,255,0.7);font-size:16px;cursor:pointer';
        closeButton.onmouseenter = () => { closeButton.style.background = '#c42b1c'; closeButton.style.color = 'white'; };
        closeButton.onmouseleave = () => { closeButton.style.background = 'transparent'; closeButton.style.color = 'rgba(255,255,255,0.7)'; };
        closeButton.onclick = (e) => {
            e.stopPropagation();
            labwcClient.closeWindow(windowId);
            winThumb.remove();
            if (!thumbContainer.querySelector('[data-window-id]')) thumbContainer.classList.add('hide');
        };
        header.append(title, closeButton);
        
        const preview = document.createElement('div');
        preview.className = 'win-thumb-preview';
        preview.dataset.windowId = String(windowId);
        Object.assign(preview.style, {
            width:'200px', height:'120px', flex:'0 0 auto',
            background:'#383838', borderRadius:'4px',
            display:'flex', alignItems:'center', justifyContent:'center',
            color:'rgba(255,255,255,0.3)', overflow:'hidden'
        });
        
        winThumb.append(header, preview);
        thumbContainer.appendChild(winThumb);
    });
    
    group.groupElement.appendChild(thumbContainer);
    
    let thumbnailRenderTimer = null;
    let thumbnailsRendered = false;
    const renderThumbnails = () => {
        if (thumbnailsRendered) return;
        thumbnailsRendered = true;
        group.windowIds.forEach(windowId => {
            const preview = Array.from(thumbContainer.querySelectorAll('[data-window-id]'))
                .find(candidate => candidate.dataset.windowId === String(windowId));
            const winData = labwcClient.windows.get(windowId);
            if (preview && winData) requestAndRenderThumbnail(windowId, preview, winData);
        });
    };
    const queueThumbnailRender = () => {
        clearTimeout(thumbnailRenderTimer);
        thumbnailRenderTimer = setTimeout(renderThumbnails, 500);
    };

    if (keepVisible) {
        activeThumbContainer = thumbContainer;
        queueThumbnailRender();
    }

    // Setup hover handlers. The half-second debounce avoids rebuilding and
    // requesting previews while the pointer is flying across taskbar groups.
    group.groupElement.onmouseenter = () => {
        clearTimeout(thumbHideTimer);
        document.querySelectorAll('.appThumb').forEach(thumb => thumb.classList.add('hide'));
        if (activeThumbContainer && activeThumbContainer !== thumbContainer) {
            activeThumbContainer.classList.add('hide');
        }
        activeThumbContainer = thumbContainer;
        thumbContainer.classList.remove('hide');
        queueThumbnailRender();
    };
    
    group.groupElement.onmouseleave = () => {
        scheduleHideThumb(thumbContainer);
    };
    
    thumbContainer.onmouseenter = () => { clearTimeout(thumbHideTimer); queueThumbnailRender(); };
    thumbContainer.onmouseleave = () => { scheduleHideThumb(thumbContainer); };
    
    // Click handler — always read state fresh, never close over a snapshot
    group.groupElement.onclick = (e) => {
        if (e.target.closest('.group-appThumb')) return;
        exitShowDesktop();

        if (group.windowIds.size === 1) {
            const windowId   = Array.from(group.windowIds)[0];
            const freshState = getLiveWindowState(windowId);

            if (freshState.minimized) {
                labwcClient.focusWindow(windowId);
            } else if (freshState.focused || lastFocusedWindowId === windowId) {
                labwcClient.minimizeWindow(windowId);
            } else {
                labwcClient.focusWindow(windowId);
            }
        } else {
            thumbContainer.classList.toggle('hide');
        }
    };
    
    // Context menu
    group.groupElement.oncontextmenu = (e) => {
        e.preventDefault();
        showGroupContextMenu(e, appId);
    };
}

// ─── Add window to taskbar (with grouping) ────────────────────────────────────
function addWindowToTaskbar(window) {
    if (isShellWindow(window)) return;
    if (windowButtons.has(window.id)) return;

    // Resolve the canonical group ID — tries every identity field,
    // matches against pinned entries, and returns a consistent key.
    const groupId = resolveGroupId(window);

    windowStates.set(window.id, {
        minimized: Boolean(window.minimized),
        focused: Boolean(window.focused),
        maximized: Boolean(window.maximized),
        appId: groupId
    });

    const iconIdentity = window.appId || window.app_id || window.class || window.resourceClass || window.title || groupId;
    const iconPath = window.iconPath || getIconForApp(iconIdentity);
    const group = getOrCreateGroupElement(groupId, iconPath);

    group.windowIds.add(window.id);
    windowButtons.set(window.id, group.groupElement);
    group.names = group.names || new Set();
    windowNameKeys(window, false).forEach(n => group.names.add(n));
    group.names.add(nameKey(groupId));
    const pinnedIdx = findPinnedIndexForApp(groupId);
    if (pinnedIdx !== -1 && pinnedApps[pinnedIdx].name) group.names.add(nameKey(pinnedApps[pinnedIdx].name));

    updateGroupIndicator(groupId);
    createGroupThumbnail(groupId);
    applyGroupState(groupId);
}

function displayPlaceholder(previewElement, winData) {
    previewElement.innerHTML = '';
    const placeholder = document.createElement('div');
    placeholder.style.cssText = 'width:100%;height:100%;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:8px;color:rgba(255,255,255,0.4);font-size:11px;padding:12px;text-align:center';
    
    const icon = document.createElement('div');
    icon.style.cssText = 'font-size:24px;opacity:0.5';
    icon.textContent = '🖼️';
    
    const text = document.createElement('div');
    text.textContent = 'Window preview';
    
    const info = document.createElement('div');
    info.style.cssText = 'font-size:9px;opacity:0.6;margin-top:4px';
    if (winData) {
        info.textContent = `${winData.width || 0}×${winData.height || 0}`;
    }
    
    placeholder.appendChild(icon);
    placeholder.appendChild(text);
    if (winData && winData.width) {
        placeholder.appendChild(info);
    }
    
    previewElement.appendChild(placeholder);
}

// ─── Remove / state ───────────────────────────────────────────────────────────
function removeWindowFromTaskbar(windowId) {
    const state = windowStates.get(windowId);
    if (!state) return;

    const appId = state.appId;
    const group = appGroups.get(appId);

    if (group) {
        group.windowIds.delete(windowId);

        if (group.windowIds.size === 0) {
            const pinnedIndex = findPinnedIndexForApp(appId);

            if (pinnedIndex !== -1) {
                // Convert the group element back into a pinned-button in-place,
                // so position is preserved and no duplicate is created.
                const pinnedApp = pinnedApps[pinnedIndex];
                const groupEl   = group.groupElement;

                if (groupEl && groupEl.parentNode) {
                    // Build a fresh pinned button and swap it in
                    const btn = _buildPinnedButton(pinnedApp, pinnedIndex);
                    groupEl.parentNode.insertBefore(btn, groupEl);
                    groupEl.remove();
                }
            } else if (group.groupElement) {
                group.groupElement.remove();
            }
            appGroups.delete(appId);
        } else {
            updateGroupIndicator(appId);
            createGroupThumbnail(appId);
            applyGroupState(appId);
        }
    }

    windowButtons.delete(windowId);
    windowStates.delete(windowId);
}

function updateWindowState(windowId, data) {
    const state = windowStates.get(windowId);
    if (!state) return;
    
    if (data.minimized !== undefined) state.minimized = data.minimized;
    if (data.maximized !== undefined) state.maximized = data.maximized;
    if (data.focused !== undefined) state.focused = data.focused;
    windowStates.set(windowId, state);
    
    if (state.appId) {
        applyGroupState(state.appId);
    }
}

function applyGroupState(appId) {
    const group = appGroups.get(appId);
    if (!group || !group.groupElement) return;
    
    let hasMinimized = false;
    let hasFocused = false;
    
    group.windowIds.forEach(winId => {
        const state = getLiveWindowState(winId);
        if (state) {
            if (state.minimized) hasMinimized = true;
            if (state.focused) hasFocused = true;
        }
    });
    
    // Visual state
    if (hasFocused) {
        group.groupElement.classList.add('active-window');
        group.groupElement.style.opacity = '1';
    } else {
        group.groupElement.classList.remove('active-window');
        group.groupElement.style.opacity = '1';
    }
}

function applyButtonState(windowId) {
    const state = windowStates.get(windowId);
    if (!state || !state.appId) return;
    applyGroupState(state.appId);
}

function updateWindowTitle(windowId, title) {
    // Titles are shown in thumbnails, which are regenerated on hover
    const state = windowStates.get(windowId);
    if (state && state.appId) {
        const group = appGroups.get(state.appId);
        if (group) {
            createGroupThumbnail(state.appId);
        }
    }
}

function updateActiveWindow(windowId) {
    const activeWindow = windowId && labwcClient.windows.get(windowId);
    if (activeWindow && !isShellWindow(activeWindow)) {
        lastFocusedWindowId = windowId;
        // Another application took focus: dismiss any open shell panel.
        window.dispatchEvent(new Event('shell-foreign-focus'));
    }
    windowStates.forEach((state, id) => {
        state.focused = (id === windowId);
        if (state.focused) {
            state.minimized = false;
        }
        windowStates.set(id, state);
        if (state.appId) {
            applyGroupState(state.appId);
        }
    });
}

function refreshTaskbar(windows) {
    const visibleWindows = (windows || []).filter((w) => !isShellWindow(w));

    // Remove all live group elements from the DOM before wiping state maps.
    appGroups.forEach(group => {
        if (group.groupElement && group.groupElement.parentNode) {
            group.groupElement.remove();
        }
    });

    windowButtons.clear();
    windowStates.clear();
    appGroups.clear();

    renderPinnedApps();
    visibleWindows.forEach(w => addWindowToTaskbar(w));
    applyTaskbarOrder();
}

// ─── Pinned apps ──────────────────────────────────────────────────────────────
// Build a pinned-button DOM node without inserting it (used by render + restore).
function _buildPinnedButton(app, pinnedIdx) {
    const btn = document.createElement('div');
    btn.className    = 'taskbutton color darkMode pinned-app-btn';
    btn.dataset.pinnedId = 'pin_' + pinnedIdx;
    // Use the normalised key as dataset.appId so getOrCreateGroupElement can always match it
    btn.dataset.appId    = normalizeAppKey(getPinnedIdentity(app));
    btn.style.cssText    = 'cursor:pointer;position:relative';

    const img = document.createElement('img');
    const requestedIcon = app.iconPath || app.icon || '';
    const desktopInfo = findDesktopInfoForApp(app);
    const resolvedIcon = (requestedIcon && (fs.existsSync(requestedIcon) || requestedIcon.startsWith('data:'))
        ? requestedIcon
        : findIconPath(requestedIcon))
        || desktopInfo?.iconPath
        || getIconForApp(getPinnedIdentity(app));
    img.src       = iconSrc(resolvedIcon);
    img.className = 'darkMode';
    img.style.cssText = 'height:100%;width:100%;object-fit:contain';
    img.title     = app.name || app.exec || '';
    img.onerror   = () => { img.src = '/icons/testWindow.png'; };

    btn.appendChild(img);
    btn.onclick = () => launchAppDescriptor(app);
    btn.addEventListener('dragover', event => {
        if (event.dataTransfer?.types?.includes('Files')) {
            event.preventDefault();
            event.dataTransfer.dropEffect = 'copy';
        }
    });
    btn.addEventListener('drop', event => {
        event.preventDefault();
        const files = Array.from(event.dataTransfer?.files || []).map(file => file.path).filter(Boolean);
        if (files.length) launchAppDescriptor(app, { files });
    });
    btn.oncontextmenu = (e) => { e.preventDefault(); showPinContextMenu(e, pinnedIdx); };
    return btn;
}

function renderPinnedApps() {
    // Remove stale placeholder buttons only — live group elements stay.
    barAppsElement.querySelectorAll('.pinned-app-btn').forEach(el => el.remove());

    pinnedApps.forEach((app, idx) => {
        const appKey = normalizeAppKey(getPinnedIdentity(app));

        // If a running group already occupies this slot, skip the placeholder.
        let liveGroup = null;
        for (const [gId, group] of appGroups.entries()) {
            if (normalizeAppKey(gId) === appKey && group.windowIds.size > 0) {
                liveGroup = group;
                break;
            }
        }
        if (liveGroup) return;

        const btn = _buildPinnedButton(app, idx);
        // Insert at ordinal position among all taskbar children.
        const children = Array.from(barAppsElement.children);
        barAppsElement.insertBefore(btn, children[idx] || null);
    });
}

// Backwards-compat shim — callers that passed (exec, idx) just re-render.
function createPinnedButton(_appIdOrExec, _pinnedIdx) {
    renderPinnedApps();
}

function resolvePinnedLocation(pinnedApp) {
    const path = require('path');
    const fs = require('fs');
    try {
        const key = normalizeAppKey(getPinnedIdentity(pinnedApp));
        const info = (pinnedApp.desktopFile && desktopFileCache[pinnedApp.desktopFile]) ||
            desktopFileCache[getPinnedIdentity(pinnedApp)] ||
            Object.values(desktopFileCache).find(d =>
                (d.id && normalizeAppKey(d.id) === key) ||
                (d.exec && normalizeAppKey(d.exec) === key));
        if (info && info.filePath && fs.existsSync(info.filePath)) return path.dirname(info.filePath);
        let bin = String((info && info.exec) || pinnedApp.exec || '').replace(/%[a-zA-Z]/g, '').trim().split(/\s+/)[0];
        if (!bin) return null;
        if (!path.isAbsolute(bin)) {
            const found = require('child_process').spawnSync(WIN ? 'where' : 'which', [bin], { encoding: 'utf8' }).stdout.trim().split(/\r?\n/)[0];
            if (!found) return null;
            bin = found;
        }
        try { bin = fs.realpathSync(bin); } catch (_) {}
        return fs.existsSync(bin) ? path.dirname(bin) : null;
    } catch (_) { return null; }
}

function showPinContextMenu(e, pinnedIdx) {
    removeExistingMenus();
    const menu = makeMenuEl(e.clientX, e.clientY - 160, e);
    const pinnedApp = pinnedApps[pinnedIdx];
    addMenuItem(menu, 'New window', () => {
        launchAppDescriptor(pinnedApp, { newWindow: true });
        menu.remove();
    });
    addMenuItem(menu, 'Edit pin…', () => { openEditPinDialog(pinnedIdx); menu.remove(); });
    addMenuItem(menu, 'Unpin',     () => { 
        pinnedApps.splice(pinnedIdx, 1); 
        savePinned(); 
        renderPinnedApps(); 
        menu.remove(); 
    });
    // Open file location: the .desktop file's folder, else the folder of the start-up binary.
    const location = resolvePinnedLocation(pinnedApp);
    if (location) {
        addMenuSep(menu);
        addMenuItem(menu, 'Open file location', () => {
            window.openFolder(location);
            menu.remove();
        });
    }
    document.body.appendChild(menu);
    delayedOutsideClose(menu);
}

function showGroupContextMenu(e, appId) {
    removeExistingMenus();
    const menu = makeMenuEl(e.clientX, e.clientY - 170, e);
    
    const group = appGroups.get(appId);
    if (!group) return;
    
    // Add menu items for each window
    group.windowIds.forEach(windowId => {
        const winData = labwcClient.windows.get(windowId);
        if (winData) {
            addMenuItem(menu, `${winData.title || 'Window'}`, () => {
                exitShowDesktop();
                labwcClient.focusWindow(windowId);
                menu.remove();
            });
        }
    });
    
    addMenuSep(menu);

    // Launch a fresh instance from the same desktop entry as the running app.
    const firstWinId = Array.from(group.windowIds)[0];
    const firstWin = firstWinId ? labwcClient.windows.get(firstWinId) : null;
    const launchInfo = findDesktopInfoForApp(Object.assign({}, firstWin || {}, {
        appId,
        desktopFile: firstWin?.desktopFile || appId
    }));
    const newWindowDescriptor = {
        name: launchInfo?.name || firstWin?.title || appId,
        desktopFile: launchInfo?.id || firstWin?.desktopFile || '',
        appId: launchInfo?.id || firstWin?.appId || appId,
        exec: launchInfo?.exec || firstWin?.exec || appId,
        args: ''
    };
    addMenuItem(menu, 'New window', () => {
        exitShowDesktop();
        launchAppDescriptor(newWindowDescriptor, { newWindow: true });
        menu.remove();
    });
    
    // Pin/Unpin
    const isPinned = isPinnedApp(appId);
    
    if (!isPinned) {
        addMenuItem(menu, 'Pin to taskbar', () => {
            const iconPath = getIconForApp(appId);
            const firstWinId = Array.from(group.windowIds)[0];
            const winData    = labwcClient.windows.get(firstWinId);

            // Search desktopFileCache with multiple candidate keys
            const searchKeys = [appId, normalizeAppKey(appId)];
            if (winData) {
                [winData.appId, winData.app_id, winData.class, winData.iconName].forEach(v => {
                    if (v) { searchKeys.push(v); searchKeys.push(normalizeAppKey(v)); }
                });
            }
            let desktopInfo = null;
            for (const key of searchKeys) {
                if (desktopFileCache[key]) { desktopInfo = desktopFileCache[key]; break; }
                const found = Object.values(desktopFileCache).find(d =>
                    normalizeAppKey(d.id) === normalizeAppKey(key) ||
                    normalizeAppKey(d.exec) === normalizeAppKey(key)
                );
                if (found) { desktopInfo = found; break; }
            }

            const cleanExec = desktopInfo
                ? desktopInfo.exec.replace(/%[a-zA-Z]/g, '').trim()
                : appId;

            pinnedApps.push({
                name      : desktopInfo?.name || winData?.title || appId,
                exec      : cleanExec,
                args      : '',
                iconPath,
                icon      : iconPath,
                desktopFile: desktopInfo?.id || '',
                appId     : desktopInfo?.id || appId,
            });
            savePinned();
            renderPinnedApps();
            menu.remove();
        });
    } else {
        addMenuItem(menu, 'Unpin from taskbar', () => {
            const targetKey = normalizeAppKey(appId);
            pinnedApps = pinnedApps.filter((p) =>
                normalizeAppKey(getPinnedIdentity(p)) !== targetKey
            );
            savePinned(); 
            renderPinnedApps(); 
            menu.remove();
        });
    }
    
    // ── Open file location ─────────────────────────────────────────────────
    // Prefer the .desktop file's directory; fall back to the running binary.
    const desktopInfo = desktopFileCache[appId] ||
        Object.values(desktopFileCache).find(d =>
            (d.exec && normalizeAppKey(d.exec) === normalizeAppKey(appId)) ||
            (d.id   && normalizeAppKey(d.id)   === normalizeAppKey(appId))
        );

    if (desktopInfo && desktopInfo.exec) {
        const cleanExec = (desktopInfo.exec || '').replace(/%[a-zA-Z]/g, '').trim();
        const execBin   = cleanExec.split(' ')[0];
        addMenuSep(menu);
        addMenuItem(menu, 'Open file location', () => {
            const dir = desktopInfo.filePath
                ? require('path').dirname(desktopInfo.filePath)
                : require('path').dirname(execBin);
            window.openFolder(dir);
            menu.remove();
        });
    } else {
        // Try /proc/<pid>/exe symlink for running windows
        const firstWinId = Array.from(group.windowIds)[0];
        const winData    = firstWinId ? labwcClient.windows.get(firstWinId) : null;
        if (winData && winData.pid) {
            try {
                const exePath = WIN ? winData.exe : require('fs').readlinkSync(`/proc/${winData.pid}/exe`);
                if (!exePath) throw new Error('unknown executable');
                const dir     = require('path').dirname(exePath);
                addMenuSep(menu);
                addMenuItem(menu, 'Open file location', () => {
                    window.openFolder(dir);
                    menu.remove();
                });
            } catch (_) {}
        }
    }


    addMenuSep(menu);
    // Close all
    addMenuItem(menu, 'Close all', () => { 
        group.windowIds.forEach(winId => labwcClient.closeWindow(winId));
        menu.remove(); 
    }, '#ff6b6b');

    document.body.appendChild(menu);
    delayedOutsideClose(menu);
}

// ─── Edit pin dialog ──────────────────────────────────────────────────────────
function openEditPinDialog(idx) {
    removeExistingMenus();
    const app = pinnedApps[idx] || {};

    const overlay = document.createElement('div');
    overlay.id = 'editPinOverlay';
    overlay.style.cssText = 'position:fixed;inset:0;z-index:200000;display:flex;align-items:center;justify-content:center;background:rgba(0,0,0,0.45)';

    const dlg = document.createElement('div');
    dlg.style.cssText = 'background:rgba(30,30,35,0.98);border:1px solid rgba(255,255,255,0.15);border-radius:12px;padding:22px;width:340px;color:white;font:14px/1.5 sans-serif;box-sizing:border-box';
    dlg.innerHTML = `
        <div style="font-weight:600;margin-bottom:16px;font-size:15px">Edit Pinned App</div>
        ${dlgField('Name',      'epName', app.name    ||'')}
        ${dlgField('Startup binary or command', 'epExec', app.exec ||'')}
        ${dlgField('Arguments', 'epArgs', app.args    ||'')}
        <div style="margin-bottom:10px">
            <div style="font-size:10px;text-transform:uppercase;letter-spacing:.06em;color:rgba(255,255,255,.45);margin-bottom:4px">Choose startup binary</div>
            <button id="epChooseExec" type="button" style="${dlgBtn('#444')}">Browse…</button>
        </div>
        <div style="margin-bottom:10px">
            <div style="font-size:10px;text-transform:uppercase;letter-spacing:.06em;color:rgba(255,255,255,.45);margin-bottom:4px">Choose icon</div>
            <button id="epChooseIcon" type="button" style="${dlgBtn('#444')}">Browse…</button>
        </div>
        <input id="epExecPicker" type="file" style="display:none">
        <input id="epIconPicker" type="file" accept="image/*,.svg,.xpm" style="display:none">
        <div style="display:flex;gap:8px;justify-content:flex-end;margin-top:16px">
            <button id="epCancel" style="${dlgBtn('#555')}">Cancel</button>
            <button id="epSave"   style="${dlgBtn('#7b4ccc')}">Save</button>
        </div>`;

    overlay.appendChild(dlg);
    document.body.appendChild(overlay);

    overlay.querySelector('#epCancel').onclick = () => overlay.remove();
    const openPinPicker = picker => {
        let restored = false;
        const restoreDialog = () => {
            if (restored) return;
            restored = true;
            overlay.style.display = 'flex';
            window.removeEventListener('focus', restoreAfterPicker);
        };
        const restoreAfterPicker = () => setTimeout(restoreDialog, 80);
        picker.addEventListener('change', restoreDialog, { once: true });
        picker.addEventListener('cancel', restoreDialog, { once: true });
        window.addEventListener('focus', restoreAfterPicker, { once: true });
        picker.click();
    };
    overlay.querySelector('#epChooseExec').onclick = () => openPinPicker(overlay.querySelector('#epExecPicker'));
    overlay.querySelector('#epChooseIcon').onclick = () => openPinPicker(overlay.querySelector('#epIconPicker'));
    overlay.querySelector('#epExecPicker').onchange = event => {
        const selected = event.target.files && event.target.files[0];
        if (selected?.path) overlay.querySelector('#epExec').value = selected.path;
    };
    overlay.querySelector('#epIconPicker').onchange = event => {
        const selected = event.target.files && event.target.files[0];
        if (selected?.path) overlay.dataset.iconPath = selected.path;
    };
    overlay.querySelector('#epSave').onclick = () => {
        const iconVal = overlay.dataset.iconPath || app.iconPath || app.icon || '';
        pinnedApps[idx] = {
            name:     overlay.querySelector('#epName').value.trim(),
            exec:     overlay.querySelector('#epExec').value.trim(),
            args:     overlay.querySelector('#epArgs').value.trim(),
            iconPath: iconVal,
            icon:     iconVal,
            desktopFile: '',
            appId: '',
            customCommand: true
        };
        savePinned();
        renderPinnedApps();
        overlay.remove();
    };
}

function dlgField(label, id, val) {
    return `<div style="margin-bottom:10px">
        <div style="font-size:10px;text-transform:uppercase;letter-spacing:.06em;color:rgba(255,255,255,.45);margin-bottom:4px">${label}</div>
        <input id="${id}" value="${String(val).replace(/"/g,'&quot;')}" style="width:100%;padding:7px 9px;background:rgba(255,255,255,.07);border:1px solid rgba(255,255,255,.12);border-radius:6px;color:white;font-size:12.5px;outline:none;box-sizing:border-box">
    </div>`;
}
function dlgBtn(bg) { return `padding:7px 18px;background:${bg};border:none;border-radius:6px;color:white;cursor:pointer;font-size:12.5px`; }

// ─── Menu helpers ─────────────────────────────────────────────────────────────
function makeMenuEl(x, y, anchorEvent) {
    const menu = document.createElement('div');
    menu.className = 'shell-ctx-menu';
    Object.assign(menu.style, {
        position:'fixed', left:x+'px', top:Math.max(10, y)+'px',
        background:'rgba(28,28,32,0.97)',
        border:'1px solid rgba(255,255,255,0.14)',
        borderRadius:'8px', padding:'4px 0',
        zIndex:'200000', minWidth:'165px',
        boxShadow:'0 8px 28px rgba(0,0,0,0.55)',
        backdropFilter:'blur(16px)'
    });
    // Placed once the caller has appended it (its size is unknown until then).
    queueMicrotask(() => { if (menu.isConnected) window.Panels.place(menu, anchorEvent, { align: 'start', gap: 6 }); });
    return menu;
}
function addMenuItem(menu, label, action, color) {
    const item = document.createElement('div');
    item.textContent = label;
    Object.assign(item.style, { padding:'9px 18px', color: color||'white', cursor:'pointer', fontSize:'13px', transition:'background .1s' });
    item.onmouseenter = () => { item.style.background = 'rgba(255,255,255,0.09)'; };
    item.onmouseleave = () => { item.style.background = ''; };
    item.onclick = (event) => {
        action(event);
        // Menu actions commonly remove the element themselves. Run the same
        // cleanup path so outside-click listeners never survive a selection.
        if (!menu.isConnected && typeof menu._closeMenu === 'function') menu._closeMenu();
    };
    menu.appendChild(item);
}
function addMenuSep(menu) {
    const s = document.createElement('div');
    s.style.cssText = 'height:1px;background:rgba(255,255,255,0.09);margin:3px 0';
    menu.appendChild(s);
}
function removeExistingMenus() {
    document.querySelectorAll('.shell-ctx-menu').forEach((menu) => {
        if (typeof menu._closeMenu === 'function') menu._closeMenu();
        else menu.remove();
    });
    document.getElementById('editPinOverlay')?.remove();
}
function delayedOutsideClose(menu) {
    let listening = false;
    const close = () => {
        menu.remove();
        if (listening) {
            document.removeEventListener('pointerdown', onOutside, true);
            document.removeEventListener('click', onOutside, true);
            listening = false;
        }
    };
    const onOutside = (ev) => {
        if (!menu.contains(ev.target)) close();
    };
    menu._closeMenu = close;
    setTimeout(() => {
        if (!menu.isConnected) return;
        listening = true;
        document.addEventListener('pointerdown', onOutside, true);
        document.addEventListener('click', onOutside, true);
    }, 0);
}

// The taskbar is click-through outside its hit regions, so an outside click
// may focus the application underneath without producing a DOM click here.
// Losing shell focus is the corresponding reliable dismissal signal.
window.addEventListener('blur', () => {
    // Menus close on blur; the edit-pin dialog must not (its file picker steals focus).
    document.querySelectorAll('.shell-ctx-menu').forEach((menu) => {
        if (typeof menu._closeMenu === 'function') menu._closeMenu(); else menu.remove();
    });
});

// ─── Tray ─────────────────────────────────────────────────────────────────────
// #trayIconsID shows the visible icons followed by a chevron. The chevron opens a
// small popup above it with the hidden icons. Right-click an icon to hide it
// or bring it back.
window.registerTrayIcon = function(id, name, iconAbsPath, onClick) {
    trayRegistry.set(id, { id, name, icon: iconAbsPath, onClick });
    renderTrayIcons();
};
window.unregisterTrayIcon = function(id) {
    trayRegistry.delete(id);
    renderTrayIcons();
};

const CHEVRON_SVG = '<svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M6 15l6-6 6 6"/></svg>';
let trayOverflowEl = null;
let trayOverflowOpen = false;
let trayChevron = null;

function allTrayItems() {
    return [internetItem, ...statusNotifierItems.values(), ...trayRegistry.values()];
}
const trayKey = (item) => item.key || item.id;
const isTrayHidden = (item) => trayVis[trayKey(item)] === false;

function setTrayHidden(item, hidden) {
    if (hidden) trayVis[trayKey(item)] = false; else delete trayVis[trayKey(item)];
    saveTrayVis();
    renderTrayIcons();
}

function buildTrayButton(item) {
    const button = document.createElement('button');
    button.className = 'sni-tray-icon';
    button.title = item.name || item.service || '';
    button.addEventListener('click', () => {
        if (trayOverflowOpen) window.Panels.close('trayOverflowID');
        item.activate?.();
        item.onClick?.();
    });
    button.addEventListener('auxclick', (event) => { if (event.button === 1) item.secondary?.(); });
    button.addEventListener('contextmenu', (event) => {
        event.preventDefault();
        removeExistingMenus();
        const menu = makeMenuEl(event.clientX, event.clientY, event);
        if (item.exit) addMenuItem(menu, 'Exit', () => item.exit());
        addMenuItem(menu, isTrayHidden(item) ? 'Show in taskbar' : 'Hide in overflow', () => setTrayHidden(item, !isTrayHidden(item)));
        document.body.appendChild(menu);
        delayedOutsideClose(menu);
    });
    if (item.label) {
        // Text/emoji item (the internet indicator) instead of an icon image.
        button.classList.add('internet-indicator');
        button.textContent = item.label;
        if (item.online === false) {
            const bad = document.createElement('span');
            bad.className = 'net-bad';
            bad.textContent = '!';
            button.appendChild(bad);
        }
        return button;
    }
    const image = document.createElement('img');
    image.alt = item.name || '';
    image.src = iconSrc(item.icon || '/icons/testWindow.png');
    image.onerror = () => { image.src = '/icons/testWindow.png'; };
    button.appendChild(image);
    return button;
}

function ensureTrayOverflow() {
    if (trayOverflowEl) return trayOverflowEl;
    trayOverflowEl = document.createElement('div');
    trayOverflowEl.id = 'trayOverflowID';
    trayOverflowEl.className = 'hide';
    document.body.appendChild(trayOverflowEl);
    window.Panels.register('trayOverflowID', {
        el: trayOverflowEl,
        isOpen: () => trayOverflowOpen,
        close: () => { trayOverflowOpen = false; trayOverflowEl.classList.add('hide'); trayChevron?.classList.remove('open'); }
    });
    return trayOverflowEl;
}

function renderTrayOverflow() {
    if (!trayOverflowEl) return;
    trayOverflowEl.innerHTML = '';
    const hidden = allTrayItems().filter(isTrayHidden);
    if (!hidden.length) {
        const empty = document.createElement('div');
        empty.className = 'tray-overflow-empty';
        empty.textContent = 'No hidden icons';
        trayOverflowEl.appendChild(empty);
        return;
    }
    hidden.forEach(item => trayOverflowEl.appendChild(buildTrayButton(item)));
}

function toggleTrayOverflow(event) {
    const el = ensureTrayOverflow();
    if (trayOverflowOpen) { window.Panels.close('trayOverflowID'); return; }
    window.Panels.markOpened('trayOverflowID', trayChevron);
    renderTrayOverflow();
    trayOverflowOpen = true;
    el.classList.remove('hide');
    window.Panels.place(el, { currentTarget: trayChevron }, { gap: 8 });
    trayChevron.classList.add('open');
}

// ─── Internet indicator ───────────────────────────────────────────────────────
// A tray item like any other (right-click: "Hide in overflow"). 🌐 = internet reachable,
// 🌐 with a red "!" = not. Checked three ways so a change shows up within about a second:
//   1. NetworkManager events (`nmcli monitor`): link up/down, Wi-Fi join/leave, VPN ...
//   2. a TCP connect to 1.1.1.1:53 / 8.8.8.8:53 (no process spawn, 1.5 s timeout)
//   3. a timer: every 20 s while online, every 4 s while offline (to notice recovery quickly)
const internetItem = {
    id: 'elve-internet',
    name: 'Internet',
    label: '🌐',
    online: null,
    onClick: () => checkInternet(),
};
let internetTimer = null;
let internetChecking = false;
function tcpReachable(host, port, timeoutMs) {
    return new Promise((resolve) => {
        const socket = require('net').connect({ host, port });
        const done = (ok) => { socket.destroy(); resolve(ok); };
        socket.setTimeout(timeoutMs, () => done(false));
        socket.once('connect', () => done(true));
        socket.once('error', () => done(false));
    });
}
async function checkInternet() {
    if (internetChecking) return;
    internetChecking = true;
    clearTimeout(internetTimer);
    const results = await Promise.all([tcpReachable('1.1.1.1', 53, 1500), tcpReachable('8.8.8.8', 53, 1500)]);
    internetChecking = false;
    const online = results.some(Boolean);
    if (online !== internetItem.online) {
        internetItem.online = online;
        internetItem.name = online ? 'Internet: connected' : 'No internet connection';
        renderTrayIcons();
    }
    internetTimer = setTimeout(checkInternet, online ? 20000 : 4000);
}
let internetEventTimer = null;
function onNetworkEvent() {
    clearTimeout(internetEventTimer);
    internetEventTimer = setTimeout(checkInternet, 400);   // let the new route settle
}
function watchNetworkEvents() {
    if (WIN) return;   // nmcli does not exist on Windows; checkInternet() polling is enough
    try {
        const monitor = spawn('nmcli', ['monitor'], { stdio: ['ignore', 'pipe', 'ignore'] });
        monitor.stdout.on('data', onNetworkEvent);
        monitor.on('error', () => {});
        monitor.on('exit', () => setTimeout(watchNetworkEvents, 10000));
        window.addEventListener('beforeunload', () => { try { monitor.kill(); } catch (_) {} });
    } catch (_) {}
}
checkInternet();
watchNetworkEvents();

function renderTrayIcons() {
    if (!trayIconsElement) return;
    trayIconsElement.innerHTML = '';
    allTrayItems().filter(item => !isTrayHidden(item)).forEach(item => trayIconsElement.appendChild(buildTrayButton(item)));

    trayChevron = document.createElement('button');
    trayChevron.className = 'sni-tray-icon tray-chevron darkMode' + (trayOverflowOpen ? ' open' : '');
    trayChevron.title = 'Hidden icons';
    trayChevron.innerHTML = CHEVRON_SVG;
    trayChevron.addEventListener('click', toggleTrayOverflow);
    trayIconsElement.appendChild(trayChevron);
    if (trayOverflowOpen) renderTrayOverflow();
}
renderTrayIcons();

// ─── Sortable.js integration ─────────────────────────────────────────────────
if (typeof Sortable !== 'undefined') {
    new Sortable(barAppsElement, {
        // JS-driven dragging: native HTML5 drag-and-drop swallows the first click on Wayland/GNOME.
        filter: '#appMenuButtonID',   // the launcher is always centred, not draggable
        forceFallback: true,
        fallbackTolerance: 4,
        animation: 200,
        ghostClass: 'blue-background-class',
        onEnd: function() {
            setTimeout(saveTaskbarOrder, 0);
        }
    });
}

function getDesktopWindow() {
    return labwcClient.getWindows().find((win) => {
        const candidates = [win.appId, win.app_id, win.class, win.title].filter(Boolean);
        return candidates.some((value) => {
            const key = normalizeAppKey(value);
            return key === 'desk' || key === 'desktop' || key === 'elve-desktop' || key === 'elve desktop';
        });
    });
}

function sendDesktopToBottom() {
    const desktop = getDesktopWindow();
    if (!desktop) return false;
    if (typeof labwcClient.setAlwaysOnBottom === 'function') {
        return labwcClient.setAlwaysOnBottom(desktop.id);
    }
    return false;
}

function exitShowDesktop() {
    if (!showingDesktop) {
        sendDesktopToBottom();
        return;
    }
    showingDesktop = false;
    desktopRestoreFocusId = null;
    desktopRestoreWindowIds = [];
    sendDesktopToBottom();
}

// Bring the taskbar and desktop back after "Show Desktop" hid every window.
function raiseShellWindows() {
    try { const w = nw.Window.get(); w.show(); w.setAlwaysOnTop(true); } catch (_) {}
    if (typeof labwcClient.raiseShell === 'function') return labwcClient.raiseShell();
    labwcClient.getWindows().filter(isShellWindow).forEach((win) => labwcClient.focusWindow(win.id));
    sendDesktopToBottom();
    return true;
}
window.raiseShellWindows = raiseShellWindows;

function focusDesktop() {
    if (showingDesktop) {
        const restoreId = desktopRestoreFocusId;
        const restoreIds = desktopRestoreWindowIds.slice();
        showingDesktop = false;
        desktopRestoreFocusId = null;
        desktopRestoreWindowIds = [];
        sendDesktopToBottom();
        restoreIds.forEach(id => {
            if (labwcClient.getWindows().some(win => win.id === id)) labwcClient.focusWindow(id);
        });
        if (restoreId && labwcClient.getWindows().some((win) => win.id === restoreId)) {
            return labwcClient.focusWindow(restoreId);
        }
        try { nw.Window.get().focus(); } catch (_) {}
        return true;
    }

    const desktop = getDesktopWindow();
    const visibleWindows = labwcClient.getWindows().filter(win => !isShellWindow(win) && !win.minimized);
    desktopRestoreWindowIds = desktop ? [] : visibleWindows.map(win => win.id);
    const previousWindow = lastFocusedWindowId && labwcClient.windows.get(lastFocusedWindowId);
    desktopRestoreFocusId = previousWindow && !isShellWindow(previousWindow)
        ? previousWindow.id
        : null;
    showingDesktop = true;
    if (desktop) {
        labwcClient.focusWindow(desktop.id);
    } else {
        visibleWindows.forEach(win => labwcClient.minimizeWindow(win.id));
    }
    try {
        const taskbar = nw.Window.get();
        taskbar.setAlwaysOnTop(true);
        taskbar.focus();
    } catch (_) {}
    return true;
}

// ─── Webview message bridge (app menu -> shell) ──────────────────────────────
window.addEventListener('message', (event) => {
    const data = event && event.data ? event.data : null;
    if (!data || typeof data !== 'object') return;

    if (data.action === 'closeAppMenu') {
        window.Panels.close('appMenuID');
        return;
    }

    if (data.action === 'setNightLightOverlay') {
        document.getElementById('nightLightOverlay')?.classList.toggle('enabled', Boolean(data.enabled));
        return;
    }

    if (data.action === 'setDnd') {
        notificationDnd = Boolean(data.enabled);
        if (notificationDnd) {
            for (const id of notificationCards.keys()) closeNotificationBubble(id, 2);
        }
        return;
    }

    if (data.action === 'setTaskbarDarkMode') {
        const dark = Boolean(data.dark);
        window.__elveTaskbarDarkMode = dark;
        document.documentElement.classList.toggle('taskbar-light', !dark);
        window.__elvePanelDarkMode = dark;
        window.__elveEmbeddedPanels?.forEach(panel => window.applyEmbeddedPanelDarkMode?.(panel, dark));
        try { document.getElementById('appMenuID')?.contentWindow.setAppMenuDarkMode?.(dark); } catch (_) {}
        return;
    }

    if (data.action === 'closePanel' && data.panelId) {
        window.Panels.close(data.panelId);
        return;
    }

    if (data.action === 'resizeEmbeddedPanel' && data.panelId) {
        const panel = document.getElementById(data.panelId);
        if (!panel) return;

        const width = Math.max(280, Math.min(window.innerWidth - 20, Math.round(Number(data.width) || panel.offsetWidth || 320)));
        const height = Math.max(260, Math.min(window.innerHeight - 20, Math.round(Number(data.height) || panel.offsetHeight || 320)));
        // Animate from the current box to the new one. Panels are placed with `top`, so top and
        // height are animated together and the edge next to the taskbar stays put.
        const before = panel.getBoundingClientRect();
        const visible = !panel.classList.contains('hide') && before.height > 0;
        if (panel._resizeAnim) { panel._resizeAnim.cancel(); panel._resizeAnim = null; }
        panel.style.width = `${width}px`;
        panel.style.height = `${height}px`;
        window.Panels.reposition(data.panelId);
        const after = panel.getBoundingClientRect();
        const moved = Math.abs(before.height - after.height) > 1 || Math.abs(before.top - after.top) > 1
            || Math.abs(before.left - after.left) > 1 || Math.abs(before.width - after.width) > 1;
        if (visible && moved && typeof panel.animate === 'function') {
            const box = r => ({ top: `${r.top}px`, left: `${r.left}px`, width: `${r.width}px`, height: `${r.height}px` });
            const animation = panel.animate([box(before), box(after)], { duration: 140, easing: 'cubic-bezier(0.2, 0.8, 0.2, 1)' });
            panel._resizeAnim = animation;
            animation.onfinish = animation.oncancel = () => { if (panel._resizeAnim === animation) panel._resizeAnim = null; };
        }
        return;
    }

    if (data.action === 'launchApp' && data.app) {
        launchAppDescriptor(data.app);
        return;
    }

    if (data.action === 'pinApp' && data.app) {
        const incoming = data.app;
        const incomingKey = normalizeAppKey(incoming.desktopFile || incoming.exec || incoming.name);
        const exists = pinnedApps.some((p) =>
            normalizeAppKey(getPinnedIdentity(p)) === incomingKey
        );
        if (!exists) {
            pinnedApps.push({
                name: incoming.name || incoming.desktopFile || incoming.exec || 'App',
                exec: incoming.exec || incoming.desktopFile || '',
                args: incoming.args || '',
                iconPath: incoming.icon || '',
                icon: incoming.icon || '',
                desktopFile: incoming.desktopFile || '',
                appId: incoming.desktopFile || ''
            });
            savePinned();
            renderPinnedApps();
        }
    }
});

// ─── Drop a file on empty taskbar space: pin it as an app ─────────────────────
// Dropping on an icon still opens the file with that app (handled by the icon itself).
function pinDroppedFile(filePath) {
    try {
        const base = path.basename(filePath);
        let entry;
        if (/\.desktop$/i.test(base)) {
            const info = parseDesktopFile(filePath);
            if (!info) return false;
            entry = { name: info.name || base, exec: info.exec, args: '', iconPath: info.iconPath || '', icon: info.iconPath || '',
                      desktopFile: info.id, appId: info.id };
        } else {
            let executable = false;
            try { executable = fs.statSync(filePath).isFile() && (fs.accessSync(filePath, fs.constants.X_OK) === undefined); } catch (_) {}
            const exec = executable ? shellQuote(filePath) : `xdg-open ${shellQuote(filePath)}`;
            const name = base.replace(/\.(appimage|sh|bin|x86_64)$/i, '');
            const icon = getIconForApp(name) || '';
            entry = { name, exec, args: '', iconPath: icon, icon, desktopFile: '', appId: '', customCommand: true };
        }
        const key = normalizeAppKey(entry.desktopFile || entry.exec || entry.name);
        if (pinnedApps.some(p2 => normalizeAppKey(getPinnedIdentity(p2)) === key && p2.exec === entry.exec)) return false;
        pinnedApps.push(entry);
        savePinned();
        renderPinnedApps();
        return true;
    } catch (error) { console.warn('[Shell] pin dropped file failed:', error.message); return false; }
}
(function () {
    const bar = document.getElementById('barID');
    if (!bar) return;
    bar.addEventListener('dragover', (event) => {
        if (event.dataTransfer?.types?.includes('Files')) { event.preventDefault(); event.dataTransfer.dropEffect = 'copy'; }
    });
    bar.addEventListener('drop', (event) => {
        if (event.defaultPrevented) return;                       // an icon took it
        const files = Array.from(event.dataTransfer?.files || []).map(f => f.path).filter(Boolean);
        if (!files.length) return;
        event.preventDefault();
        files.forEach(pinDroppedFile);
    });
})();

// ─── Panel openers ────────────────────────────────────────────────────────────
function panelSize(id, fallbackW, fallbackH) {
    const el = document.getElementById(id);
    return {
        width: parseInt(el?.style.width || fallbackW, 10),
        height: parseInt(el?.style.height || fallbackH, 10)
    };
}

window.openControlCenter = function(event) {
    return window.Panels.open('controlCenterID', event, panelSize('controlCenterID', 380, 470));
};

window.openCalendar = function(event) {
    return window.Panels.open('calendarID', event, panelSize('calendarID', 340, 500));
};

window.openAppMenu = function(event) {
    const el = document.getElementById('appMenuID');
    const bounds = typeof window.applyAppMenuBounds === 'function'
        ? window.applyAppMenuBounds()
        : panelSize('appMenuID', 600, 560);

    const opened = window.Panels.open('appMenuID', event, { width: bounds.width, height: bounds.height });
    if (opened) setTimeout(() => {
        try {
            window.Panels.focusShell();
            el.focus();
            el.contentWindow.focus();
            el.contentWindow.setAppMenuDarkMode?.(window.__elveTaskbarDarkMode !== false);
            el.contentWindow.resetAppMenu?.();
            const focusSearch = () => {
                try {
                    el.contentWindow.focus();
                    el.contentWindow.document.getElementById('searchInput')?.focus();
                } catch (_) {}
            };
            focusSearch();
            setTimeout(focusSearch, 120);
        } catch (_) {}
    }, 50);
    return opened;
};

// NW.js sometimes leaves keyboard focus on the transparent taskbar host while
// the app menu iframe is visible. Route ordinary typing into its search field
// in that case; when the iframe already owns the input, its own key handling
// remains untouched.
document.addEventListener('keydown', event => {
    const frame = document.getElementById('appMenuID');
    if (!frame || frame.classList.contains('hide')) return;
    let input;
    let frameWindow;
    try {
        frameWindow = frame.contentWindow;
        input = frame.contentDocument?.getElementById('searchInput');
        if (!input || frame.contentDocument.activeElement === input) return;
    } catch (_) { return; }

    if (event.ctrlKey || event.metaKey || event.altKey) return;
    if (event.key === 'Escape') return;   // panels.js closes everything on Escape
    if (event.key === 'Backspace') {
        input.value = input.value.slice(0, -1);
    } else if (event.key.length === 1) {
        input.value += event.key;
    } else {
        return;
    }
    try {
        input.focus();
        input.setSelectionRange(input.value.length, input.value.length);
        input.dispatchEvent(new frameWindow.Event('input', { bubbles: true }));
    } catch (_) {}
    event.preventDefault();
    event.stopImmediatePropagation();
}, true);

// ─── Style ────────────────────────────────────────────────────────────────────
const style = document.createElement('style');
style.textContent = `
    .taskbutton.active-window {
        border: 2px solid rgba(128, 128, 128, 0.42) !important;
        border-radius: 50% !important;
        box-shadow: none !important;
    }
    .appThumb.hide, .group-appThumb.hide { 
        display: none !important; 
    }
    .window-count-indicator {
        font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', sans-serif;
        font-weight: 600;
        letter-spacing: -0.02em;
    }
`;
document.head.appendChild(style);

window.labwcClient = labwcClient;
window.getLastFocusedWindowId = () => lastFocusedWindowId;
window.focusDesktop = focusDesktop;
window.getIconForApp = getIconForApp;
window.findIconPath = findIconPath;
console.log('[Shell] Integrated shell initialized');
})();
