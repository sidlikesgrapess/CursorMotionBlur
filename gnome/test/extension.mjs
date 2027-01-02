// extension.js in a fake shell (fake_shell.mjs), as every GNOME version it supports: what it draws, hides and gives back, and what
// happens when any single call into the shell throws. `node extension.mjs`
import fs from 'node:fs';
import {boot, flick, held, move, pass, shell} from './fake_shell.mjs';

const DIR = '../cursormotionblur@sidlikesgrapess.github.io', VERSIONS = [46, 47, 48, 49, 50, 51];
let fails = 0;
function check(name, ok, detail = '') {
    fails += !ok;
    if (!ok || process.argv.includes('-v'))
        console.log(ok ? 'ok  ' : 'FAIL', name, ok ? '' : detail);
}
boot(51);
const {default: Extension} = await import(`${DIR}/extension.js`);
const Settings = await import(`${DIR}/settings.js`);

function start(v, options) {
    boot(v, options);
    shell.ext = new Extension();
    shell.ext.enable();
}
const clean = (h = held()) => Object.values(h).every(x => !x);
const visible = () => shell.tracker.get_pointer_visible();
const trail = () => shell.main.uiGroup.children.find(c => c.content)?.visible ?? false;
const idle = () => !shell.timeline.playing && !shell.sources.size && visible() && !trail() && !shell.unredirect && !shell.unfocus;

