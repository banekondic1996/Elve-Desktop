// Builds a portable Windows folder: NW.js + the shell + koffi (win32 binaries only).
//   node scripts/build-windows.js <folder with the extracted NW.js win-x64 download> [out dir]
// Run `npm install` first (needs node_modules/koffi). Works from Linux or Windows.
const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..');
const nwDir = process.argv[2];
const out = path.resolve(process.argv[3] || path.join(root, 'dist', 'Elve-win-x64'));
if (!nwDir || !fs.existsSync(path.join(nwDir, 'nw.exe'))) {
  console.error('usage: node scripts/build-windows.js <extracted nwjs-win-x64 folder containing nw.exe> [out dir]');
  process.exit(1);
}
const koffiDir = path.join(root, 'node_modules', 'koffi');
if (!fs.existsSync(koffiDir)) { console.error('koffi is missing: run "npm install" first.'); process.exit(1); }

const skip = (p) => /[\\/](native[\\/](bin|build|src|test|protocols)|node_modules[\\/].*[\\/]test)([\\/]|$)/.test(p) || /\.(c|h|sh|so)$/.test(p) || /[\\/]\.git/.test(p);
function copy(from, to, filter) {
  fs.cpSync(from, to, { recursive: true, filter: (src) => !(filter && filter(src)) });
}

fs.rmSync(out, { recursive: true, force: true });
fs.mkdirSync(out, { recursive: true });
copy(nwDir, out);
const app = path.join(out, 'app');
copy(path.join(root, 'ElveShell'), path.join(app, 'ElveShell'), skip);
fs.copyFileSync(path.join(root, 'package.json'), path.join(app, 'package.json'));
const nm = path.join(app, 'node_modules');
copy(koffiDir, path.join(nm, 'koffi'), (src) => {
  const rel = path.relative(koffiDir, src).split(path.sep);
  return rel[0] === 'build' && rel[1] === 'koffi' && rel[2] && !/^win32_/.test(rel[2]);   // drop other platforms
});
const sortable = path.join(root, 'node_modules', 'sortablejs');
if (fs.existsSync(sortable)) copy(sortable, path.join(nm, 'sortablejs'));

// Launcher: Desktop first, then Taskbar. The Taskbar hides the Windows taskbar while it runs;
// restore-taskbar.bat brings it back if the shell was killed.
fs.writeFileSync(path.join(out, 'Elve.bat'),
  '@echo off\r\ncd /d "%~dp0"\r\n' +
  'start "" "%~dp0nw.exe" "%~dp0app\\ElveShell\\Desktop"\r\n' +
  'timeout /t 2 /nobreak >nul\r\n' +
  'start "" "%~dp0nw.exe" "%~dp0app\\ElveShell\\Taskbar"\r\n');
fs.writeFileSync(path.join(out, 'restore-taskbar.bat'),
  '@echo off\r\npowershell -NoProfile -Command "Add-Type -Name W -Namespace N -MemberDefinition \'[DllImport(\\"user32.dll\\")] public static extern IntPtr FindWindow(string c, string t); [DllImport(\\"user32.dll\\")] public static extern bool ShowWindow(IntPtr h, int n);\'; [N.W]::ShowWindow([N.W]::FindWindow(\'Shell_TrayWnd\', $null), 5)"\r\n' +
  'taskkill /im nw.exe /f >nul 2>&1\r\n');
console.log('Built', out);
