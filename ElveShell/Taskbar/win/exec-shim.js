// win/exec-shim.js — lets Linux-flavoured panels (control center) run unchanged on Windows.
// exec(cmd) recognises the Linux commands the panels use and maps them to Windows equivalents;
// everything else fails with an error, which the panels already treat as "feature unavailable".
const EventEmitter = require('events');
const real = require('child_process');

module.exports = function create(system) {
    const vol = system.volume;
    const fake = (stdout, err) => ({ err: err || null, out: stdout || '' });

    function translate(cmd) {
        const c = String(cmd).trim();
        const sink = /@DEFAULT_AUDIO_SINK@|@DEFAULT_SINK@/.test(c) && !/SOURCE/.test(c);
        if (/^loginctl lock-session|^swaylock/.test(c)) { system.power.lock(); return fake(); }
        if (/systemctl suspend/.test(c)) { system.power.suspend(); return fake(); }
        if (/systemctl reboot/.test(c)) { system.power.reboot(); return fake(); }
        if (/systemctl poweroff/.test(c)) { system.power.shutdown(); return fake(); }
        if (/terminate-session|labwc --exit|kwin_wayland/.test(c)) { system.power.logout(); return fake(); }
        if (sink && /^wpctl get-volume/.test(c)) {
            vol.start();
            return fake(`Volume: ${(vol.state.volume / 100).toFixed(2)}${vol.state.muted ? ' [MUTED]' : ''}\n`);
        }
        if (sink && /^wpctl set-volume\s+\S+\s+(\d+)%/.test(c)) { vol.set(Number(/(\d+)%/.exec(c)[1])); return fake(); }
        if (sink && /^wpctl set-mute/.test(c)) {
            const m = /set-mute\s+\S+\s+(\S+)/.exec(c);
            if (m && m[1] === 'toggle') vol.toggleMute();
            else if (m) vol._send(m[1] === '1' ? 'mute' : 'unmute');
            return fake();
        }
        return fake('', new Error('not available on Windows: ' + c.split(/\s+/)[0]));
    }

    function exec(cmd, opts, cb) {
        if (typeof opts === 'function') { cb = opts; opts = undefined; }
        const r = translate(cmd);
        if (cb) setTimeout(() => cb(r.err, r.out, r.err ? r.err.message : ''), 0);
        return new EventEmitter();
    }
    // Long-running Linux monitors (nmcli monitor, pactl subscribe): an inert child.
    function spawn(command, args, options) {
        if (/^(nmcli|pactl|bluetoothctl|dbus-monitor|udevadm|inotifywait)$/.test(String(command))) {
            const child = new EventEmitter();
            child.stdout = new EventEmitter(); child.stderr = new EventEmitter();
            child.stdin = { write() {}, end() {} }; child.kill = () => {}; child.unref = () => {};
            setTimeout(() => child.emit('error', new Error('not available on Windows')), 0);
            return child;
        }
        return real.spawn(command, args, options);
    }
    return { exec, spawn };
};