for (const v of VERSIONS) {
    const on = (name, ok, detail) => check(`GNOME ${v}: ${name}`, ok, detail ?? JSON.stringify({...held(), errors: shell.errors, notes: shell.notes}));

    start(v);
    shell.reply();
    pass(300);
    on('at rest: nothing runs, nothing drawn', idle());
    const calls = shell.calls.length;
    pass(5000);
    on('at rest: not one call into the shell', shell.calls.length === calls);
    flick(10, 1);
    on('slow: no blur, cursor shown', !trail() && visible() && shell.timeline.playing);
    pass(100);
    on('... and at rest again', idle());

    flick(12, 60, 10, 8);
    on('fast: drawn, on top, not cut off by a fullscreen window, cursor hidden', trail() && !visible() && shell.unredirect === 1 && shell.main.uiGroup.children.at(-1).content);
    on('hidden without telling the app that the pointer left', !shell.leaves);
    const rects = shell.painted.flatMap(n => n.rects), alphas = shell.painted.map(n => n.alpha);
    const actor = shell.main.uiGroup.children.at(-1), last = rects.at(-1);
    on('at most 612 copies in at most as many nodes, faint to strong', rects.length > 20 && rects.length <= 612 && alphas.at(-1) > alphas[0]);
    on('copies 24 x 24 inside the actor, whole pixels', rects.every(([a, b, c, d]) => c - a === 24 && d - b === 24 && a >= 0 && b >= 0 && c <= actor.width && d <= actor.height && a % 1 === 0));
    on('the newest copy is just behind the cursor', Math.abs(actor.x + last[0] + 3 - shell.pointer.x) <= 10, `${actor.x + last[0] + 3} ${shell.pointer.x}`);
    pass(40);
    on('stopped: the cursor is back within 40 ms', visible());
    pass(200);
    on('... and everything rests', idle());

    // a shell without what the canvas needs: straight onto the screen
    const same = JSON.stringify([rects.length, rects[0], rects.at(-1), alphas]);
    start(v, {canvas: false});
    flick(12, 60, 10, 8);
    const plain = shell.painted.flatMap(n => n.rects);
    on('without a canvas the same copies', shell.ext._content.plain && same === JSON.stringify([plain.length, plain[0], plain.at(-1), shell.painted.map(n => n.alpha)]) && !shell.errors.length);
    pass(300);

    // another cursor picture mid-flick, one drawn by an app at twice the size, an invisible one
    flick(6, 60);
    shell.tracker.hot = [12, 12];
    flick(1, 60);
    on('a new hotspot does not bend the trail', shell.painted.flatMap(n => n.rects).every(r => r[1] === shell.painted[0].rects[0][1]));
    shell.tracker.sprite = null;
    flick(2, 60);
    on('no picture: no trail', !trail() && visible());
    pass(200);
    on('... and rest', idle());

    // a trail too faint to draw anything: the cursor stays
    start(v, {settings: 'TrailOpacity=1\n'});
    flick(12, 30);
    on('no trail to see: the cursor is not hidden', shell.ext._engine.hideWanted && !trail() && visible());
    // ... and where only some frames have something to draw, it goes once at most
    const looks = [];
    for (let i = 0; i < 24; i++) {
        flick(1, i % 8 < 4 ? 30 : 60);
        looks.push([trail(), visible()]);
    }
    const turns = k => looks.filter((x, i) => i && x[k] !== looks[i - 1][k]).length;
    on('a trail almost too faint: the cursor does not blink', turns(0) > 4 && turns(1) <= 2, `trail ${turns(0)}, cursor ${turns(1)}`);
    pass(300);
    flick(12, 90);
    on('... and the next fast movement hides it again', trail() && !visible());

    // the screen goes dark while the cursor is hidden: no more frames
    start(v);
    flick(12, 60);
    shell.dark = true;
    pass(250);
    shell.dark = false;
    on('no frames any more: the cursor comes back anyway', idle());

    for (const [what, happens] of Object.entries({
        'lock or another session mode': () => shell.main.sessionMode.emit('updated'),
        'suspend': () => shell.login.emit('prepare-for-sleep', true),
        'monitors change': () => shell.main.layoutManager.emit('monitors-changed'),
        'switched off in the menu': () => shell.menu.Enabled.emit('toggled', false),
        'hotkey': () => display().emit('accelerator-activated', [...shell.accels.keys()][0]),
        'a fullscreen app comes to the front': () => front(true),
    })) {
        start(v);
        flick(12, 60);
        const was = !visible() && trail();
        happens();
        on(`${what}: cursor back and trail gone at once`, was && visible() && !trail() && !shell.unredirect && !shell.unfocus);
        pass(300);
        on(`${what}: at rest after`, idle());
    }

    // Enabled off: not even listening
    start(v);
    shell.menu.Enabled.emit('toggled', false);
    on('off is saved', /^Enabled=False$/m.test(shell.file) && shell.saves === 1, `${shell.saves} saves`);
    const before = shell.calls.length;
    flick(20, 60, 0, 8);
    on('off: a moving mouse makes no call into the shell', shell.calls.length === before && idle());
    display().emit('accelerator-activated', [...shell.accels.keys()][0]);
    flick(12, 60);
    on('holding the hotkey down counts once', shell.grabFlags === 16);
    on('the hotkey turns it on again', trail() && shell.menu.Enabled.on && /^Enabled=True$/m.test(shell.file));

    // fullscreen in place, and with pausing off
    pass(300);
    front(false);
    display().focus_window.full = true;
    display().focus_window.emit('notify::fullscreen');
    flick(12, 60);
    on('paused in a fullscreen app', !trail() && visible());
    shell.file = 'PauseInFullscreen=False\nHideWhenFast=False\n';
    shell.watch.emit('changed', {get_basename: () => 'x.tmp'}, {get_basename: () => 'settings.ini'});
    pass(100);
    flick(12, 60);
    on('the file is read again: drawn over it, cursor left alone', trail() && visible() && shell.unredirect === 1);

    // hotkey changes; a taken one is reported once
    shell.taken = true;
    shell.file = 'HotkeyMods=6\nHotkeyKey=120\n';
    for (let i = 0; i < 2; i++) {
        shell.watch.emit('changed', {get_basename: () => 'settings.ini'}, null);
        pass(100);
    }
    on('a taken hotkey is reported once', shell.notes.length === 1 && /Ctrl\+Shift\+F9 is already used/.test(shell.notes[0]) && !shell.accels.size);

    shell.ext.disable();
    shell.ext.enable();
    on('... also after a lock', shell.notes.length === 1);

    // the settings window waits for a new hotkey
    shell.taken = false;
    shell.file = null;
    shell.ext.disable();
    shell.ext.enable();
    shell.picking.up();
    const free = !shell.accels.size && !shell.allowed.size;
    shell.watch.emit('changed', {get_basename: () => 'settings.ini'}, null);
    shell.file = 'HotkeyMods=6\nHotkeyKey=120\n';
    pass(100);
    const still = !shell.accels.size;
    shell.picking.down();
    on('no hotkey while a new one is picked, the new one after', free && still && [...shell.accels.values()].join() === '<Control><Shift>F9', [...shell.accels.values()].join());

    shell.ext.disable();
    on('off: nothing left behind', clean() && !shell.errors.length);
    shell.ext.disable();
    on('switching off twice is harmless', clean() && !shell.errors.length);
    shell.taken = false;
    front(false);
    shell.ext.enable();
    flick(12, 60);
    on('on again: works', trail());
    shell.ext.disable();
    on('off in the middle of a flick: nothing left behind', clean());

    start(v);
    shell.menu['Settings...'].activate();
    shell.menu.Exit.activate();
    pass(10);
    on('Settings and Exit', shell.prefs && shell.disabled && clean() && !shell.notes.length);
}

