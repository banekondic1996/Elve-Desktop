// ELVE_DEBUG_CLICK=1: writes a timeline of pointer/focus/panel events to ~/.cache/elve/click-debug.log,
// to find out why a first click on the taskbar sometimes does nothing.
(function () {
    if (process.env.ELVE_DEBUG_CLICK !== '1') return;
    const fs = require('fs'), path = require('path'), os = require('os');
    const dir = path.join(os.homedir(), '.cache', 'elve');
    try { fs.mkdirSync(dir, { recursive: true }); } catch (_) {}
    const file = path.join(dir, 'click-debug.log');
    const t0 = Date.now();
    const log = (msg) => { try { fs.appendFileSync(file, `${((Date.now() - t0) / 1000).toFixed(3)} ${msg}\n`); } catch (_) {} };
    const who = (e) => { const n = e.target || {}; return `${n.tagName || '?'}#${n.id || ''}.${String(n.className || '').split(' ')[0]}`; };
    ['pointerdown', 'pointerup', 'click'].forEach(t => document.addEventListener(t, e => log(`${t} ${who(e)} hasFocus=${document.hasFocus()}`), true));
    window.addEventListener('focus', () => log('window focus'));
    window.addEventListener('blur', () => log('window blur'));
    window.addEventListener('shell-foreign-focus', () => log('shell-foreign-focus (panels may close)'));
    const hook = setInterval(() => {
        const c = window.__elveCompositor; if (!c || !c.on) return; clearInterval(hook);
        ['window_focused', 'focused'].forEach(ev => c.on(ev, w => log(`compositor ${ev} id=${w && w.id} title=${w && w.title}`)));
    }, 500);
    log('click debug started');
})();
