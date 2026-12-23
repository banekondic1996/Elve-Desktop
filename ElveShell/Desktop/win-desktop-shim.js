// win/desktop-shim.js — the Windows edition of the shell commands Desktop/desk2.html runs
// (xdg-open, gio trash, cp, mv, rm, zenity ...). exec()/execSync() have the child_process
// signatures; file operations use Node's fs, trash uses the Recycle Bin, "open" uses the shell.
const fs = require('fs');
const path = require('path');
const real = require('child_process');

const home = process.env.USERPROFILE || require('os').homedir();
function desktopDir() {
    const a = path.join(home, 'Desktop'), b = path.join(process.env.OneDrive || '', 'Desktop');
    if (!fs.existsSync(a) && process.env.OneDrive && fs.existsSync(b)) return b;
    return a;
}

const q = s => "'" + String(s).replace(/'/g, "''") + "'";
function psRun(script, cb) {
    return real.execFile('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', script], { windowsHide: true }, (e, o, se) => cb && cb(e, o, se));
}
function recycle(p, cb) {
    const isDir = (() => { try { return fs.statSync(p).isDirectory(); } catch (_) { return false; } })();
    psRun(`Add-Type -AssemblyName Microsoft.VisualBasic; [Microsoft.VisualBasic.FileIO.FileSystem]::Delete${isDir ? 'Directory' : 'File'}(${q(p)}, 'OnlyErrorDialogs', 'SendToRecycleBin')`, cb);
}
function openTarget(p) {
    if (p === 'trash') return real.spawn('explorer.exe', ['shell:RecycleBinFolder'], { detached: true, stdio: 'ignore' }).unref();
    real.spawn('cmd.exe', ['/d', '/c', 'start', '""', '"' + p + '"'], { windowsVerbatimArguments: true, detached: true, stdio: 'ignore', windowsHide: true }).unref();
}

let trashCache = { at: 0, n: 0 };
function trashCount() {                      // sync, cached for a few seconds (PowerShell is slow to start)
    if (Date.now() - trashCache.at < 5000) return trashCache.n;
    try {
        const out = real.execFileSync('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command',
            "(New-Object -ComObject Shell.Application).NameSpace(10).Items().Count"], { windowsHide: true, timeout: 8000 }).toString();
        trashCache = { at: Date.now(), n: parseInt(out) || 0 };
    } catch (_) { trashCache = { at: Date.now(), n: 0 }; }
    return trashCache.n;
}

const args = cmd => Array.from(String(cmd).matchAll(/"([^"]*)"|(\S+)/g)).map(m => m[1] !== undefined ? m[1] : m[2]);
const copy = (a, b) => fs.cpSync(a, fs.existsSync(b) && fs.statSync(b).isDirectory() ? path.join(b, path.basename(a)) : b, { recursive: true });
function move(a, b) {
    const dest = fs.existsSync(b) && fs.statSync(b).isDirectory() ? path.join(b, path.basename(a)) : b;
    try { fs.renameSync(a, dest); } catch (_) { fs.cpSync(a, dest, { recursive: true }); fs.rmSync(a, { recursive: true, force: true }); }
}

// Returns true if handled (calls cb), false to run the command as written through cmd.exe.
function handle(cmd, cb) {
    const c = String(cmd).trim(), a = args(c).filter(x => !/^2>\/dev\/null$|^\|\|$|^&&$/.test(x));
    const done = (err) => cb && setTimeout(() => cb(err || null, '', ''), 0);
    try {
        if (/^xdg-open\b/.test(c)) {
            const t = a[1] || '';
            openTarget(/RecycleBin|Trash|trash/.test(t) ? 'trash' : t); done(); return true;
        }
        if (/^gio trash --empty/.test(c)) { psRun('Clear-RecycleBin -Force -ErrorAction SilentlyContinue', (e) => { trashCache.at = 0; cb && cb(null, '', ''); }); return true; }
        if (/^gio trash\b/.test(c)) { recycle(a[2], (e) => { trashCache.at = 0; cb && cb(e, '', ''); }); return true; }
        if (/^rm\b/.test(c)) { a.slice(1).filter(x => !x.startsWith('-')).forEach(p => fs.rmSync(p, { recursive: true, force: true })); done(); return true; }
        if (/^cp\b/.test(c) && !/&&/.test(c)) { const p = a.slice(1).filter(x => !x.startsWith('-')); copy(p[0], p[1]); done(); return true; }
        if (/^mv\b/.test(c)) { const p = a.slice(1).filter(x => !x.startsWith('-')); move(p[0], p[1]); done(); return true; }
        if (/^cp\b.*&&\s*rm\b/.test(c)) { const m = /^cp\s+(?:-r\s+)?"([^"]*)"\s+"([^"]*)"/.exec(c); if (m) { move(m[1], m[2]); done(); return true; } }
        if (/^zenity|^kdialog/.test(c)) {
            psRun("Add-Type -AssemblyName System.Windows.Forms; $d = New-Object System.Windows.Forms.OpenFileDialog; $d.Filter='Images|*.png;*.jpg;*.jpeg;*.webp;*.bmp'; if ($d.ShowDialog() -eq 'OK') { $d.FileName }",
                (e, o) => cb && cb(e, o || '', ''));
            return true;
        }
        if (/^unzip\b/.test(c)) { const z = /unzip -o "([^"]*)" -d "([^"]*)"/.exec(c); if (z) { real.exec(`tar -xf "${z[1]}" -C "${z[2]}"`, { windowsHide: true }, cb); return true; } }
        if (/^(convert|ffmpeg|du)\b/.test(c)) { done(new Error('not available')); return true; }
    } catch (e) { done(e); return true; }
    return false;
}

function exec(cmd, opts, cb) {
    if (typeof opts === 'function') { cb = opts; opts = undefined; }
    if (handle(cmd, cb)) return new (require('events'))();
    return real.exec(cmd, Object.assign({ windowsHide: true }, opts || {}), cb);
}
function execSync(cmd, opts) {
    if (/^du\b/.test(String(cmd).trim())) throw new Error('not available');
    return real.execSync(cmd, Object.assign({ windowsHide: true }, opts || {}));
}

module.exports = { exec, execSync, desktopDir, trashCount, openTarget };