function display() { return globalThis.global.display; }

function front(full) {
    const w = {full, is_fullscreen() { return this.full; }, handlers: new Map(),
        connect(s, fn) { this.handlers.set(1, [s, fn]); return 1; }, disconnect() { this.handlers.clear(); }, emit() { this.handlers.get(1)?.[1](); }};
    display().focus_window = w;
    display().emit('notify::focus-window');
}

// ---- every call fails once ----
// The same tour through everything, with the 1st, 2nd, 3rd ... call into the shell throwing.
function tour() {
    shell.reply?.();
    flick(12, 60, 5, 2);
    shell.tracker.hot = [12, 12];
    flick(3, 60);
    shell.menu?.Enabled?.emit('toggled', false);
    shell.menu?.Enabled?.emit('toggled', true);
    front(true);
    front(false);
    flick(6, 60);
    shell.watch?.emit('changed', {get_basename: () => 'settings.ini'}, null);
    shell.file = 'HotkeyMods=6\nHotkeyKey=120\n';
    pass(100);
    flick(12, 60);
    shell.dark = true;
    pass(250);
    shell.dark = false;
    flick(12, 60);
    shell.main.layoutManager.emit('monitors-changed');
    shell.reply?.();
    flick(12, 60);
    shell.login.emit('prepare-for-sleep', true);
    flick(12, 60);
    shell.main.sessionMode.emit('updated');
    shell.menu?.['Settings...']?.activate();
    flick(12, 60);
}

