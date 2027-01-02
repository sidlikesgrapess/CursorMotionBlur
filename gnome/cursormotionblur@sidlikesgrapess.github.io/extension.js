// CursorMotionBlur for GNOME: the Windows app's engine (engine.js) inside GNOME Shell, because GNOME lets no program of its own
// see the pointer everywhere or draw above everything.
//
//   frames    a mouse movement starts a timeline. Every frame it looks where the cursor is, runs the engine and shows the copies,
//             like linux/app/loop.c. 50 ms after the last movement, once the trail is gone, it stops: nothing runs at rest
//   drawing   the graphics card draws the live cursor's own picture once per copy (trail.js), in one actor above everything
//   safety    everything the shell calls goes through _safe(): the first error undoes all of it and turns the extension off
//
// The settings are ~/.config/CursorMotionBlur/settings.ini (settings.js), read again whenever a program rewrites it.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Mtk from 'gi://Mtk';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as LoginManager from 'resource:///org/gnome/shell/misc/loginManager.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as PanelMenu from 'resource:///org/gnome/shell/ui/panelMenu.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

import {Engine, lround} from './engine.js';
import * as Settings from './settings.js';
import {CursorTheme} from './theme.js';
import {TrailContent} from './trail.js';

const IDLE_MS = 50;    // the frames stop this long after the last movement
const STALL_MS = 100;  // no frame for this long (a dark screen): the cursor comes back without waiting for one

// Runs the undo steps in list, newest first. One that fails doesn't stop the others.
function undo(list) {
    while (list.length) {
        try {
            list.pop()();
        } catch (e) {
            logError(e, Settings.NAME);
        }
    }
}

export default class CursorMotionBlurExtension extends Extension {
    enable() {
        this._dead = false;
        this._undo = [];       // what takes the extension apart again
        this._undoHide = [];   // what brings the cursor back; empty while it shows
        this._faint = false;   // the trail became too faint to draw in this fast movement
        try {
            if (Meta.is_wayland_compositor && !Meta.is_wayland_compositor()) {   // GNOME 50 has nothing else
                // no error: it stays switched on, for the next Wayland session
                this._dead = true;
                if (!this._toldX11)
                    Main.notify(Settings.NAME, 'It does nothing in this session: GNOME on X11 is not supported. Log in with Wayland to use it.');
                this._toldX11 = true;
                return;
            }
            this._setUp();
        } catch (e) {   // the shell would leave everything done so far in place
            this._fail(e);
        }
    }

    disable() {
        if (this._quitId)
            GLib.source_remove(this._quitId);
        this._quitId = 0;
        this._takeDown();
    }

    // ---- safety ----

    // fn for the shell to call: does nothing once something has failed. (False also ends a timer.)
    _safe(fn) {
        return (...args) => {
            if (this._dead)
                return false;
            try {
                return fn(...args);
            } catch (e) {
                this._fail(e);
                return false;
            }
        };
    }

    _fail(e) {
        if (this._dead)
            return;
        this._dead = true;
        logError(e, `${Settings.NAME} stopped`);
        this._quit(`It was turned off after an error: ${e.message ?? e}`);
    }

    // Takes everything down and stays off until switched on again in Extensions. A moment later, because this can be inside a
    // paint or the menu's own signal.
    _quit(message) {
        if (this._quitId)
            return;
        this._quitId = GLib.idle_add(GLib.PRIORITY_HIGH, () => {
            this._quitId = 0;
            this._takeDown();
            undo([
                () => Main.extensionManager.disableExtension(this.uuid),
                () => message && Main.notify(Settings.NAME, message),
            ]);
            return GLib.SOURCE_REMOVE;
        });
    }

    _takeDown() {
        this._dead = true;
        undo(this._undoHide);   // the cursor first
        undo(this._undo);
    }

    // obj.connect(), undone on the way out
    _on(obj, signal, fn, list = this._undo) {
        const id = obj.connect(signal, this._safe(fn));
        list.push(() => obj.disconnect(id));
    }

