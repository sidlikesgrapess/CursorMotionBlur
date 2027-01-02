// What the extension and its settings window share (linux/common/cmb.h):
//   the settings file   ~/.config/CursorMotionBlur/settings.ini, the same Key=Value lines as the Windows app
//   the toggle hotkey   kept as Windows virtual-key codes and MOD_* flags (so the file reads the same everywhere), with the
//                       key names GNOME uses for them and the names shown for them
import GLib from 'gi://GLib';

export const NAME = 'CursorMotionBlur';
export const REPO = 'sidlikesgrapess/CursorMotionBlur';
export const PICKING = 'io.github.sidlikesgrapess.CursorMotionBlur.Picking';   // the settings window has this bus name while it waits for a new hotkey

// MOD_* flags as in the Windows API
export const MOD_ALT = 1, MOD_CONTROL = 2, MOD_SHIFT = 4;

export const DEFAULTS = Object.freeze({
    enabled: true,
    opacity: 50,           // 1-100: how solid the blur is right behind the pointer, in %
    drawSpeedCm: 29,       // 0-50: pointer speed below which no blur is drawn, in cm/s on the main monitor (0: any speed)
    trailMs: 25,           // 10-150: how far back in time the blur reaches
    hideWhenFast: true,    // hide the real cursor while moving very fast
    hideSpeedCm: 30,       // 20-300: pointer speed above which it is hidden, in cm/s on the main monitor
    pauseFullscreen: true, // no blur while a fullscreen app or game is in front
    hotMods: MOD_CONTROL | MOD_ALT,
    hotKey: 0x42,          // 'B'
});

export function settingsDir() {
    return GLib.build_filenamev([GLib.get_user_config_dir(), NAME]);
}

export function settingsPath() {
    return GLib.build_filenamev([settingsDir(), 'settings.ini']);
}

// [key, value] of each line of the file; a line that isn't Key=Value is left out. No file: none.
function lines() {
    try {
        const [, bytes] = GLib.file_get_contents(settingsPath());
        return new TextDecoder().decode(bytes).split('\n').map(l => l.replace(/\r+$/, '')).filter(l => l.includes('='))
            .map(l => [l.slice(0, l.indexOf('=')), l.slice(l.indexOf('=') + 1)]);
    } catch {
        return [];
    }
}

// In the file's order: [key, setting, lowest, highest], or without a range for True and False.
const FILE = [['Enabled', 'enabled'], ['TrailOpacity', 'opacity', 1, 100], ['DrawSpeedCm', 'drawSpeedCm', 0, 50],
    ['TrailMs', 'trailMs', 10, 150], ['HideWhenFast', 'hideWhenFast'], ['HideSpeedCm', 'hideSpeedCm', 20, 300],
    ['PauseInFullscreen', 'pauseFullscreen'], ['HotkeyMods', 'hotMods', 0, 0xFFFF], ['HotkeyKey', 'hotKey', 0, 0xFFFF]];

// Reads the file over the defaults. What is missing or unreadable in it stays at the default.
export function load() {
    const s = {...DEFAULTS, hotMods: 0, hotKey: 0};
    for (const [key, v] of lines()) {
        const [, name, lo, hi] = FILE.find(f => f[0] === key) ?? [];
        if (!name)
            continue;
        if (hi === undefined) {
            if (/^(true|false)$/i.test(v))
                s[name] = v.toLowerCase() === 'true';
        } else if (/^\s*[+-]?\d+[ \t]*$/.test(v)) {
            s[name] = Math.min(Math.max(parseInt(v, 10), lo), hi);
        }
    }
    s.hotMods &= 7;
    if (!s.hotMods || !s.hotKey || s.hotKey > 0xFF)
        Object.assign(s, {hotMods: DEFAULTS.hotMods, hotKey: DEFAULTS.hotKey});
    return s;
}

// Writes the whole file, keeping the lines with keys this program doesn't know. GLib writes a temporary one first and renames it
// over the old one, so a reader never sees half a file.
export function save(s) {
    const text = v => (v === true ? 'True' : v === false ? 'False' : v);
    const all = [...FILE.map(([key, name]) => [key, text(s[name])]), ...lines().filter(([k]) => k && !FILE.some(f => f[0] === k))];
    try {
        GLib.mkdir_with_parents(settingsDir(), 0o755);
        return GLib.file_set_contents(settingsPath(), all.map(([k, v]) => `${k}=${v}\n`).join(''));
    } catch (e) {
        logError(e, `${NAME}: can't save the settings`);
        return false;
    }
}

// Changes only these settings, in the newest file: another program may have changed others.
export function change(changed) {
    return save({...load(), ...changed});
}

export function same(a, b) {
    return Object.keys(DEFAULTS).every(k => a[k] === b[k]);
}

// ---- hotkey keys: Windows virtual key <-> GNOME key name, and the name shown (as Windows names it) ----

