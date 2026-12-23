// win/apps.js — application list and launching on Windows (Start Menu shortcuts + Store apps).
// Produces the same entry objects the Linux code builds from .desktop files:
// { id, filePath, name, icon, iconPath, exec, tryExec, startupWMClass, desktopEntry, terminal }
const fs = require('fs');
const path = require('path');
const { spawn, execFile } = require('child_process');

const dataDir = path.join(process.env.LOCALAPPDATA || path.join(process.env.USERPROFILE || '.', 'AppData', 'Local'), 'Elve');
const iconDir = path.join(dataDir, 'icons');
const cacheFile = path.join(dataDir, 'apps.json');
const script = path.join(__dirname, 'scan-apps.ps1');

function toInfo(a) {
    const exec = a.kind === 'uwp' ? `explorer.exe shell:AppsFolder\\${a.aumid}`
        : (a.target ? `"${a.target}"${a.args ? ' ' + a.args : ''}` : `"${a.lnk}"`);
    return {
        id: a.id, filePath: a.lnk || '', name: a.name, icon: a.icon || '', iconPath: a.icon || '',
        exec, tryExec: a.target || '', startupWMClass: (a.exe || '').toLowerCase(), desktopEntry: '', terminal: false,
        kind: a.kind, lnk: a.lnk || '', target: a.target || '', args: a.args || '', cwd: a.cwd || '', aumid: a.aumid || ''
    };
}

// Cached list, instantly.
function scan() {
    try { return JSON.parse(fs.readFileSync(cacheFile, 'utf8')).map(toInfo); } catch (_) { return []; }
}

// Rescan with PowerShell (a second or two), update the cache, call back with the fresh list.
function refresh(callback) {
    try { fs.mkdirSync(dataDir, { recursive: true }); } catch (_) {}
    execFile('powershell.exe', ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', script, '-IconDir', iconDir],
        { maxBuffer: 16 * 1024 * 1024, windowsHide: true, timeout: 120000 }, (error, stdout) => {
            if (error) { console.warn('[win/apps] scan failed:', error.message); return callback && callback(scan()); }
            try { const list = JSON.parse(stdout); fs.writeFileSync(cacheFile, JSON.stringify(list)); } catch (e) { console.warn('[win/apps] bad scan output:', e.message); }
            if (callback) callback(scan());
        });
}

function quote(p) { return '"' + String(p).replace(/"/g, '\\"') + '"'; }

// Launch an entry (optionally with files to open).
function launch(info, files) {
    const list = (files || []).filter(Boolean);
    let child;
    if (info && info.kind === 'uwp' && !list.length) child = spawn('explorer.exe', [`shell:AppsFolder\\${info.aumid}`], { detached: true, stdio: 'ignore' });
    else if (info && info.target && fs.existsSync(info.target)) {
        const args = (info.args ? [info.args] : []).concat(list.map(quote)).join(' ');
        child = spawn(quote(info.target) + (args ? ' ' + args : ''), [], { shell: true, detached: true, stdio: 'ignore', cwd: info.cwd || undefined, windowsHide: false });
    } else if (info && info.lnk) {
        child = spawn('cmd.exe', ['/d', '/c', 'start', '""', quote(info.lnk)], { windowsVerbatimArguments: true, detached: true, stdio: 'ignore', windowsHide: true });
    } else return false;
    child.on('error', e => console.warn('[win/apps] launch failed:', e.message));
    child.unref();
    return true;
}

// Run a free-form command line (custom pinned commands).
function launchCommand(command) {
    try {
        const c = spawn('cmd.exe', ['/d', '/s', '/c', command], { detached: true, stdio: 'ignore', windowsHide: true });
        c.on('error', () => {}); c.unref(); return true;
    } catch (_) { return false; }
}

function openPath(p) {
    try { spawn('explorer.exe', [p], { detached: true, stdio: 'ignore' }).unref(); return true; } catch (_) { return false; }
}
function revealFile(p) {
    try { spawn('explorer.exe', ['/select,' + p], { detached: true, stdio: 'ignore', windowsVerbatimArguments: true }).unref(); return true; } catch (_) { return false; }
}

module.exports = { scan, refresh, launch, launchCommand, openPath, revealFile, iconDir, dataDir };