for (const v of VERSIONS) {
    start(v);
    tour();
    const names = [...shell.calls];
    check(`GNOME ${v}: the tour itself has no errors`, !shell.errors.length && !shell.disabled, shell.errors.join('; '));
    // each kind of call at its first few places, and some of the rest
    const seen = {}, at = names.map((n, i) => [n, i + 1]).filter(([n, i]) => (seen[n] = (seen[n] ?? 0) + 1) <= 6 || i % 211 === 0);
    let tried = 0;
    for (const [name, failAt] of at) {
        start(v, {failAt});
        const threw = (() => { try { tour(); pass(50); return ''; } catch (e) { return e.stack; } })();
        tried++;
        // a failing undo step is only logged, and so is a settings file that can't be written
        const only = /^(disconnect|.*\.disconnect|source_remove|bus_unwatch_name|files\.cancel|uninhibit|uninhibit_unfocus|pointer on|ungrab_accelerator|destroy|mkdir|file_set_contents|call_finish)$/.test(name) ||
            (/^canvas /.test(name) && shell.ext._content.plain) ||
            (name === 'allowKeybinding' && !shell.disabled);
        check(`GNOME ${v}: call ${failAt}, ${name}, fails`, !threw && (shell.disabled ? clean() && shell.notes.length === 1 && shell.errors.length >= 1 : only),
            threw || JSON.stringify({...held(), errors: shell.errors, notes: shell.notes, disabled: shell.disabled}));
        shell.failAt = 0;
        const calls = shell.calls.length;
        if (shell.disabled) {
            flick(5, 60);
            check(`GNOME ${v}: ... and stays off`, shell.calls.length === calls && clean());
        } else {
            shell.ext.disable();
            check(`GNOME ${v}: ... and still cleans up`, clean(), `${name} ${JSON.stringify(held())}`);
        }
        if (fails > 10)
            break;
    }
    console.log(`GNOME ${v}: ${tried} of ${names.length} calls made to fail, ${Object.keys(seen).length} kinds`);
}

start(49, {x11: true});
flick(5, 60);
shell.ext.disable();
shell.ext.enable();
pass(10);
check('X11 session: says so once, does nothing, stays switched on', !shell.disabled && clean() && !shell.errors.length && /X11/.test(shell.notes[0]) && shell.notes.length === 1, shell.notes.join());
shell.ext.disable();
check('... and can be switched off', clean() && !shell.errors.length);

start(51);   // the module has its one from the tests above
for (let i = 0; i < 20; i++) {
    shell.tracker.sprite = {get_width: () => 24, get_height: () => 24};
    flick(6, 60);
    pass(300);
}
check('twenty flicks with new pictures: no new shader', shell.snippets === 0, `${shell.snippets}`);

// ---- sizes ----
const xcursor = new Uint8Array(new Uint32Array([0x72756358, 16, 0x10000, 1, 0xfffd0002, 72, 28, 36, 0xfffd0002, 72, 1, 72, 72]).buffer);   // one picture, 72 px for size 72
const xcursor64 = new Uint8Array(new Uint32Array([0x72756358, 16, 0x10000, 1, 0xfffd0002, 48, 28, 36, 0xfffd0002, 48, 1, 64, 64]).buffer);   // 64 px for size 48
const classic = {size: 32, '/usr/share/icons/P/cursors/left_ptr': xcursor, '/data/icons/T/index.theme': new TextEncoder().encode('[Icon Theme]\nInherits=P,Q\n')};
const svg = {'/usr/share/icons/T/cursors_scalable/default/metadata.json': 1};
for (const [name, v, scale, w, trackerScale, want, theme] of [
    ['theme cursor at 200%, GNOME 46', 46, 2, 48, 0.5, 48], ['theme cursor at 200%, GNOME 51', 51, 2, 48, 1, 48], ['app cursor at 200%, one pixel per unit', 51, 2, 24, 1, 48],
    ['app cursor at 200%, two pixels per unit', 51, 2, 64, 0.5, 64], ['theme cursor at 150%', 51, 1.5, 48, 1, 36], ['theme cursor with a margin', 51, 1, 32, 1, 32],
    ['app cursor of 16 px', 51, 1, 16, 1, 16], ['the same in GNOME 46', 46, 1, 16, 1, 16], ['app cursor of 256 px', 51, 1, 256, 1, 256], ['app cursor of 16 px at 200%', 51, 2, 16, 1, 32],
    ['theme cursor of size 16', 51, 1, 16, 1, 16, {...classic, size: 16}], ['app cursor of 16 px beside a classic theme', 51, 1, 16, 1, 16, classic],
    ['classic theme without the right size, inherited', 48, 2, 72, 1, 64, classic], ['the same in GNOME 46, which draws it as it is', 46, 1, 72, 1, 72, classic],
    ['scalable theme at 125%', 51, 1.25, 40, 1, 40, svg], ['an app\'s own scale 1 picture there, at 200%', 51, 2, 24, 1, 48, svg],
    ['an app\'s own scale 1 picture, classic theme at 200%', 49, 2, 30, 1, 60, classic],
    ['an app\'s picture with a size (wp_viewport) at 200%', 51, 2, 48, 1, 48, svg], ['the same at 150%', 51, 1.5, 36, 1, 36, svg], ['the same at 125%', 51, 1.25, 30, 1, 30, svg],
    ['GNOME 50 with a theme that also has scalable pictures', 50, 1.25, 64, 1, 40, {...svg, '/usr/share/icons/T/cursors/left_ptr': xcursor64}], ['scalable theme at 200%, size 32', 51, 2, 85, 1, 84, {...svg, size: 32}],
]) {
    start(v, {scale, theme});
    shell.tracker.sprite = {get_width: () => w, get_height: () => w};
    shell.tracker.scale = trackerScale;
    flick(12, 60);
    const r = shell.painted.at(-1).rects.at(-1);
    check(name, Math.abs((r[2] - r[0]) * scale - want) < 1e-6, `${(r[2] - r[0]) * scale}, not ${want}`);
}
// speeds: cm on the main monitor
start(51, {monitors: [[0, 1920, 1080, 2], [1920, 1920, 1080, 1]]});
shell.reply();
flick(2, 1);
const mainPx = shell.ext._engine.pxPerCm;
shell.pointer.x = 2500;
move(1);
pass(8);
check('the monitor size sets the speeds; half of it on a second monitor at half the scale', Math.abs(mainPx - 3840 / 34.4) < 1e-9 && shell.ext._engine.pxPerCm === mainPx / 2);
flick(1, -1000);
check('crossing monitors draws nothing', !trail() && visible());