const KEYS = [
    [0x08, 'BackSpace', 'Backspace'], [0x09, 'Tab', 'Tab'], [0x0D, 'Return', 'Enter'], [0x0D, 'KP_Enter', 'Enter'],
    [0x13, 'Pause', 'Pause'], [0x1B, 'Escape', 'Esc'], [0x20, 'space', 'Space'], [0x21, 'Prior', 'Page Up'],
    [0x22, 'Next', 'Page Down'], [0x23, 'End', 'End'], [0x24, 'Home', 'Home'], [0x25, 'Left', 'Left'], [0x26, 'Up', 'Up'],
    [0x27, 'Right', 'Right'], [0x28, 'Down', 'Down'], [0x2C, 'Print', 'Prnt Scrn'], [0x2D, 'Insert', 'Insert'],
    [0x2E, 'Delete', 'Delete'],
    // numpad with Num Lock off: the keys they stand for
    [0x21, 'KP_Prior', 'Page Up'], [0x22, 'KP_Next', 'Page Down'], [0x23, 'KP_End', 'End'], [0x24, 'KP_Home', 'Home'],
    [0x25, 'KP_Left', 'Left'], [0x26, 'KP_Up', 'Up'], [0x27, 'KP_Right', 'Right'], [0x28, 'KP_Down', 'Down'],
    [0x2D, 'KP_Insert', 'Insert'], [0x2E, 'KP_Delete', 'Delete'], [0x0C, 'KP_Begin', 'Num 5'],
    [0x60, 'KP_0', 'Num 0'], [0x61, 'KP_1', 'Num 1'], [0x62, 'KP_2', 'Num 2'], [0x63, 'KP_3', 'Num 3'], [0x64, 'KP_4', 'Num 4'],
    [0x65, 'KP_5', 'Num 5'], [0x66, 'KP_6', 'Num 6'], [0x67, 'KP_7', 'Num 7'], [0x68, 'KP_8', 'Num 8'], [0x69, 'KP_9', 'Num 9'],
    [0x6A, 'KP_Multiply', 'Num *'], [0x6B, 'KP_Add', 'Num +'], [0x6D, 'KP_Subtract', 'Num -'], [0x6E, 'KP_Decimal', 'Num Del'],
    [0x6F, 'KP_Divide', 'Num /'], [0x90, 'Num_Lock', 'Num Lock'], [0x91, 'Scroll_Lock', 'Scroll Lock'],
    [0xBA, 'semicolon', ';'], [0xBB, 'equal', '='], [0xBC, 'comma', ','], [0xBD, 'minus', '-'], [0xBE, 'period', '.'],
    [0xBF, 'slash', '/'], [0xC0, 'grave', '`'], [0xDB, 'bracketleft', '['], [0xDC, 'backslash', '\\'],
    [0xDD, 'bracketright', ']'], [0xDE, 'apostrophe', "'"],
];

// The virtual key for a key name taken without modifiers (0: not usable as a hotkey).
export function vkFromKeyName(name) {
    if (!name)
        return 0;
    if (/^[a-zA-Z]$/.test(name))
        return name.toUpperCase().charCodeAt(0);
    if (/^[0-9]$/.test(name))
        return name.charCodeAt(0);
    const f = /^F([0-9]{1,2})$/.exec(name);
    if (f && +f[1] >= 1 && +f[1] <= 24)
        return 0x70 + +f[1] - 1;
    return KEYS.find(k => k[1] === name)?.[0] ?? 0;
}

function keyName(vk) {
    if ((vk >= 0x41 && vk <= 0x5A) || (vk >= 0x30 && vk <= 0x39))
        return String.fromCharCode(vk).toLowerCase();
    if (vk >= 0x70 && vk <= 0x87)
        return `F${vk - 0x70 + 1}`;
    return KEYS.find(k => k[0] === vk)?.[1] ?? null;
}

// "<Control><Alt>b", for Meta.Display.grab_accelerator (null: no such key).
export function accelerator(mods, vk) {
    const k = keyName(vk);
    if (!k || !(mods & 7))
        return null;
    return `${mods & MOD_CONTROL ? '<Control>' : ''}${mods & MOD_ALT ? '<Alt>' : ''}${mods & MOD_SHIFT ? '<Shift>' : ''}${k}`;
}

// "Ctrl+Alt+B", like the Windows app shows it.
export function hotkeyText(mods, vk) {
    let name;
    if ((vk >= 0x41 && vk <= 0x5A) || (vk >= 0x30 && vk <= 0x39))
        name = String.fromCharCode(vk);
    else if (vk >= 0x70 && vk <= 0x87)
        name = `F${vk - 0x70 + 1}`;
    else
        name = KEYS.find(k => k[0] === vk)?.[2] ?? `Key ${vk}`;
    return `${mods & MOD_CONTROL ? 'Ctrl+' : ''}${mods & MOD_ALT ? 'Alt+' : ''}${mods & MOD_SHIFT ? 'Shift+' : ''}${name}`;
}
