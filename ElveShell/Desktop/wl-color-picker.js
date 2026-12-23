// wl-color-picker.js — in-page replacement for <input type="color"> on native Wayland.
// Chromium's colour chooser is a separate popup surface; on Wayland it escapes the
// (fullscreen, transparent) shell window and appears in the wrong place. This opens a small
// in-page picker instead and fires the usual input/change events on the original element.
// Active only on native Wayland (or ELVE_CUSTOM_PICKER=1); on X11 the native chooser is untouched.
(function () {
  let env = {};
  try { env = process.env || {}; } catch (_) {}
  const nativeWayland = env.ELVE_OZONE === 'wayland' ||
    (!env.ELVE_OZONE && env.XDG_SESSION_TYPE === 'wayland' && !env.DISPLAY);
  if (!nativeWayland && env.ELVE_CUSTOM_PICKER !== '1') return;

  const SWATCHES = ['#ffffff', '#b0b0b0', '#4a9eff', '#7c5cff', '#2bb673', '#f5c542', '#ff8a3d', '#e5484d', '#000000'];
  let popup = null, target = null;

  const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
  function hexToHsv(hex) {
    const m = /^#?([0-9a-f]{6})$/i.exec(hex || ''); if (!m) return { h: 210, s: .6, v: 1 };
    const n = parseInt(m[1], 16), r = (n >> 16 & 255) / 255, g = (n >> 8 & 255) / 255, b = (n & 255) / 255;
    const max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min;
    let h = 0;
    if (d) h = max === r ? ((g - b) / d) % 6 : max === g ? (b - r) / d + 2 : (r - g) / d + 4;
    return { h: (h * 60 + 360) % 360, s: max ? d / max : 0, v: max };
  }
  function hsvToHex(h, s, v) {
    const f = (n) => { const k = (n + h / 60) % 6; return v - v * s * Math.max(0, Math.min(k, 4 - k, 1)); };
    return '#' + [f(5), f(3), f(1)].map(x => Math.round(x * 255).toString(16).padStart(2, '0')).join('');
  }

  function close() { if (popup) popup.remove(); popup = null; target = null; }

  function open(input) {
    close();
    target = input;
    const hsv = hexToHsv(input.value);
    popup = document.createElement('div');
    popup.className = 'elve-color-popup';
    popup.style.cssText = 'position:fixed;z-index:2147483647;width:224px;padding:10px;border-radius:12px;background:#2b2d31;color:#fff;font:12px system-ui,sans-serif;border:1px solid rgba(255,255,255,.18);box-shadow:0 10px 30px rgba(0,0,0,.5);user-select:none';
    popup.innerHTML = '<canvas width="204" height="120" style="width:204px;height:120px;border-radius:8px;cursor:crosshair;display:block"></canvas>' +
      '<input type="range" min="0" max="360" step="1" style="width:204px;margin:8px 0 6px;display:block">' +
      '<div style="display:flex;gap:6px;align-items:center"><span class="sw" style="width:26px;height:26px;border-radius:6px;border:1px solid rgba(255,255,255,.3)"></span>' +
      '<input type="text" maxlength="7" spellcheck="false" style="flex:1;min-width:0;background:rgba(255,255,255,.08);border:1px solid rgba(255,255,255,.2);color:#fff;border-radius:6px;padding:5px 8px;font:inherit;user-select:text"></div>' +
      '<div class="sws" style="display:flex;gap:5px;margin-top:8px;flex-wrap:wrap"></div>';
    document.body.appendChild(popup);

    const canvas = popup.querySelector('canvas'), ctx = canvas.getContext('2d');
    const hue = popup.querySelector('input[type=range]'), hexBox = popup.querySelector('input[type=text]');
    const sw = popup.querySelector('.sw'), sws = popup.querySelector('.sws');
    hue.value = Math.round(hsv.h);

    function paint() {
      ctx.fillStyle = hsvToHex(hsv.h, 1, 1); ctx.fillRect(0, 0, 204, 120);
      let g = ctx.createLinearGradient(0, 0, 204, 0); g.addColorStop(0, '#fff'); g.addColorStop(1, 'rgba(255,255,255,0)');
      ctx.fillStyle = g; ctx.fillRect(0, 0, 204, 120);
      g = ctx.createLinearGradient(0, 0, 0, 120); g.addColorStop(0, 'rgba(0,0,0,0)'); g.addColorStop(1, '#000');
      ctx.fillStyle = g; ctx.fillRect(0, 0, 204, 120);
      const x = hsv.s * 204, y = (1 - hsv.v) * 120;
      ctx.beginPath(); ctx.arc(x, y, 5, 0, 7); ctx.strokeStyle = '#fff'; ctx.lineWidth = 2; ctx.stroke();
      ctx.beginPath(); ctx.arc(x, y, 6.5, 0, 7); ctx.strokeStyle = 'rgba(0,0,0,.5)'; ctx.lineWidth = 1; ctx.stroke();
    }
    function commit(fireChange) {
      const hex = hsvToHex(hsv.h, hsv.s, hsv.v);
      sw.style.background = hex; hexBox.value = hex; paint();
      if (!target) return;
      target.value = hex;
      target.dispatchEvent(new Event('input', { bubbles: true, composed: true }));
      if (fireChange) target.dispatchEvent(new Event('change', { bubbles: true, composed: true }));
    }
    function pick(e) {
      const r = canvas.getBoundingClientRect();
      hsv.s = clamp((e.clientX - r.left) / r.width, 0, 1);
      hsv.v = 1 - clamp((e.clientY - r.top) / r.height, 0, 1);
      commit(false);
    }
    canvas.addEventListener('pointerdown', (e) => {
      canvas.setPointerCapture(e.pointerId); pick(e);
      const move = (ev) => pick(ev);
      const up = () => { canvas.removeEventListener('pointermove', move); canvas.removeEventListener('pointerup', up); commit(true); };
      canvas.addEventListener('pointermove', move); canvas.addEventListener('pointerup', up);
    });
    hue.addEventListener('input', () => { hsv.h = Number(hue.value); commit(false); });
    hue.addEventListener('change', () => commit(true));
    hexBox.addEventListener('change', () => {
      if (!/^#[0-9a-f]{6}$/i.test(hexBox.value)) return;
      Object.assign(hsv, hexToHsv(hexBox.value)); hue.value = Math.round(hsv.h); commit(true);
    });
    SWATCHES.forEach(c => {
      const b = document.createElement('i');
      b.style.cssText = 'width:18px;height:18px;border-radius:50%;cursor:pointer;border:1px solid rgba(255,255,255,.35);background:' + c;
      b.addEventListener('click', () => { Object.assign(hsv, hexToHsv(c)); hue.value = Math.round(hsv.h); commit(true); });
      sws.appendChild(b);
    });
    commit(false);

    const r = input.getBoundingClientRect(), pw = 224 + 22, ph = 262;
    let left = clamp(r.left, 8, window.innerWidth - pw - 8);
    let top = r.bottom + 6; if (top + ph > window.innerHeight - 8) top = Math.max(8, r.top - ph - 6);
    popup.style.left = left + 'px'; popup.style.top = top + 'px';
  }

  // <select> drop-downs are popup surfaces too: replace them with an in-page list.
  let listEl = null;
  function closeList() { if (listEl) listEl.remove(); listEl = null; }
  function openSelect(sel) {
    closeList(); close();
    listEl = document.createElement('div');
    listEl.className = 'elve-color-popup';
    const r = sel.getBoundingClientRect();
    listEl.style.cssText = 'position:fixed;z-index:2147483647;min-width:' + Math.max(r.width, 120) + 'px;max-height:260px;overflow:auto;padding:4px;border-radius:10px;background:#2b2d31;color:#fff;font:13px system-ui,sans-serif;border:1px solid rgba(255,255,255,.18);box-shadow:0 10px 30px rgba(0,0,0,.5)';
    Array.from(sel.options).forEach(opt => {
      const row = document.createElement('div');
      row.textContent = opt.textContent;
      row.style.cssText = 'padding:7px 12px;border-radius:6px;cursor:pointer;' + (opt.selected ? 'background:rgba(255,255,255,.14)' : '');
      row.onmouseenter = () => { row.style.background = 'rgba(255,255,255,.1)'; };
      row.onmouseleave = () => { row.style.background = opt.selected ? 'rgba(255,255,255,.14)' : ''; };
      row.onclick = () => {
        sel.value = opt.value; closeList();
        sel.dispatchEvent(new Event('input', { bubbles: true, composed: true }));
        sel.dispatchEvent(new Event('change', { bubbles: true, composed: true }));
      };
      listEl.appendChild(row);
    });
    document.body.appendChild(listEl);
    const h = listEl.offsetHeight;
    let top = r.bottom + 4; if (top + h > window.innerHeight - 8) top = Math.max(8, r.top - h - 4);
    listEl.style.left = clamp(r.left, 8, window.innerWidth - listEl.offsetWidth - 8) + 'px';
    listEl.style.top = top + 'px';
  }
  document.addEventListener('mousedown', (e) => {
    const t = (e.composedPath && e.composedPath()[0]) || e.target;
    if (t && t.tagName === 'SELECT' && !t.multiple && !t.disabled) { e.preventDefault(); e.stopPropagation(); t.focus?.(); openSelect(t); }
  }, true);
  document.addEventListener('pointerdown', (e) => {
    if (!listEl) return;
    const path = e.composedPath ? e.composedPath() : [e.target];
    if (!path.includes(listEl)) closeList();
  }, true);

  document.addEventListener('click', (e) => {
    const t = (e.composedPath && e.composedPath()[0]) || e.target;
    if (t && t.tagName === 'INPUT' && t.type === 'color') { e.preventDefault(); e.stopPropagation(); open(t); }
  }, true);
  document.addEventListener('pointerdown', (e) => {
    if (!popup) return;
    const path = e.composedPath ? e.composedPath() : [e.target];
    if (path.includes(popup) || path.includes(target)) return;
    close();
  }, true);
  document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && popup) { e.stopPropagation(); close(); } }, true);
})();