    // ---- setup ----

    _setUp() {
        this.settings = Settings.load();
        this._engine = new Engine();
        this._tracker = global.backend.get_cursor_tracker?.() ?? Meta.CursorTracker.get_for_display(global.display);   // the latter until 47
        const backend = global.stage.context?.get_backend() ?? Clutter.get_default_backend();   // the latter in 46
        this._seat = backend.get_default_seat();
        this._mon = null;           // the monitor the cursor is on: {x, y, width, height, px: its pixels per stage unit, scale}
        this._mainPxPerCm = 0;      // pixel density of the main monitor (0: not known)
        this._cursorTheme = new CursorTheme();
        this._picture = null;
        this._shown = false;        // the trail is up
        this._running = false;      // the timeline is
        this._moved = false;
        this._movedAt = this._frameAt = 0;
        this._undoListen = [];
        this._undoFocus = [];
        this._undoHotkey = [];
        this._undo.push(() => undo(this._undoHotkey), () => undo(this._undoFocus));

        this._content = new TrailContent(backend.get_cogl_context(), fn => this._safe(fn));
        this._actor = new Clutter.Actor({content: this._content, reactive: false, visible: false});
        this._undo.push(() => this._actor.destroy());
        Main.uiGroup.add_child(this._actor);
        // of the group, which is always shown: a hidden actor has no frame clock
        this._timeline = new Clutter.Timeline({actor: Main.uiGroup, duration: 1000, repeat_count: -1});
        this._on(this._timeline, 'new-frame', () => this._frame());
        this._undo.push(() => this._rest(), () => undo(this._undoListen));

        this._on(Main.layoutManager, 'monitors-changed', () => {
            this._stop();
            this._mon = null;
            this._measureMain();
        });
        this._undo.push(() => this._cancel?.cancel());
        this._measureMain();
        this._on(Main.sessionMode, 'updated', () => this._rest());
        this._on(LoginManager.getLoginManager(), 'prepare-for-sleep', () => this._rest());

        GLib.mkdir_with_parents(Settings.settingsDir(), 0o755);
        const files = Gio.File.new_for_path(Settings.settingsDir()).monitor_directory(Gio.FileMonitorFlags.WATCH_MOVES, null);
        this._undo.push(() => files.cancel());
        this._on(files, 'changed', (m, file, other) => {
            if (file?.get_basename() === 'settings.ini' || other?.get_basename() === 'settings.ini')
                this._reloadSoon();
        });
        this._reloadId = 0;
        this._undo.push(() => this._reloadId && GLib.source_remove(this._reloadId));

        this._on(global.display, 'accelerator-activated', (display, action) => {
            if (action === this._action)
                this._setEnabled(!Settings.load().enabled);
        });
        this._grabHotkey();
        // while the settings window waits for a new hotkey, the current one must reach it instead of toggling
        this._picking = false;
        const picking = on => {
            if (this._picking !== on) {
                this._picking = on;
                this._grabHotkey();
            }
        };
        const watch = Gio.bus_watch_name(Gio.BusType.SESSION, Settings.PICKING, Gio.BusNameWatcherFlags.NONE,
            this._safe(() => picking(true)), this._safe(() => picking(false)));   // gone too if the window dies
        this._undo.push(() => Gio.bus_unwatch_name(watch));
        this._addMenu();
        this._on(global.display, 'notify::focus-window', () => this._watchFocus());
        this._watchFocus();
    }

