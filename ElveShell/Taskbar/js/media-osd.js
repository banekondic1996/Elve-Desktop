// media-osd.js — optional volume popup with media controls (MPRIS).
// Shows the most recently playing player's cover, title and artist with previous / play-pause /
// next, plus the SYSTEM volume slider (not the application's). Enabled from Taskbar settings
// (localStorage 'elveMediaOsd', on unless set to '0'). shell-additions.js calls MediaOSD.show(volume) instead of
// drawing its plain volume bar, and passes MediaOSD.onVolume so the slider here sets the volume.
(function () {
  const MPRIS_PREFIX = 'org.mpris.MediaPlayer2.';
  const players = new Map();     // bus name -> { name, status, meta, iface, lastActive }
  let bus = null, started = false, dbusIface = null;
  let card = null, hideTimer = null, hovered = false, volumeSetter = null;

  const enabled = () => { try { return localStorage.getItem('elveMediaOsd') !== '0'; } catch (_) { return true; } };
  const val = (v) => (v && typeof v === 'object' && 'value' in v) ? v.value : v;

  // ── MPRIS ──────────────────────────────────────────────────────────────
  function readMeta(raw) {
    const m = {};
    const src = val(raw) || {};
    Object.keys(src).forEach(k => { m[k] = val(src[k]); });
    const artist = Array.isArray(m['xesam:artist']) ? m['xesam:artist'].map(val).join(', ') : (m['xesam:artist'] || '');
    return { title: m['xesam:title'] || '', artist, art: m['mpris:artUrl'] || '' };
  }
  async function addPlayer(name) {
    if (players.has(name) || !bus) return;
    const entry = { name, status: 'Stopped', meta: { title: '', artist: '', art: '' }, lastActive: 0, iface: null };
    players.set(name, entry);
    try {
      const obj = await bus.getProxyObject(name, '/org/mpris/MediaPlayer2');
      const props = obj.getInterface('org.freedesktop.DBus.Properties');
      entry.iface = obj.getInterface('org.mpris.MediaPlayer2.Player');
      const apply = (changed) => {
        if (changed.PlaybackStatus) {
          entry.status = String(val(changed.PlaybackStatus));
          if (entry.status === 'Playing') entry.lastActive = Date.now();
        }
        if (changed.Metadata) { entry.meta = readMeta(changed.Metadata); if (entry.meta.title) entry.lastActive = Math.max(entry.lastActive, Date.now()); }
        if (card && card.style.display !== 'none') render();
      };
      props.on('PropertiesChanged', (iface, changed) => { if (iface === 'org.mpris.MediaPlayer2.Player') apply(changed); });
      const all = await props.GetAll('org.mpris.MediaPlayer2.Player');
      apply(all);
      if (entry.status === 'Playing') entry.lastActive = Date.now();
    } catch (error) { players.delete(name); }
  }
  async function start() {
    if (started) return;
    started = true;
    try {
      const dbus = require('dbus-next');
      bus = dbus.sessionBus();
      const obj = await bus.getProxyObject('org.freedesktop.DBus', '/org/freedesktop/DBus');
      dbusIface = obj.getInterface('org.freedesktop.DBus');
      dbusIface.on('NameOwnerChanged', (name, oldOwner, newOwner) => {
        if (!name.startsWith(MPRIS_PREFIX)) return;
        if (newOwner) addPlayer(name); else players.delete(name);
      });
      (await dbusIface.ListNames()).filter(n => n.startsWith(MPRIS_PREFIX)).forEach(addPlayer);
    } catch (error) {
      started = false;
      console.warn('[MediaOSD] MPRIS unavailable:', error.message);
    }
  }
  function current() {
    let best = null;
    for (const p of players.values()) {
      if (!p.iface) continue;
      if (!best) { best = p; continue; }
      const rank = (x) => (x.status === 'Playing' ? 2 : 0) * 1e15 + x.lastActive;
      if (rank(p) > rank(best)) best = p;
    }
    return best;
  }

  // ── Card ───────────────────────────────────────────────────────────────
  const ICON = {
    prev: '<svg viewBox="0 0 24 24"><path d="M6 5h2v14H6zM20 5v14L9 12z"/></svg>',
    next: '<svg viewBox="0 0 24 24"><path d="M16 5h2v14h-2zM4 5v14l11-7z"/></svg>',
    play: '<svg viewBox="0 0 24 24"><path d="M8 5v14l11-7z"/></svg>',
    pause: '<svg viewBox="0 0 24 24"><path d="M7 5h4v14H7zM13 5h4v14h-4z"/></svg>',
    note: '<svg viewBox="0 0 24 24"><path d="M9 18V6l11-2v12" fill="none" stroke="currentColor" stroke-width="2"/><circle cx="6.5" cy="18" r="2.5"/><circle cx="17.5" cy="16" r="2.5"/></svg>'
  };
  function build() {
    const style = document.createElement('style');
    style.textContent = `
      #mediaOSD{position:fixed;left:50%;bottom:90px;transform:translateX(-50%);display:none;align-items:center;gap:12px;padding:13px 14px;width:340px;max-width:96vw;box-sizing:border-box;border-radius:18px;background:rgba(14,14,16,.94);border:1px solid rgba(255,255,255,.14);box-shadow:0 14px 44px rgba(0,0,0,.6);z-index:2147483001;color:#fff;font:12px system-ui,sans-serif;backdrop-filter:blur(20px);user-select:none}
      #mediaOSD .mo-art{width:66px;height:66px;border-radius:11px;object-fit:cover;flex:none;background:#2b2d31;display:flex;align-items:center;justify-content:center;color:rgba(255,255,255,.5)}
      #mediaOSD .mo-art svg{width:28px;height:28px;fill:currentColor}
      #mediaOSD .mo-body{flex:1;min-width:0}
      #mediaOSD .mo-title{font-size:14px;font-weight:700;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
      #mediaOSD .mo-artist{font-size:11px;color:rgba(255,255,255,.6);margin-top:1px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
      #mediaOSD .mo-row{display:flex;align-items:center;gap:6px;margin-top:9px}
      #mediaOSD .mo-btn{width:22px;height:22px;border:0;border-radius:50%;background:transparent;color:#fff;cursor:pointer;display:flex;align-items:center;justify-content:center;padding:0;flex:none}
      #mediaOSD .mo-btn:hover{background:rgba(255,255,255,.12)}
      #mediaOSD .mo-btn svg{width:13px;height:13px;fill:currentColor}
      #mediaOSD .mo-btn.main{width:29px;height:29px;background:#fff;color:#111}
      #mediaOSD .mo-btn.main:hover{background:#e6e6e6}
      #mediaOSD .mo-btn.main svg{width:15px;height:15px}
      #mediaOSD .mo-btn:disabled{opacity:.35;cursor:default}
      #mediaOSD .mo-slider{position:relative;flex:1;min-width:40px;height:16px;display:flex;align-items:center;margin-left:4px}
      #mediaOSD .mo-track{position:absolute;left:0;right:0;height:4px;border-radius:999px;background:rgba(255,255,255,.22);overflow:hidden;pointer-events:none}
      #moFill{height:100%;width:50%;border-radius:inherit;background:#fff}
      #moSlider{position:relative;z-index:1;width:100%;height:16px;margin:0;appearance:none;background:transparent;cursor:pointer}
      #moSlider::-webkit-slider-runnable-track{height:4px;background:transparent}
      #moSlider::-webkit-slider-thumb{appearance:none;width:11px;height:11px;margin-top:-3.5px;border-radius:50%;border:2px solid #fff;background:#222;box-shadow:0 1px 4px #000}
      #mediaOSD .mo-val{width:28px;font-size:11px;text-align:right;font-variant-numeric:tabular-nums;color:rgba(255,255,255,.85)}`;
    document.head.appendChild(style);
    card = document.createElement('div');
    card.id = 'mediaOSD';
    card.innerHTML = `
      <div class="mo-art" id="moArt"></div>
      <div class="mo-body">
        <div class="mo-title" id="moTitle"></div>
        <div class="mo-artist" id="moArtist"></div>
        <div class="mo-row">
          <button class="mo-btn" id="moPrev" title="Previous">${ICON.prev}</button>
          <button class="mo-btn main" id="moPlay" title="Play / pause">${ICON.pause}</button>
          <button class="mo-btn" id="moNext" title="Next">${ICON.next}</button>
          <div class="mo-slider"><div class="mo-track"><div id="moFill"></div></div><input id="moSlider" type="range" min="0" max="150" value="50" aria-label="Volume"></div>
          <span class="mo-val" id="moVal">50%</span>
        </div>
      </div>`;
    document.body.appendChild(card);
    const call = (fn) => { const p = current(); if (p && p.iface && p.iface[fn]) p.iface[fn]().catch(() => {}); schedule(); };
    card.querySelector('#moPrev').onclick = () => call('Previous');
    card.querySelector('#moNext').onclick = () => call('Next');
    card.querySelector('#moPlay').onclick = () => call('PlayPause');
    const slider = card.querySelector('#moSlider');
    slider.addEventListener('input', () => {
      const v = Number(slider.value);
      card.querySelector('#moVal').textContent = v + '%';
      card.querySelector('#moFill').style.width = (v / 150 * 100) + '%';
      if (volumeSetter) volumeSetter(v);
      clearTimeout(hideTimer);
    });
    slider.addEventListener('change', schedule);
    card.addEventListener('mouseenter', () => { hovered = true; clearTimeout(hideTimer); });
    card.addEventListener('mouseleave', () => { hovered = false; schedule(); });
  }
  function schedule() {
    clearTimeout(hideTimer);
    if (!hovered) hideTimer = setTimeout(hide, 3500);
  }
  function hide() { if (card) card.style.display = 'none'; }

  let shownVolume = 50;
  function render() {
    if (!card) return;
    const p = current();
    const art = card.querySelector('#moArt');
    const title = card.querySelector('#moTitle'), artist = card.querySelector('#moArtist');
    const has = !!(p && (p.meta.title || p.status !== 'Stopped'));
    title.textContent = has ? (p.meta.title || 'Unknown title') : 'Nothing playing';
    artist.textContent = has ? (p.meta.artist || p.name.slice(MPRIS_PREFIX.length).split('.')[0]) : '';
    const url = has ? p.meta.art : '';
    if (url) {
      if (art.dataset.src !== url) {
        art.dataset.src = url;
        art.innerHTML = '';
        const img = document.createElement('img');
        img.style.cssText = 'width:100%;height:100%;border-radius:11px;object-fit:cover';
        img.onerror = () => { art.innerHTML = ICON.note; art.dataset.src = ''; };
        img.src = url;
        art.appendChild(img);
      }
    } else if (art.dataset.src !== '') { art.dataset.src = ''; art.innerHTML = ICON.note; }
    card.querySelector('#moPlay').innerHTML = (p && p.status === 'Playing') ? ICON.pause : ICON.play;
    ['#moPrev', '#moPlay', '#moNext'].forEach(sel => { card.querySelector(sel).disabled = !p; });
    card.querySelector('#moSlider').value = shownVolume;
    card.querySelector('#moVal').textContent = shownVolume + '%';
    card.querySelector('#moFill').style.width = (shownVolume / 150 * 100) + '%';
  }

  window.MediaOSD = {
    enabled,
    setVolumeSetter(fn) { volumeSetter = fn; },
    show(volume) {
      start();
      if (!card) build();
      shownVolume = Math.max(0, Math.min(150, Math.round(Number(volume))));
      render();
      card.style.display = 'flex';
      schedule();
    },
    hide
  };
  // Start collecting players as soon as the feature is on, so "latest playing" is known when needed.
  if (enabled()) start();
})();