// ---- the settings file, as linux/test/test_settings.c ----
const D = {...Settings.DEFAULTS}, load = text => ((shell.file = text), Settings.load()), eq = (a, b) => JSON.stringify(a) === JSON.stringify({...D, ...b});
check('no file: defaults', eq(load(null), {}));
check('garbage: defaults', eq(load('\x01 garbage\n=\n===\nEnabled=\nTrailOpacity=abc\nTrailMs=12x\nHideWhenFast=Fal\nHotkeyKey=999999999999\nHotkeyMods=3\n'), {}));
check('Windows line ends', eq(load('Enabled=False\r\nTrailOpacity=70\r\n'), {enabled: false, opacity: 70}));
check('out of range: clamped', eq(load('TrailOpacity=1000\nDrawSpeedCm=-5\nTrailMs=1\nHideSpeedCm=99999999999999999999\nHotkeyMods=11\nHotkeyKey=65\n'),
    {opacity: 100, drawSpeedCm: 0, trailMs: 10, hideSpeedCm: 300, hotMods: 3, hotKey: 65}));
const kept = load('Zeta=1\nTrailMs=40\n; a comment\nAlpha=two words\n');
Settings.save(kept);
Settings.save(kept);
check('unknown keys stay, in order, after the known ones', shell.file === 'Enabled=True\nTrailOpacity=50\nDrawSpeedCm=29\nTrailMs=40\nHideWhenFast=True\nHideSpeedCm=30\n' +
    'PauseInFullscreen=True\nHotkeyMods=3\nHotkeyKey=66\nZeta=1\nAlpha=two words\n', shell.file);
shell.file = 'Enabled=False\nTrailOpacity=20\n';
Settings.change({trailMs: 60});
check('changing one setting keeps what others changed', eq(Settings.load(), {enabled: false, opacity: 20, trailMs: 60}));
check('the zip has every file', fs.readFileSync(new URL('../Makefile', import.meta.url), 'utf8').includes('metadata.json extension.js engine.js trail.js theme.js settings.js prefs.js'));

console.log(fails ? `${fails} failures` : 'all good');
process.exit(fails ? 1 : 0);
