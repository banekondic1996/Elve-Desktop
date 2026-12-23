// win/system.js — volume, power and keyboard layout on Windows.
const path = require('path');
const { spawn, execFile } = require('child_process');
const EventEmitter = require('events');

function ps(command, cb) {
    execFile('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', command], { windowsHide: true, timeout: 15000 }, (e, out) => cb && cb(e, String(out || '')));
}

class Volume extends EventEmitter {
    constructor() { super(); this.proc = null; this.state = { volume: 0, muted: false }; }
    start() {
        if (this.proc) return;
        this.proc = spawn('powershell.exe', ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', path.join(__dirname, 'audio.ps1')],
            { stdio: ['pipe', 'pipe', 'ignore'], windowsHide: true });
        let buf = '';
        this.proc.stdout.on('data', d => {
            buf += d; let i;
            while ((i = buf.indexOf('\n')) >= 0) {
                const m = /^vol (\d+) ([01])/.exec(buf.slice(0, i).trim()); buf = buf.slice(i + 1);
                if (m) { this.state = { volume: Number(m[1]), muted: m[2] === '1' }; this.emit('change', this.state); }
            }
        });
        const dead = () => { this.proc = null; setTimeout(() => this.start(), 5000); };
        this.proc.on('exit', dead); this.proc.on('error', () => { this.proc = null; });
        process.on('exit', () => { try { this.proc && this.proc.kill(); } catch (_) {} });
    }
    _send(line) { this.start(); try { this.proc.stdin.write(line + '\n'); } catch (_) {} }
    get(cb) { this.start(); cb && cb(null, this.state); }
    set(percent) { this._send('set ' + Math.max(0, Math.min(100, Math.round(percent)))); }
    toggleMute() { this._send('toggle'); }
}

const power = {
    shutdown: () => execFile('shutdown.exe', ['/s', '/t', '0']),
    reboot:   () => execFile('shutdown.exe', ['/r', '/t', '0']),
    logout:   () => execFile('shutdown.exe', ['/l']),
    lock:     () => execFile('rundll32.exe', ['user32.dll,LockWorkStation']),
    suspend:  () => execFile('rundll32.exe', ['powrprof.dll,SetSuspendState', '0,1,0']),
    hibernate: () => execFile('shutdown.exe', ['/h'])
};

function keyboardLayouts(cb) {
    ps('(Get-WinUserLanguageList | ForEach-Object { $_.InputMethodTips -join ";" + "|" + $_.LanguageTag + "|" + $_.EnglishName }) -join "`n"', (e, out) => {
        if (e) return cb(e, []);
        cb(null, out.split(/\r?\n/).filter(Boolean).map(l => { const p = l.split('|'); return { tag: p[1] || '', name: p[2] || p[1] || '' }; }));
    });
}

function launchCommand(command) { return require('./apps.js').launchCommand(command); }

module.exports = { volume: new Volume(), power, keyboardLayouts, launchCommand, ps };
