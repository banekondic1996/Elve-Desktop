// input-region-backend.js — picks how the taskbar's click-through region reaches the compositor.
//
//   x11      native addon (XShape input shape) on the Chromium window. Also used under XWayland,
//            where Xwayland turns the X11 input shape into the wl_surface input region.
//   wayland  native Wayland: Chromium owns the wl_surface in its browser process and NW.js has no
//            API for it, so the launcher routes NW.js through native/bin/elve-wl-relay, which
//            injects wl_surface.set_input_region. This module just sends it the rectangles.
//
// window.ELVE_INPUT_REGION = { platform, kind, pixelRatio, createNative(): {setInputRegion}|null }
(function () {
  const fs = require('fs');
  const net = require('net');

  // Which Ozone platform is this Chromium running? The launcher exports ELVE_OZONE; if NW.js was
  // started by hand, look at its command line and finally at the session.
  function detectPlatform() {
    const fromEnv = (process.env.ELVE_OZONE || '').toLowerCase();
    if (fromEnv === 'x11' || fromEnv === 'wayland') return fromEnv;
    let args = [];
    try { args = args.concat(nw.App.fullArgv || [], nw.App.argv || []); } catch (_) {}
    try { args = args.concat(String(nw.App.manifest['chromium-args'] || '').split(/\s+/)); } catch (_) {}
    args = args.concat(process.argv || []);
    for (let i = args.length - 1; i >= 0; i--) {
      const m = /^--ozone-platform=(x11|wayland)$/.exec(args[i] || '');
      if (m) return m[1];
    }
    // Nothing explicit: a Wayland session without DISPLAY can only be native Wayland.
    if (process.env.XDG_SESSION_TYPE === 'wayland' && !process.env.DISPLAY) return 'wayland';
    return 'x11';
  }

  // Windows: transparent NW.js windows are click-through by themselves, nothing to do.
  if (process.platform === 'win32') {
    window.ELVE_INPUT_REGION = { platform: 'win32', kind: 'none', pixelRatio: 1, startDelayMs: 0, createNative: () => null };
    return;
  }

  const platform = detectPlatform();

  // NW.js was started with WAYLAND_DISPLAY pointing at the relay. Everything the shell launches
  // from here on (and its helper processes) must talk to the real compositor.
  const realDisplay = process.env.ELVE_REAL_WAYLAND_DISPLAY;
  if (realDisplay && /^elve-wl-/.test(process.env.WAYLAND_DISPLAY || '')) process.env.WAYLAND_DISPLAY = realDisplay;

  function createX11() {
    let native = null;
    try {
      native = require('./native/nw-input-region/build/Release/nw_input_region.node');
    } catch (error) {
      console.warn('[Shell] X11 input-region addon unavailable:', error.message);
      return null;
    }
    // The X11 window belongs to the Chromium browser process, the parent of this renderer.
    native.setPID(process.ppid);
    return { setInputRegion: rects => native.setInputRegion(rects) };
  }

  // Blur behind the input region (KWin): wanted state is kept here and sent to the relay once connected.
  let wantBlur = false, sendBlur = () => {};
  function createWayland() {
    const ctlPath = process.env.ELVE_WL_CTL;
    if (!ctlPath || !fs.existsSync(ctlPath)) {
      console.warn('[Shell] Wayland input region unavailable: the relay control socket is missing' +
        (ctlPath ? ` (${ctlPath})` : ' (ELVE_WL_CTL not set; start through scripts/start-nw.js)') +
        '. The fullscreen taskbar window will capture all clicks.');
      return null;
    }
    let socket = null, connected = false, last = null, retry = null, replies = '';
    const line = rects => 'region ' + rects.map(r => `${r.x},${r.y},${r.w},${r.h}`).join(';') + '\n';
    function connect() {
      socket = net.createConnection(ctlPath);
      socket.setEncoding('utf8');
      socket.on('connect', () => { connected = true; if (last !== null) socket.write(last); socket.write('blur ' + (wantBlur ? 'on' : 'off') + '\n'); });
      socket.on('data', d => { replies += d; if (/^err/m.test(replies)) console.warn('[Shell] wl-relay:', replies.trim()); replies = ''; });
      const drop = () => {
        connected = false; socket = null;
        if (!retry) retry = setTimeout(() => { retry = null; if (fs.existsSync(ctlPath)) connect(); }, 1000);
      };
      socket.on('error', drop);
      socket.on('close', drop);
    }
    sendBlur = () => { if (connected && socket) socket.write('blur ' + (wantBlur ? 'on' : 'off') + '\n'); };
    connect();
    // One-time health report, so a missing target surface is visible in the log.
    setTimeout(() => {
      if (!connected) return;
      const probe = net.createConnection(ctlPath);
      probe.setEncoding('utf8');
      probe.on('connect', () => probe.write('status\n'));
      probe.on('data', d => {
        console.log('[Shell] wl-relay status:', String(d).trim());
        if (/target=0/.test(d)) console.warn('[Shell] wl-relay has not found the taskbar surface (window title must be "top"; ELVE_WL_TITLE overrides, "*" matches any)');
        probe.end();
      });
      probe.on('error', () => {});
    }, 6000);
    return {
      setInputRegion(rects) {
        last = line(rects || []);
        if (connected && socket) socket.write(last);
      }
    };
  }

  window.ELVE_INPUT_REGION = {
    platform,
    kind: platform === 'wayland' ? 'wayland-relay' : 'x11',
    // Wayland surface coordinates are logical (CSS px at 100% zoom); X11 windows are in device pixels.
    pixelRatio: platform === 'wayland' ? 1 : (window.devicePixelRatio || 1),
    startDelayMs: platform === 'wayland' ? 1500 : 4000,
    // Blur works on native Wayland (KWin) through the relay; elsewhere it is a no-op returning false.
    setBlur(on) { wantBlur = !!on; sendBlur(); return platform === 'wayland'; },
    createNative: () => (platform === 'wayland' ? createWayland() : createX11())
  };
  console.log(`[Shell] display platform: ${platform}, input region backend: ${window.ELVE_INPUT_REGION.kind}`);
})();
