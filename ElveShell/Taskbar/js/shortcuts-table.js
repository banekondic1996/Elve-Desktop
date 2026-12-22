// shortcuts-table.js
// Single source of truth for every global shortcut of the shell.
//
// Every input path reads this table:
//   * KWin            - kwin-backend.js injects it into the KWin script, which
//                       registers each combo with registerShortcut()
//   * X11 / XWayland  - global-hotkey-listener is started with one
//                       "id=Mod4+space" argument per combo (see x11Spec)
//   * Shell window    - shortcuts.js matches DOM keydown events (see matchesEvent)
//   * Anything else   - `elve-ctl <id>` (e.g. a labwc <keybind>) calls the
//                       org.elve.Shell D-Bus service which triggers the same id
//
// Combos use Qt notation: "Meta+Space", "Alt+Shift+Tab", "Volume Up".
// "Meta" is the Super / Windows key.

const SHORTCUTS = [
    { id: 'clipboard',   combos: ['Meta+V'] },
    // Volume keys are NOT registered with KWin (kwin: false): Plasma owns them and the OSD follows
    // the audio server (pactl subscribe). They are grabbed by the X11 listener only, as before.
    { id: 'volume-up',   kwin: false, combos: ['Meta+Up',   'Volume Up'] },
    { id: 'volume-down', kwin: false, combos: ['Meta+Down', 'Volume Down'] },
    { id: 'mute',        kwin: false, combos: ['Meta+M',    'Volume Mute'] },
    { id: 'window-next', combos: ['Alt+Tab'] },
    { id: 'window-prev', combos: ['Alt+Shift+Tab'] },
];

// Pressing and releasing Super on its own (no other key) opens the launcher.
// Only the native X11 listener can see that gesture.
const LAUNCHER_TAP_ID = 'launcher';

const X11_MODS = { Meta: 'Mod4', Alt: 'Mod1', Ctrl: 'Control', Shift: 'Shift' };
const X11_KEYS = {
    'Space': 'space', 'Up': 'Up', 'Down': 'Down', 'Tab': 'Tab',
    'Volume Up': 'XF86AudioRaiseVolume',
    'Volume Down': 'XF86AudioLowerVolume',
    'Volume Mute': 'XF86AudioMute',
};
const DOM_KEYS = {
    'Space': ' ', 'Up': 'ArrowUp', 'Down': 'ArrowDown', 'Tab': 'Tab',
    'Volume Up': 'AudioVolumeUp', 'Volume Down': 'AudioVolumeDown', 'Volume Mute': 'AudioVolumeMute',
};

function parseCombo(combo) {
    const parts = String(combo).split('+');
    const key = parts.pop();
    const mods = new Set(parts);
    return { key, mods };
}

// "Meta+Space" -> "Mod4+space", consumed by global-hotkey-listener.c
function x11Spec(combo) {
    const { key, mods } = parseCombo(combo);
    const names = [...mods].map(mod => X11_MODS[mod]).filter(Boolean);
    names.push(X11_KEYS[key] || (key.length === 1 ? key.toLowerCase() : key));
    return names.join('+');
}

// Does a DOM KeyboardEvent match the combo exactly (same modifier set)?
function matchesEvent(combo, event) {
    const { key, mods } = parseCombo(combo);
    if (event.metaKey !== mods.has('Meta') || event.altKey !== mods.has('Alt')
        || event.ctrlKey !== mods.has('Ctrl') || event.shiftKey !== mods.has('Shift')) {
        // Media keys carry no modifiers; ignore Shift state for them.
        if (!(mods.size === 0 && DOM_KEYS[key] && DOM_KEYS[key].startsWith('Audio'))) return false;
    }
    const wanted = DOM_KEYS[key] || key;
    return event.key.toLowerCase() === wanted.toLowerCase()
        || (key === 'Space' && event.code === 'Space');
}

module.exports = { SHORTCUTS, LAUNCHER_TAP_ID, parseCombo, x11Spec, matchesEvent };