    _addMenu() {
        const button = new PanelMenu.Button(0.0, Settings.NAME, false);
        this._undo.push(() => button.destroy());
        button.add_child(new St.Icon({
            gicon: Gio.icon_new_for_string(`${this.path}/icons/cursormotionblur-symbolic.svg`),
            style_class: 'system-status-icon',
        }));
        this._enabledItem = new PopupMenu.PopupSwitchMenuItem('Enabled', this.settings.enabled);
        this._enabledItem.connect('toggled', this._safe((item, on) => on !== this.settings.enabled && this._setEnabled(on)));
        button.menu.addMenuItem(this._enabledItem);
        button.menu.addAction('Settings...', this._safe(() => this.openPreferences()));
        button.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());
        button.menu.addAction('Exit', this._safe(() => this._quit()));
        Main.panel.addToStatusArea(this.uuid, button);
    }

    // ---- settings and hotkey ----

    _setEnabled(on) {
        const s = Settings.load();   // the newest file, in case another program just changed it
        s.enabled = on;
        Settings.save(s);
        this._apply(s);
    }

    _reloadSoon() {
        if (this._reloadId)
            return;
        this._reloadId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 50, this._safe(() => {
            this._reloadId = 0;
            this._apply(Settings.load());
            return GLib.SOURCE_REMOVE;
        }));
    }

    _apply(s) {
        const old = this.settings;
        this.settings = s;
        if (s.hotMods !== old.hotMods || s.hotKey !== old.hotKey)
            this._grabHotkey();
        this._enabledItem.setToggleState(s.enabled);
        this._listen();
    }

    _grabHotkey() {
        undo(this._undoHotkey);
        this._action = null;
        const {hotMods, hotKey} = this.settings, accel = Settings.accelerator(hotMods, hotKey);
        if (!accel || this._picking)
            return;
        const action = global.display.grab_accelerator(accel, Meta.KeyBindingFlags.IGNORE_AUTOREPEAT);
        if (action === Meta.KeyBindingAction.NONE) {
            if (this._grabFailed !== accel) {   // once per shortcut, also after a lock
                Main.notify(Settings.NAME, `${Settings.hotkeyText(hotMods, hotKey)} is already used by another shortcut. ` +
                    'Please pick a different one in Settings.');
            }
            this._grabFailed = accel;
            return;
        }
        this._undoHotkey.push(() => global.display.ungrab_accelerator(action));
        this._grabFailed = null;
        this._action = action;
        const name = Meta.external_binding_name_for_action(action);
        this._undoHotkey.push(() => Main.wm.allowKeybinding(name, Shell.ActionMode.NONE));
        Main.wm.allowKeybinding(name, Shell.ActionMode.NORMAL | Shell.ActionMode.OVERVIEW | Shell.ActionMode.POPUP);
    }

    // ---- when to listen to the mouse ----

    _watchFocus() {
        undo(this._undoFocus);
        const w = global.display.focus_window;
        if (w)
            this._on(w, 'notify::fullscreen', () => this._listen(), this._undoFocus);
        this._listen();
    }

    // Only while switched on and not paused by a fullscreen app in front.
    _listen() {
        const on = this.settings.enabled && !(this.settings.pauseFullscreen && global.display.focus_window?.is_fullscreen());
        if (!on) {
            undo(this._undoListen);
            this._rest();
        } else if (!this._undoListen.length) {
            // up to 1000 times a second, so it only makes sure that frames come
            this._on(this._tracker, 'position-invalidated', () => {
                this._moved = true;
                if (!this._running) {
                    this._running = true;
                    this._timeline.start();
                }
            }, this._undoListen);
        }
    }

    // ---- where things are ----

    _now() {
        return Math.floor(GLib.get_monotonic_time() / 1000);
    }

    // {px: a monitor's pixels per stage unit, scale: its scale}. They are the same when the stage is laid out in logical pixels;
    // laid out in real ones, px is 1.
    _scaleOf(m) {
        const middle = new Mtk.Rectangle({x: m.x + Math.floor(m.width / 2), y: m.y + Math.floor(m.height / 2), width: 1, height: 1});
        const [ok, , , found] = global.stage.get_capture_final_size(middle);
        const px = ok && found > 0 ? found : 1;
        return {px, scale: m.geometry_scale > 0 ? m.geometry_scale : px};
    }

    // The main monitor's pixel density, from the size it reports, as on Windows. Mutter tells it over D-Bus.
    _measureMain() {
        this._mainPxPerCm = 0;
        const main = Main.layoutManager.primaryMonitor;
        this._cancel?.cancel();
        if (!main)
            return;
        const side = Math.max(main.width, main.height) * this._scaleOf(main).px;
        const cancel = this._cancel = new Gio.Cancellable();
        Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig', 'org.gnome.Mutter.DisplayConfig',
            'GetResources', null, null, Gio.DBusCallFlags.NONE, 5000, cancel, this._safe((bus, res) => {
                if (cancel.is_cancelled())
                    return;
                let mm = 0;
                try {
                    const outputs = bus.call_finish(res).recursiveUnpack()[2];
                    const about = outputs.map(o => o[7]).find(o => o.primary);
                    mm = Math.max(about?.['width-mm'] ?? 0, about?.['height-mm'] ?? 0);
                } catch (e) {   // no size: then its scale has to do
                    console.warn(`${Settings.NAME}: ${e.message}`);
                }
                this._mainPxPerCm = mm >= 150 && mm <= 2500 && side >= 320 ? side / (mm / 10) : 0;
                this._mon = null;
            }));
    }

    // The monitor the pointer is on, or null. Speeds are set in cm/s as measured on the main monitor; the pointer moves further
    // on one with more scaling, so scaling by it keeps the same hand speed everywhere.
    _monitorAt(at) {
        const inside = m => at.x >= m.x && at.x < m.x + m.width && at.y >= m.y && at.y < m.y + m.height;
        if (this._mon && inside(this._mon))
            return this._mon;
        this._stop();   // so the trail doesn't smear across the gap between monitors
        const m = Main.layoutManager.monitors.find(inside);
        if (!m)
            return null;
        const {px, scale} = this._scaleOf(m), main = this._scaleOf(Main.layoutManager.primaryMonitor ?? m);
        this._engine.pxPerCm = (this._mainPxPerCm || Math.max(20, 96 * main.scale / 2.54)) * scale / main.scale;
        this._engine.w = m.width * px;
        this._engine.h = m.height * px;
        return (this._mon = {x: m.x, y: m.y, width: m.width, height: m.height, px, scale});
    }

    // The cursor as mutter draws it, in the monitor's pixels, or null. The tracker's scale turns picture pixels into stage units,
    // but since GNOME 48 it is 1 for the theme's cursors, whatever they are drawn at (theme.js).
    _cursor(mon) {
        const tracker = this._tracker, texture = tracker.get_sprite();
        if (!texture || (!this._undoHide.length && !tracker.get_pointer_visible()))
            return null;
        const w = texture.get_width(), h = texture.get_height(), [hx, hy] = tracker.get_hot(), nominal = Meta.prefs_get_cursor_size();
        let s = tracker.get_scale();
        // GNOME 46 and 47 tell it; laid out in real pixels, the pictures are drawn as they are
        if (s === 1 && global.backend.get_cursor_tracker && Math.abs(mon.px - mon.scale) < 0.01)
            s = this._cursorTheme.unitsPerPixel(w, mon.px);
        const p = {texture, w: Math.max(1, lround(w * s * mon.px)), h: Math.max(1, lround(h * s * mon.px)),
            hx: Math.round(hx * s) * mon.px, hy: Math.round(hy * s) * mon.px};
        // Windows' 32 px pointer shows an arrow 19 px high, and Linux themes one about that size at 24.
        p.size = Math.max(p.w, p.h, Math.floor(nominal * mon.scale * 32 / 24 + 0.5));
        p.smooth = p.w !== w || p.h !== h;
        return p;
    }

    // ---- each frame ----

    _frame() {
        const now = this._now(), e = this._engine, set = this.settings;
        this._frameAt = now;
        if (this._moved) {
            this._moved = false;
            this._movedAt = now;
        }
        if (!this._shown && !e.awake(set, now) && now - this._movedAt > IDLE_MS) {
            this._rest();
            return;
        }
        const [at] = this._tracker.get_pointer();
        const mon = this._monitorAt(at), p = mon && this._cursor(mon);
        if (!p) {   // no cursor, or one its app made invisible
            this._stop();
            return;
        }
        // mutter puts the picture's corner on the pixel at or before this
        const x = Math.floor((at.x - mon.x) * mon.px - p.hx), y = Math.floor((at.y - mon.y) * mon.px - p.hy);
        if (this._picture && (this._picture.hx !== p.hx || this._picture.hy !== p.hy))
            e.shift(x, y);
        this._picture = p;
        e.sample(set, x, y, now);
        const trail = e.render(set, p, now);
        if (trail)
            this._show(trail, p, mon);
        else
            this._clear();
        // Never without its trail; the two change in the same frame. Once the trail was too faint to draw (not just without a path,
        // as after a hiccup), the cursor stays until the fast movement ends, or it would blink.
        this._faint = e.hideWanted && (this._faint || (!trail && this._undoHide.length > 0 && e.hist.length > 1 && e.lastMove === now));
        if (e.hideWanted && trail && !this._faint)
            this._hideCursor();
        else
            undo(this._undoHide);
    }

    // No trail, and the cursor back.
    _stop() {
        undo(this._undoHide);
        this._engine.reset();
        this._picture = null;
        this._clear();
    }

    // ... and no more frames until the mouse moves.
    _rest() {
        this._stop();
        if (this._running)
            this._timeline.stop();
        this._running = this._moved = false;
        this._content.free();
    }

    // Hiding is an inhibitor since GNOME 49. Before, it was a switch that every mouse event turns back on, so it is turned off
    // again each time, as the shell's magnifier does.
    _hideCursor() {
        const list = this._undoHide, tracker = this._tracker, seat = this._seat;
        if (list.length)
            return;
        // without this the app under the pointer would be told that the pointer has left
        seat.inhibit_unfocus();
        list.push(() => seat.uninhibit_unfocus());
        if (tracker.inhibit_cursor_visibility) {
            tracker.inhibit_cursor_visibility();
            list.push(() => tracker.uninhibit_cursor_visibility());
        } else {
            list.push(() => tracker.set_pointer_visible(true));
            tracker.set_pointer_visible(false);
            this._on(tracker, 'visibility-changed', () => {
                if (tracker.get_pointer_visible())
                    tracker.set_pointer_visible(false);
            }, list);
        }
        const id = GLib.timeout_add(GLib.PRIORITY_DEFAULT, STALL_MS, this._safe(() => {
            if (this._now() - this._frameAt >= STALL_MS)
                this._rest();
            return GLib.SOURCE_CONTINUE;
        }));
        list.push(() => GLib.source_remove(id));
    }

    _show(trail, p, mon) {
        // The actor goes on a whole stage unit (at a fractional scale the stage would round its place) and the trail inside it at
        // (ox, oy), so that each copy lands on its pixel.
        const x = mon.x + trail.x / mon.px, y = mon.y + trail.y / mon.px, ax = Math.floor(x), ay = Math.floor(y);
        this._content.trail = {...trail, x: x - ax, y: y - ay, texture: p.texture, pw: p.w, ph: p.h, scale: mon.px, smooth: p.smooth};
        this._actor.set_position(ax, ay);
        this._actor.set_size(Math.ceil(x - ax + trail.w / mon.px), Math.ceil(y - ay + trail.h / mon.px));
        if (Main.uiGroup.get_last_child() !== this._actor)
            Main.uiGroup.set_child_above_sibling(this._actor, null);
        if (!this._shown) {
            this._setUnredirect(false);
            this._shown = true;
            this._actor.show();
        }
        this._content.invalidate();
    }

    _clear() {
        if (!this._shown)
            return;
        this._shown = false;
        this._setUnredirect(true);
        this._content.trail = null;
        this._actor.hide();
    }

    // A fullscreen window shown directly, not composited, would cover the trail.
    _setUnredirect(on) {
        const what = on ? 'enable_unredirect' : 'disable_unredirect';
        if (global.compositor?.[what])
            global.compositor[what]();
        else   // until GNOME 47
            Meta[`${what}_for_display`](global.display);
    }
}
