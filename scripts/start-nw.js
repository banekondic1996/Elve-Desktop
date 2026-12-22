// Starts the Desktop and Taskbar NW.js apps and reports clearly if either fails.
// Each app's output goes to ~/.cache/elve/<app>.log (and the tail is printed on failure).
const { spawn } = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

const root = path.resolve(__dirname, '..');
const logDir = path.join(os.homedir(), '.cache', 'elve');
fs.mkdirSync(logDir, { recursive: true });

// The NW.js binary itself, not the npm wrapper script (the wrapper hides the real error).
function findNw() {
  const exe = process.platform === 'win32' ? 'nw.exe' : 'nw';
  const candidates = [
    process.env.NW_BIN,
    path.join(root, 'node_modules', 'nw', 'nwjs', exe),
    path.join(root, 'node_modules', 'nw', exe),
    ...String(process.env.PATH || '').split(path.delimiter).flatMap(dir => [path.join(dir, 'nw'), path.join(dir, 'nwjs')])
  ];
  return candidates.find(candidate => candidate && fs.existsSync(candidate));
}

// Variables inherited from an Electron / VS Code terminal confuse Chromium-based apps
// (ELECTRON_RUN_AS_NODE turns them into plain node), and every app the shell launches
// would inherit them.

// If XDG_RUNTIME_DIR belongs to another user (e.g. NW.js was started from a session of uid 1002
// while running as uid 1000), pactl, D-Bus and Wayland all fail with "not owned by us". Point the
// variables at this user's own runtime directory.
function fixRuntimeEnv(env, log) {
  try {
    const uid = typeof process.getuid === 'function' ? process.getuid() : null;
    if (uid === null) return;
    const owned = (dir) => { try { return !!dir && require('fs').statSync(dir).uid === uid; } catch (_) { return false; } };
    const current = env.XDG_RUNTIME_DIR;
    if (owned(current)) return;
    const own = `/run/user/${uid}`;
    if (!owned(own)) { if (log) log(`XDG_RUNTIME_DIR=${current || '(unset)'} is not owned by uid ${uid} and ${own} does not exist`); return; }
    if (log) log(`XDG_RUNTIME_DIR=${current || '(unset)'} is not owned by uid ${uid}; using ${own}`);
    env.XDG_RUNTIME_DIR = own;
    const bus = env.DBUS_SESSION_BUS_ADDRESS;
    if (!bus || (current && bus.includes(current))) env.DBUS_SESSION_BUS_ADDRESS = `unix:path=${own}/bus`;
    if (env.PULSE_SERVER && current && env.PULSE_SERVER.includes(current)) delete env.PULSE_SERVER;
    if (env.PULSE_RUNTIME_PATH && current && env.PULSE_RUNTIME_PATH.includes(current)) delete env.PULSE_RUNTIME_PATH;
  } catch (_) {}
}

function cleanEnv() {
  const env = { ...process.env };
  fixRuntimeEnv(env, msg => console.warn('[start-nw] ' + msg));
  for (const name of Object.keys(env)) if (/^(ELECTRON_|VSCODE_)/.test(name)) delete env[name];
  return env;
}

// ---- Display platform ------------------------------------------------------------------------
// scripts/elve-nw (a wrapper around the real NW.js binary) chooses Chromium's --ozone-platform and,
// for the Taskbar on native Wayland, starts native/bin/elve-wl-relay. The AppImage installs the
// same wrapper as its `nw`, so both ways of starting the shell behave identically:
//   npm run start-nw -- --ozone-platform=auto|x11|wayland    (also --x11 / --wayland, or ELVE_OZONE=...)
const wrapper = path.join(root, 'scripts', 'elve-nw');

// --wait: stay in the foreground until the Taskbar exits. A login session uses this, because
// the compositor ends the session as soon as its startup command returns.
const WAIT = process.argv.includes('--wait');
const children = new Map();
const nw = findNw();
if (!nw) {
  console.error(`[start-nw] The NW.js binary was not found (expected ${path.join(root, 'node_modules', 'nw', 'nwjs', 'nw')}).
  Fix one of these ways:
    - npm install, then: npm rebuild nw --nwjs_build_type=sdk     (downloads the binary)
    - copy the "nwjs" folder from the node_modules/nw of your previous project into node_modules/nw/
    - or point to any NW.js binary:  NW_BIN=/path/to/nw npm run start-nw`);
  process.exit(1);
}
console.log(`[start-nw] using ${nw}`);

function launch(name) {
  return new Promise((resolve) => {
    const appPath = path.join(root, 'ElveShell', name);
    const logFile = path.join(logDir, `${name.toLowerCase()}.log`);
    const log = fs.openSync(logFile, 'w');
    let finished = false;
    const done = (ok) => { if (!finished) { finished = true; resolve(ok); } };

    const env = cleanEnv();
    env.ELVE_NW_REAL = nw;
    const passthrough = process.argv.slice(2).filter(a => /^--(ozone-platform=(auto|x11|wayland)|x11|wayland)$/.test(a));
    const child = spawn(wrapper, [appPath, '--enable-logging=stderr', ...passthrough], {
      cwd: root, detached: true, stdio: ['ignore', log, log], env
    });
    child.on('error', (error) => {
      console.error(`[start-nw] ${name}: could not start "${nw}": ${error.message}`);
      console.error('[start-nw] Run "npm install" and make sure the NW.js SDK is in node_modules/nw.');
      done(false);
    });
    child.on('exit', (code, signal) => {
      if (finished) return;
      console.error(`[start-nw] ${name} exited right away (code ${code}, signal ${signal}). Last log lines (${logFile}):`);
      try { console.error(fs.readFileSync(logFile, 'utf8').trim().split('\n').slice(-20).join('\n')); } catch (_) {}
      done(false);
    });
    if (WAIT) { child.on('exit', () => { if (finished) children.delete(name); }); children.set(name, child); }
    child.unref();
    // Still running after 3 s counts as started.
    setTimeout(() => { if (!finished) { console.log(`[start-nw] ${name} running (pid ${child.pid}), log: ${logFile}`); done(true); } }, 3000);
  });
}

(async () => {
  const desktopOk = await launch('Desktop');
  const taskbarOk = await launch('Taskbar');
  if (!WAIT || !taskbarOk) return process.exit(desktopOk && taskbarOk ? 0 : 1);
  const taskbar = children.get('Taskbar');
  const stop = () => { for (const child of children.values()) { try { process.kill(-child.pid); } catch (_) {} } process.exit(0); };
  process.on('SIGTERM', stop);
  process.on('SIGINT', stop);
  if (taskbar) taskbar.on('exit', stop);   // no taskbar, no session
})();
