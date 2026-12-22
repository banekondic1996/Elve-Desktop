// keyboard-layout.js: keyboard-layout button (left of the clock), layout menu and the list
// that pops up on a layout change.
//
// Backends, first one that works:
//   kde  : org.kde.keyboard (kxkb): list, current layout, switch, and a change signal.
//   ibus : `ibus engine` / preload-engines: list, current, switch (no change signal: polled).
//   none : the layouts come from setxkbmap / XKB_DEFAULT_LAYOUT and the compositor does the
//          switching itself; the shell can only show them.
//
// Triggers (elve-ctl <id>, from a compositor key binding):
//   layout       switch to the next layout (kde / ibus) and show the list
//   layout-show  only show the list (the compositor already switched, e.g. labwc NextLayout)
(function () {
    const { execFile } = require('child_process');

    const LANG = {
        us: 'EN', gb: 'EN', ca: 'EN', au: 'EN', ie: 'EN', de: 'DE', at: 'DE', ch: 'DE', fr: 'FR', be: 'FR',
        es: 'ES', latam: 'ES', it: 'IT', ru: 'RU', ua: 'UK', by: 'BE', pl: 'PL', cz: 'CS', sk: 'SK', hu: 'HU',
        ro: 'RO', bg: 'BG', rs: 'SR', hr: 'HR', si: 'SL', gr: 'EL', tr: 'TR', il: 'HE', ara: 'AR', ir: 'FA',
        in: 'HI', jp: 'JA', cn: 'ZH', tw: 'ZH', kr: 'KO', br: 'PT', pt: 'PT', se: 'SV', no: 'NO', dk: 'DA',
        fi: 'FI', nl: 'NL', ee: 'ET', lv: 'LV', lt: 'LT', is: 'IS', ge: 'KA', am: 'HY', az: 'AZ', kz: 'KK',
        eng: 'EN', rus: 'RU', deu: 'DE', ger: 'DE', fra: 'FR', fre: 'FR', spa: 'ES', ita: 'IT', ukr: 'UK',
        pol: 'PL', jpn: 'JA', kor: 'KO', zho: 'ZH', chi: 'ZH', por: 'PT', tur: 'TR'
    };
    const ENGINE_LANG = [[/mozc|anthy|kkc|skk/i, 'JA'], [/pinyin|cangjie|zhuyin|chewing|wubi|rime/i, 'ZH'],
                         [/hangul/i, 'KO'], [/unikey|bamboo/i, 'VI'], [/m17n:ar/i, 'AR'], [/m17n:ru/i, 'RU']];
    function twoLetters(code, name) {
        const key = String(code || '').toLowerCase();
        if (LANG[key]) return LANG[key];
        for (const [pattern, label] of ENGINE_LANG) if (pattern.test(key)) return label;
        const letters = (name || code || '??').replace(/[^A-Za-z]/g, '');
        return (letters.slice(0, 2) || '??').toUpperCase();
    }

    let backend = 'none';
    let layouts = [];     // [{ id, code, name, label }]
    let current = 0;
    let hideTimer = null;

    function run(cmd, args, callback) {
        execFile(cmd, args, { timeout: 3000, env: window.cleanEnv ? window.cleanEnv() : process.env },
                 (error, stdout) => callback(error, String(stdout || '')));
    }

    // ── Layout button next to the clock ────────────────────────────────────
    const button = document.createElement('div');
    button.id = 'layoutBtn';
    button.className = 'taskbutton color';
    button.title = 'Keyboard layout';
    button.textContent = '..';
    const clock = document.getElementById('barClockID');
    if (clock && clock.parentNode) clock.parentNode.insertBefore(button, clock);
    else document.getElementById('barID')?.appendChild(button);

    // ── OSD (list of layouts, current highlighted) ─────────────────────────
    const osd = document.createElement('div');
    osd.id = 'keyboardLayoutOSD';
    document.body.appendChild(osd);

    // ── Menu opened by the button ──────────────────────────────────────────
    const menu = document.createElement('div');
    menu.id = 'layoutMenuID';
    document.body.appendChild(menu);
    let menuOpen = false;

    const style = document.createElement('style');
    style.textContent = `
        #keyboardLayoutOSD {
            position: fixed; left: 50%; top: 50%; transform: translate(-50%, -50%);
            display: none; flex-direction: column; gap: 4px; min-width: 220px; max-width: 360px;
            padding: 10px; border-radius: 14px; z-index: 2147483000; pointer-events: none;
            background: rgba(30,30,34,0.94); color: #fff; box-shadow: 0 8px 30px rgba(0,0,0,.5);
            border: 1px solid rgba(255,255,255,0.12);
            font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', sans-serif; font-size: 14px;
        }
        html.taskbar-light #keyboardLayoutOSD { background: rgba(255,255,255,0.97); color: #202124; border-color: rgba(0,0,0,.14); }
        #keyboardLayoutOSD .kl-row, #layoutMenuID .lm-row { display: flex; align-items: center; gap: 10px; padding: 8px 12px; border-radius: 9px; }
        #keyboardLayoutOSD .kl-row.current, #layoutMenuID .lm-row.current { background: rgba(128,128,128,0.28); font-weight: 600; }
        #keyboardLayoutOSD .kl-code, #layoutMenuID .lm-code { min-width: 30px; font-size: 12px; font-weight: 700; opacity: .75; }
        #layoutMenuID {
            position: fixed; display: none; flex-direction: column; gap: 2px; min-width: 220px; max-width: 360px;
            padding: 8px; border-radius: 14px; z-index: 200000; box-sizing: border-box;
            background: var(--taskbar-bg, rgba(30,30,34,0.94)); color: #fff;
            border: 1px solid rgba(255,255,255,0.14); box-shadow: 0 8px 30px rgba(0,0,0,.45);
            font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', sans-serif; font-size: 13px;
        }
        #layoutMenuID .lm-row { cursor: pointer; }
        #layoutMenuID .lm-row:hover { background: rgba(255,255,255,0.12); }
        #layoutMenuID .lm-note { padding: 6px 12px 2px; font-size: 11px; opacity: .6; }
    `;
    document.head.appendChild(style);

    function rowsInto(container, rowClass, codeClass, clickable) {
        container.innerHTML = '';
        layouts.forEach((layout, index) => {
            const row = document.createElement('div');
            row.className = `${rowClass}${index === current ? ' current' : ''}`;
            const code = document.createElement('span');
            code.className = codeClass;
            code.textContent = layout.label;
            const name = document.createElement('span');
            name.textContent = layout.name || layout.code;
            row.append(code, name);
            if (clickable) row.onclick = () => { closeMenu(); switchTo(index); };
            container.appendChild(row);
        });
    }

    function updateButton() {
        const layout = layouts[current];
        button.textContent = layout ? layout.label : '??';
        button.title = layout ? `Keyboard layout: ${layout.name || layout.code}` : 'Keyboard layout';
    }

    function showOsd() {
        window.__elveLastChordAt = Date.now();   // keeps Win+Space from also counting as a Win tap
        if (!layouts.length) return;
        rowsInto(osd, 'kl-row', 'kl-code', false);
        osd.style.display = 'flex';
        clearTimeout(hideTimer);
        hideTimer = setTimeout(() => { osd.style.display = 'none'; }, 1400);
    }

    // ── Backends ───────────────────────────────────────────────────────────
    // KDE: org.kde.keyboard /Layouts (kxkb, a kded module). Over dbus-next, no subprocess.
    let kdeBus = null;
    let kdeIface = null;
    async function kdeInterface() {
        if (kdeIface) return kdeIface;
        const dbus = require('dbus-next');
        if (!kdeBus) kdeBus = dbus.sessionBus();
        const object = await kdeBus.getProxyObject('org.kde.keyboard', '/Layouts');
        const iface = object.getInterface('org.kde.KeyboardLayouts');
        iface.on('layoutChanged', () => refresh(showOsd));
        iface.on('layoutListChanged', () => refresh(showOsd));
        kdeIface = iface;
        return iface;
    }

    function loadKde(callback) {
        (async () => {
            const iface = await kdeInterface();
            const list = (await iface.getLayoutsList()).map((entry, index) => ({
                id: index, code: entry[0], name: entry[2] || entry[0].toUpperCase(), label: twoLetters(entry[0], entry[2])
            }));
            if (!list.length) throw new Error('empty layout list');
            layouts = list;
            current = Number(await iface.getLayout()) || 0;
            backend = 'kde';
        })().then(() => callback(true), (error) => {
            if (!loadKde.warned) { loadKde.warned = true; console.warn('[Layout] KDE keyboard service unavailable:', error && error.message ? error.message : error); }
            kdeIface = null;
            callback(false);
        });
    }

    // KDE without a running layout service: the configured layouts are still in kxkbrc.
    function loadKxkbrc(callback) {
        try {
            const text = require('fs').readFileSync(require('path').join(process.env.HOME || '', '.config', 'kxkbrc'), 'utf8');
            const codes = ((/^LayoutList=(.*)$/m.exec(text) || [])[1] || '').split(',').map(x => x.trim()).filter(Boolean);
            const variants = ((/^VariantList=(.*)$/m.exec(text) || [])[1] || '').split(',');
            if (!codes.length) return callback(false);
            layouts = codes.map((code, i) => ({ id: i, code, name: variants[i] ? `${code.toUpperCase()} (${variants[i].trim()})` : code.toUpperCase(), label: twoLetters(code) }));
            backend = 'none';
            current = Math.min(current, layouts.length - 1);
            callback(true);
        } catch (_) { callback(false); }
    }

    function loadIbus(callback) {
        run('ibus', ['engine'], (error, out) => {
            const active = out.trim();
            if (error || !active) return callback(false);
            run('gsettings', ['get', 'org.freedesktop.ibus.general', 'preload-engines'], (e2, out2) => {
                let ids = (out2.match(/'([^']+)'/g) || []).map(s => s.slice(1, -1));
                if (!ids.length) ids = [active];
                if (!ids.includes(active)) ids.push(active);
                run('ibus', ['list-engine'], (e3, listing) => {
                    const names = {};
                    const pattern = /^\s+(\S+)\s+-\s+(.+)$/gm;
                    let match;
                    while ((match = pattern.exec(listing))) names[match[1]] = match[2].trim();
                    layouts = ids.map(id => {
                        const parts = id.split(':');
                        const isXkb = id.startsWith('xkb:');
                        const label = isXkb ? (LANG[parts[1]] || LANG[parts[3]] || twoLetters(parts[1])) : twoLetters(id, names[id]);
                        return { id, code: isXkb ? parts[1] : id, name: names[id] || id, label };
                    });
                    backend = 'ibus';
                    current = Math.max(0, ids.indexOf(active));
                    callback(true);
                });
            });
        });
    }

    function loadStatic(callback) {
        run('setxkbmap', ['-query'], (error, out) => {
            const codes = ((/layout:\s*(\S+)/.exec(out) || [])[1] || process.env.XKB_DEFAULT_LAYOUT || '').split(',').filter(Boolean);
            const variants = ((/variant:\s*(\S+)/.exec(out) || [])[1] || process.env.XKB_DEFAULT_VARIANT || '').split(',');
            layouts = codes.map((code, i) => ({ id: i, code, name: variants[i] ? `${code.toUpperCase()} (${variants[i]})` : code.toUpperCase(), label: twoLetters(code) }));
            backend = 'none';
            callback(false);
        });
    }

    function load(callback) {
        loadKde(ok => ok ? callback() : loadIbus(ok2 => ok2 ? callback() : loadKxkbrc(ok3 => ok3 ? callback() : loadStatic(callback))));
    }

    function refresh(callback) {
        load(() => { updateButton(); if (callback) callback(); });
    }

    function switchTo(index) {
        const layout = layouts[index];
        if (!layout) return;
        const done = () => setTimeout(() => refresh(showOsd), 120);
        if (backend === 'kde') {
            kdeInterface().then(iface => iface.setLayout(layout.id)).then(done, (error) => { console.warn('[Layout] switching failed:', error.message); kdeIface = null; done(); });
        }
        else if (backend === 'ibus') run('ibus', ['engine', layout.id], done);
        else { current = index; updateButton(); showOsd(); }   // compositor does the switching
    }

    function switchNext() {
        refresh(() => switchTo(layouts.length ? (current + 1) % layouts.length : 0));
    }

    // ── Menu ───────────────────────────────────────────────────────────────
    function closeMenu() { menuOpen = false; menu.style.display = 'none'; }
    function openMenu() {
        refresh(() => {
            rowsInto(menu, 'lm-row', 'lm-code', backend !== 'none');
            if (backend === 'none') {
                const note = document.createElement('div');
                note.className = 'lm-note';
                note.textContent = 'Switch with your keyboard shortcut (no layout service found).';
                menu.appendChild(note);
            }
            window.Panels.markOpened('layoutMenuID', button);
            menuOpen = true;
            menu.style.display = 'flex';
            window.Panels.place(menu, { currentTarget: button }, { gap: 14 });
        });
    }
    window.Panels.register('layoutMenuID', { el: menu, isOpen: () => menuOpen, close: closeMenu });
    button.addEventListener('click', () => { if (menuOpen) closeMenu(); else openMenu(); });
    button.addEventListener('contextmenu', (event) => { event.preventDefault(); switchNext(); });

    // ── Change notifications ───────────────────────────────────────────────
    // KDE announces changes through the layoutChanged signal (see kdeInterface).
    // ibus has no signal that is cheap to listen to: ask now and then (the button text only).
    setInterval(() => { if (backend === 'ibus') refresh(); }, 3000);

    window.Shortcuts.on('layout', switchNext);
    window.Shortcuts.on('layout-show', () => refresh(() => {
        if (backend === 'none' && layouts.length) current = (current + 1) % layouts.length;   // compositor switched
        updateButton(); showOsd();
    }));

    refresh();
})();
