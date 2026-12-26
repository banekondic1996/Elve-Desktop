// edgy-system.js — data providers for the Edgy sidebar's offline tabs (Linux).
// Plain functions, no DOM: processes, network, services, logged-in users, autostart entries.
var EdgySys = (function () {
    const fs = require('fs');
    const os = require('os');
    const path = require('path');
    const cp = require('child_process');
    const CLK = 100, PAGE = 4096;

    // ── Processes ─────────────────────────────────────────────────────────
    const passwd = new Map();
    try { fs.readFileSync('/etc/passwd', 'utf8').split('\n').forEach(l => { const p = l.split(':'); if (p.length > 2) passwd.set(p[2], p[0]); }); } catch (_) {}
    const staticInfo = new Map();      // pid:starttime -> { name, user }
    let prevTicks = new Map(), prevAt = 0;

    function processes() {
        const now = Date.now(), dt = (now - prevAt) / 1000;
        let names;
        try { names = fs.readdirSync('/proc'); } catch (_) { return []; }
        const ticks = new Map(), seen = new Set(), out = [];
        for (const n of names) {
            if (n.charCodeAt(0) < 48 || n.charCodeAt(0) > 57) continue;
            try {
                const stat = fs.readFileSync('/proc/' + n + '/stat', 'utf8');
                const rp = stat.lastIndexOf(')');
                const f = stat.slice(rp + 2).split(' ');             // f[0] state, f[11] utime, f[12] stime, f[19] starttime
                const key = n + ':' + f[19];
                seen.add(key);
                let info = staticInfo.get(key);
                if (!info) {
                    let name = stat.slice(stat.indexOf('(') + 1, rp), user = '';
                    try {
                        const first = fs.readFileSync('/proc/' + n + '/cmdline', 'utf8').split('\0')[0];
                        if (first) name = path.basename(first.split(' ')[0]) || name;
                    } catch (_) {}
                    try {
                        const m = /^Uid:\s+(\d+)/m.exec(fs.readFileSync('/proc/' + n + '/status', 'utf8'));
                        if (m) user = passwd.get(m[1]) || m[1];
                    } catch (_) {}
                    info = { name, user };
                    staticInfo.set(key, info);
                }
                const t = (+f[11]) + (+f[12]);
                ticks.set(n, t);
                const prev = prevTicks.get(n);
                const cpu = (prev !== undefined && dt > 0) ? Math.max(0, (t - prev) / CLK / dt * 100) : 0;
                const rss = (+fs.readFileSync('/proc/' + n + '/statm', 'utf8').split(' ')[1]) * PAGE;
                out.push({ pid: +n, name: info.name, user: info.user, cpu, mem: rss });
            } catch (_) { /* process ended while reading */ }
        }
        for (const key of staticInfo.keys()) if (!seen.has(key)) staticInfo.delete(key);
        prevTicks = ticks; prevAt = now;
        return out;
    }

    // SIGTERM, then SIGKILL if it is still there after 1.5 s. Resolves to a short status text.
    function killProcess(pid) {
        return new Promise(resolve => {
            try { process.kill(pid, 'SIGTERM'); } catch (e) { return resolve(e.code === 'ESRCH' ? 'Already gone' : 'Could not kill: ' + e.code); }
            setTimeout(() => {
                try { process.kill(pid, 0); } catch (_) { return resolve('Process ended'); }
                try { process.kill(pid, 'SIGKILL'); resolve('Killed (SIGKILL)'); } catch (e) { resolve('Could not kill: ' + e.code); }
            }, 1500);
        });
    }

    // ── Network ───────────────────────────────────────────────────────────
    let prevNet = null, prevNetAt = 0;
    function network() {
        const now = Date.now(), dt = (now - prevNetAt) / 1000;
        const counters = {};
        try {
            fs.readFileSync('/proc/net/dev', 'utf8').split('\n').slice(2).forEach(line => {
                const m = /^\s*([^:]+):\s*(.*)$/.exec(line); if (!m) return;
                const f = m[2].trim().split(/\s+/).map(Number);
                counters[m[1]] = { rx: f[0], tx: f[8] };
            });
        } catch (_) {}
        const addrs = os.networkInterfaces();
        const rows = Object.keys(counters).map(name => {
            const a = addrs[name] || [];
            const v4 = a.filter(x => x.family === 'IPv4' || x.family === 4).map(x => x.address);
            const v6 = a.filter(x => (x.family === 'IPv6' || x.family === 6) && !x.internal).map(x => x.address);
            const prev = prevNet && prevNet[name];
            const c = counters[name];
            return {
                name, v4, v6, mac: (a[0] && a[0].mac) || '',
                up: !!a.length,
                down: prev && dt > 0 ? Math.max(0, (c.rx - prev.rx) / dt) : 0,
                upload: prev && dt > 0 ? Math.max(0, (c.tx - prev.tx) / dt) : 0,
                rxTotal: c.rx, txTotal: c.tx
            };
        });
        prevNet = counters; prevNetAt = now;
        return rows;
    }

    // ── Services (systemd) ────────────────────────────────────────────────
    function run(cmd, args, cb) {
        cp.execFile(cmd, args, { timeout: 60000, maxBuffer: 8 * 1024 * 1024 }, (err, stdout, stderr) => cb(err, String(stdout || ''), String(stderr || '')));
    }
    function services(scope, cb) {
        const base = scope === 'user' ? ['--user'] : [];
        run('systemctl', [...base, 'list-unit-files', '--type=service', '--no-legend', '--no-pager', '--plain'], (e1, files) => {
            if (e1 && !files) return cb(e1, []);
            run('systemctl', [...base, 'list-units', '--type=service', '--all', '--no-legend', '--no-pager', '--plain'], (_e2, units) => {
                const active = new Map();
                units.split('\n').forEach(l => {
                    const m = /^(\S+\.service)\s+(\S+)\s+(\S+)\s+(\S+)\s*(.*)$/.exec(l.trim());
                    if (m) active.set(m[1], { active: m[3], sub: m[4], description: m[5] });
                });
                const out = [];
                files.split('\n').forEach(l => {
                    const m = /^(\S+\.service)\s+(\S+)/.exec(l.trim());
                    if (!m || m[1].includes('@.')) return;                 // skip templates
                    const a = active.get(m[1]) || {};
                    out.push({ name: m[1], enabledState: m[2], active: a.active || 'inactive', sub: a.sub || 'dead', description: a.description || '' });
                });
                cb(null, out);
            });
        });
    }
    // action: 'disable' | 'enable' | 'stop' | 'start'. System scope asks for authorisation through polkit.
    function serviceAction(scope, name, action, cb) {
        const args = { disable: ['disable', '--now', name], enable: ['enable', '--now', name], stop: ['stop', name], start: ['start', name] }[action];
        if (!args) return cb(new Error('bad action'));
        if (scope === 'user') run('systemctl', ['--user', ...args], (e, _o, se) => cb(e ? new Error(se.trim() || e.message) : null));
        else run('pkexec', ['systemctl', ...args], (e, _o, se) => cb(e ? new Error(se.trim() || e.message) : null));
    }

    // ── Logged-in users ───────────────────────────────────────────────────
    // `w -h`: USER TTY FROM LOGIN@ IDLE JCPU PCPU WHAT
    function parseW(out) {
        return String(out || '').split('\n').filter(l => l.trim()).map(l => {
            const f = l.trim().split(/\s+/);
            if (f.length < 7) return null;
            return { user: f[0], tty: f[1], from: f[2] === '-' ? '' : f[2], login: f[3], idle: f[4], cpu: f[6], what: f.slice(7).join(' ') };
        }).filter(Boolean);
    }
    function users(cb) {
        run('w', ['-h'], (err, out) => {
            if (err && !out) return cb(err, []);
            cb(null, parseW(out));
        });
    }

    // ── Autostart (.desktop files) ────────────────────────────────────────
    const home = process.env.HOME || os.homedir();
    const userDir = () => path.join(process.env.XDG_CONFIG_HOME || path.join(home, '.config'), 'autostart');
    const systemDirs = () => ['/etc/xdg/autostart'].concat(String(process.env.XDG_CONFIG_DIRS || '').split(':').filter(Boolean).map(d => path.join(d, 'autostart')));

    function field(text, key) { const m = new RegExp('^' + key + '=(.*)$', 'm').exec(text); return m ? m[1].trim() : ''; }
    function setField(text, key, value) {
        const re = new RegExp('^' + key + '=.*$', 'm');
        if (re.test(text)) return text.replace(re, key + '=' + value);
        return text.replace(/(\[Desktop Entry\][^\n]*\n)/, '$1' + key + '=' + value + '\n');
    }
    function readEntry(file, dir, isUser) {
        try {
            const text = fs.readFileSync(path.join(dir, file), 'utf8');
            const hidden = /^(true|1)$/i.test(field(text, 'Hidden')) || /^false$/i.test(field(text, 'X-GNOME-Autostart-enabled'));
            return { file, dir, isUser, name: field(text, 'Name') || file.replace(/\.desktop$/, ''), exec: field(text, 'Exec'),
                     comment: field(text, 'Comment'), enabled: !hidden, override: /^true$/i.test(field(text, 'X-Elve-Override')) };
        } catch (_) { return null; }
    }
    function autostart() {
        const map = new Map();
        systemDirs().forEach(dir => { try { fs.readdirSync(dir).filter(f => f.endsWith('.desktop')).forEach(f => { const e = readEntry(f, dir, false); if (e) map.set(f, e); }); } catch (_) {} });
        try { fs.readdirSync(userDir()).filter(f => f.endsWith('.desktop')).forEach(f => { const e = readEntry(f, userDir(), true); if (e) map.set(f, e); }); } catch (_) {}
        return Array.from(map.values()).sort((a, b) => a.name.localeCompare(b.name));
    }
    // Disable/enable without touching system files: a per-user copy with Hidden=true overrides them.
    // Remove a startup entry completely. Own entries are deleted; system ones (/etc/xdg/autostart)
    // are deleted with pkexec (polkit password prompt) after dropping any user override.
    function removeAutostart(entry, cb) {
        try {
            const own = path.join(userDir(), entry.file);
            if (entry.isUser && !entry.override) { fs.unlinkSync(own); return cb(null); }
            try { fs.unlinkSync(own); } catch (_) {}
            if (entry.isUser) return cb(null);
            run('pkexec', ['rm', '-f', path.join(entry.dir, entry.file)], (err) => cb(err));
        } catch (e) { cb(e); }
    }
    // Hang up a login session by tty ("pts/1", "tty2"): pkexec pkill -HUP -t <tty>
    function killTty(tty, cb) {
        if (!/^(pts\/\d+|tty\d+)$/.test(String(tty))) return cb(new Error('Unsupported tty: ' + tty));
        run('pkexec', ['pkill', '-HUP', '-t', tty], (err) => cb(err && err.code !== 1 ? err : null));   // pkill exit 1 = nothing left to kill
    }
    function setAutostart(entry, enabled) {
        const udir = userDir();
        fs.mkdirSync(udir, { recursive: true });
        const target = path.join(udir, entry.file);
        if (enabled) {
            if (entry.isUser && !entry.override) {
                let text = fs.readFileSync(target, 'utf8');
                text = setField(setField(text, 'Hidden', 'false'), 'X-GNOME-Autostart-enabled', 'true');
                fs.writeFileSync(target, text);
            } else if (fs.existsSync(target)) {
                fs.unlinkSync(target);                  // drop our override: the system entry applies again
            }
        } else {
            let text = fs.readFileSync(path.join(entry.dir, entry.file), 'utf8');
            if (!entry.isUser) text = setField(text, 'X-Elve-Override', 'true');
            text = setField(setField(text, 'Hidden', 'true'), 'X-GNOME-Autostart-enabled', 'false');
            fs.writeFileSync(target, text);
        }
    }

    // ── Connections (remote IPs with traffic) ─────────────────────────────
    let prevConn = new Map(), prevConnAt = 0;
    function parseSs(text) {
        const out = []; let cur = null;
        text.split('\n').forEach(line => {
            if (!line.trim()) return;
            if (!/^\s/.test(line)) {
                const f = line.trim().split(/\s+/);
                if (f.length < 4) { cur = null; return; }
                const sp = (a) => { const i = a.lastIndexOf(':'); return [a.slice(0, i).replace(/^\[|\]$/g, ''), a.slice(i + 1)]; };
                const [lip, lport] = sp(f[2]); const [rip, rport] = sp(f[3]);
                const pm = /\("([^"]*)",pid=(\d+)/.exec(f.slice(4).join(' '));
                cur = { local: lip + ':' + lport, ip: rip, port: rport, proc: pm ? pm[1] : '', pid: pm ? Number(pm[2]) : 0, rx: 0, tx: 0 };
                out.push(cur);
            } else if (cur) {
                const r = /bytes_received:(\d+)/.exec(line), t = /bytes_(?:acked|sent):(\d+)/.exec(line);
                if (r) cur.rx = Number(r[1]);
                if (t) cur.tx = Number(t[1]);
            }
        });
        return out;
    }
    function connections(cb) {
        run('ss', ['-H', '-t', '-i', '-n', '-p', 'state', 'established'], (err, text) => {
            if (err && !text) return cb(err, []);
            const now = Date.now(), dt = (now - prevConnAt) / 1000, next = new Map();
            const rows = parseSs(text).filter(c => !/^(127\.|::1$)/.test(c.ip)).map(c => {
                const key = c.local + '>' + c.ip + ':' + c.port;
                const p = prevConn.get(key);
                next.set(key, { rx: c.rx, tx: c.tx });
                c.rxRate = p && dt > 0 ? Math.max(0, (c.rx - p.rx) / dt) : 0;
                c.txRate = p && dt > 0 ? Math.max(0, (c.tx - p.tx) / dt) : 0;
                return c;
            });
            prevConn = next; prevConnAt = now;
            cb(null, rows);
        });
    }

    // ── Whole-system CPU / memory ─────────────────────────────────────────
    let prevCpu = null;
    function totals() {
        let cpu = 0, memTotal = 0, memUsed = 0;
        try {
            const f = fs.readFileSync('/proc/stat', 'utf8').split('\n')[0].trim().split(/\s+/).slice(1).map(Number);
            const idle = f[3] + (f[4] || 0), total = f.reduce((a, b) => a + b, 0);
            if (prevCpu && total > prevCpu.total) cpu = 100 * (1 - (idle - prevCpu.idle) / (total - prevCpu.total));
            prevCpu = { idle, total };
        } catch (_) {}
        try {
            const m = {};
            fs.readFileSync('/proc/meminfo', 'utf8').split('\n').forEach(l => { const x = /^(\w+):\s+(\d+)/.exec(l); if (x) m[x[1]] = Number(x[2]) * 1024; });
            memTotal = m.MemTotal || 0;
            memUsed = memTotal - (m.MemAvailable != null ? m.MemAvailable : (m.MemFree || 0));
        } catch (_) {}
        return { cpu: Math.max(0, Math.min(100, cpu)), memTotal, memUsed, memPercent: memTotal ? 100 * memUsed / memTotal : 0 };
    }

    return { removeAutostart, killTty, processes, killProcess, network, connections, parseSs, parseW, totals, services, serviceAction, users, autostart, setAutostart };
})();
if (typeof module !== 'undefined') module.exports = EdgySys;
