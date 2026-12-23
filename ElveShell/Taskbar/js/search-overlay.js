// search-overlay.js — full-screen search: apps first, then files.
(function () {
    const overlay = document.getElementById('searchOverlayID');
    if (!overlay) return;

    const fs = require('fs');
    const path = require('path');
    const { execFile } = require('child_process');

    overlay.innerHTML = `
        <div id="searchInnerID" style="width:25%">
            <input type="text" id="searchOverlayInputID" placeholder="Search apps, files…" autocomplete="off">
            <div id="searchResultsID" style="max-height:60vh;overflow-y:auto"></div>
        </div>`;
    Object.assign(overlay.style, {
        position: 'fixed', background: 'rgba(0,0,0,0.5)', display: 'none',
        paddingTop: '120px', zIndex: '99999'
    });

    const input = document.getElementById('searchOverlayInputID');
    const resultsEl = document.getElementById('searchResultsID');
    const inner = document.getElementById('searchInnerID');
    let isOpen = false;
    let debounce = null;
    let currentSearch = null;

    function open() {
        if (isOpen) return;
        isOpen = true;
        window.Panels.markOpened('searchOverlayID');
        overlay.style.display = 'flex';
        input.value = '';
        resultsEl.innerHTML = '';
        window.Panels.requestShellFocus(input);
    }

    function close() {
        if (!isOpen) return;
        isOpen = false;
        overlay.style.display = 'none';
        if (currentSearch) currentSearch.aborted = true;
    }

    window.Panels.register('searchOverlayID', { el: overlay, isOpen: () => isOpen, close });
    window.openSearch = () => (isOpen ? close() : open());
    window.closeSearch = close;

    // Only a click on the dim backdrop closes; clicks on the input or results never do.
    overlay.addEventListener('pointerdown', (event) => {
        if (!inner.contains(event.target)) close();
    });

    input.addEventListener('input', () => {
        clearTimeout(debounce);
        debounce = setTimeout(() => runSearch(input.value.trim()), 150);
    });

    input.addEventListener('keydown', (event) => {
        if (event.key !== 'Enter') return;
        const first = resultsEl.querySelector('[data-first]');
        if (first) { first.click(); return; }
        const typed = input.value.trim();
        if (typed) { window.launchShellCommand(typed); close(); }
    });

    // ── Data ────────────────────────────────────────────────────────────────
    const appDirs = window.elveDesktopDirs ? window.elveDesktopDirs() : [
        '/usr/share/applications',
        '/usr/local/share/applications',
        path.join(process.env.HOME || '', '.local/share/applications'),
        '/var/lib/flatpak/exports/share/applications',
        path.join(process.env.HOME || '', '.local/share/flatpak/exports/share/applications'),
    ];

    function desktopField(content, key) {
        const match = content.match(new RegExp(`^${key}=(.+)`, 'm'));
        return match ? match[1].trim() : '';
    }

    function findApps(term) {
        if (window.ELVE_WIN) {
            return window.ELVE_WIN.apps.scan()
                .filter(a => a.name.toLowerCase().includes(term))
                .slice(0, 6).map(a => ({ name: a.name, exec: a.exec, id: a.id, icon: a.iconPath, info: a }));
        }
        const results = [];
        const seen = new Set();
        for (const dir of appDirs) {
            let names;
            try { names = fs.readdirSync(dir); } catch (_) { continue; }
            for (const file of names) {
                if (!file.endsWith('.desktop') || seen.has(file)) continue;
                try {
                    const content = fs.readFileSync(path.join(dir, file), 'utf8');
                    const name = desktopField(content, 'Name');
                    const exec = desktopField(content, 'Exec').replace(/%[a-zA-Z]/g, '').trim();
                    if (!name || !exec || desktopField(content, 'NoDisplay').toLowerCase() === 'true') continue;
                    if (!name.toLowerCase().includes(term) && !file.toLowerCase().includes(term)) continue;
                    seen.add(file);
                    results.push({ name, exec, id: file.replace(/\.desktop$/, ''), icon: desktopField(content, 'Icon') });
                } catch (_) {}
            }
        }
        return results.slice(0, 6);
    }

    function iconUrl(icon) {
        if (!icon) return null;
        try {
            const resolved = window.findIconPath?.(icon);
            if (resolved) return `file://${resolved}`;
        } catch (_) {}
        if (/^[A-Za-z]:[\\/]/.test(icon)) return 'file:///' + icon.replace(/\\/g, '/');
        return icon.startsWith('/') ? `file://${icon}` : null;
    }

    function runSearch(term) {
        if (currentSearch) currentSearch.aborted = true;
        resultsEl.innerHTML = '';
        if (!term) return;
        const search = currentSearch = { aborted: false };
        const lower = term.toLowerCase();

        const apps = findApps(lower);
        addSection('Apps', apps.map(app => ({
            icon: iconUrl(app.icon),
            label: app.name,
            sub: app.exec,
            action: () => {
                if (window.ELVE_WIN) window.ELVE_WIN.apps.launch(app.info);
                else window.launchShellCommand(`gtk-launch ${JSON.stringify(app.id)} 2>/dev/null || ${app.exec}`);
                close();
            }
        })));

        if (window.ELVE_WIN) {   // file search: PowerShell over the user profile (Windows Search index not required)
            const safe = term.replace(/[\[\]*?`'"$]/g, '');
            if (!safe) return;
            window.ELVE_WIN.system.ps(`Get-ChildItem -LiteralPath $env:USERPROFILE -Recurse -Depth 4 -ErrorAction SilentlyContinue -Filter '*${safe}*' | Select-Object -First 12 -ExpandProperty FullName`,
                (_e, out) => { if (!search.aborted) showFiles(out); });
            return;
        }
        // Terms are passed as argv (no shell), so they cannot inject commands.
        execFile('locate', ['-i', '-l', '15', '--', term], { timeout: 4000 }, (error, stdout) => {
            if (search.aborted) return;
            if (error) {
                execFile('find', [process.env.HOME || '/', '-maxdepth', '5', '-iname', `*${term}*`, '-not', '-path', '*/.*'],
                    { timeout: 4000 }, (_e, out) => { if (!search.aborted) showFiles(out); });
                return;
            }
            showFiles(stdout);
        });

        function showFiles(output) {
            const files = String(output || '').split(/\r?\n/).filter(Boolean).slice(0, 12);
            if (!files.length) return;
            addSection('Files', files.map(file => ({
                icon: null,
                label: path.basename(file),
                sub: path.dirname(file),
                action: () => {
                    if (window.ELVE_WIN) window.ELVE_WIN.apps.openPath(file); else execFile('xdg-open', [file], { env: window.cleanEnv() }, () => {});
                    close();
                }
            })));
        }
    }

    function addSection(title, items) {
        const section = document.createElement('div');
        section.style.cssText = 'margin-bottom:12px';
        const header = document.createElement('div');
        header.style.cssText = 'color:rgba(255,255,255,0.4);font-size:11px;text-transform:uppercase;letter-spacing:.08em;margin-bottom:6px;padding:0 4px';
        header.textContent = title;
        section.appendChild(header);

        if (!items.length) {
            const empty = document.createElement('div');
            empty.style.cssText = 'color:rgba(255,255,255,0.25);font-size:13px;padding:8px 12px';
            empty.textContent = 'No results';
            section.appendChild(empty);
        }

        for (const item of items) {
            const row = document.createElement('div');
            if (!resultsEl.querySelector('[data-first]') && !section.querySelector('[data-first]')) row.dataset.first = '1';
            row.style.cssText = 'display:flex;align-items:center;gap:12px;padding:8px 12px;border-radius:8px;cursor:pointer;transition:background .12s';
            row.onmouseenter = () => { row.style.background = 'rgba(255,255,255,0.1)'; };
            row.onmouseleave = () => { row.style.background = ''; };
            row.onclick = item.action;

            const badge = document.createElement('div');
            badge.style.cssText = 'width:28px;height:28px;flex-shrink:0;background:rgba(255,255,255,0.06);border-radius:6px;display:flex;align-items:center;justify-content:center;font-size:14px;color:white';
            badge.textContent = item.label.charAt(0);
            if (item.icon) {
                const img = document.createElement('img');
                img.src = item.icon;
                img.style.cssText = 'width:28px;height:28px;object-fit:contain;flex-shrink:0';
                img.onerror = () => img.replaceWith(badge);
                row.appendChild(img);
            } else {
                row.appendChild(badge);
            }

            const text = document.createElement('div');
            text.style.cssText = 'flex:1;min-width:0';
            const name = document.createElement('div');
            name.style.cssText = 'color:white;font-size:14px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis';
            name.textContent = item.label;
            const sub = document.createElement('div');
            sub.style.cssText = 'color:rgba(255,255,255,0.4);font-size:11px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:1px';
            sub.textContent = item.sub || '';
            text.append(name, sub);
            row.appendChild(text);
            section.appendChild(row);
        }
        resultsEl.appendChild(section);
    }
})();
