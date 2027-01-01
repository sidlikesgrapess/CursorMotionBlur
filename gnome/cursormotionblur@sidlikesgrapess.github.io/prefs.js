// The settings window, mirroring the Windows one (src/ui.c) and linux/app/ui.c: same controls, same words. Every change
// is written to the settings file at once; the extension watches that file, and so does this window, so changes made
// elsewhere (the hotkey, the top bar menu) show up here.
import Adw from 'gi://Adw';
import Gdk from 'gi://Gdk';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Gtk from 'gi://Gtk';
import Soup from 'gi://Soup?version=3.0';

import {ExtensionPreferences} from 'resource:///org/gnome/Shell/Extensions/js/extensions/prefs.js';

import * as Settings from './settings.js';

const MODIFIER_KEYS = new Set([Gdk.KEY_Shift_L, Gdk.KEY_Shift_R, Gdk.KEY_Control_L, Gdk.KEY_Control_R, Gdk.KEY_Caps_Lock,
    Gdk.KEY_Shift_Lock, Gdk.KEY_Meta_L, Gdk.KEY_Meta_R, Gdk.KEY_Alt_L, Gdk.KEY_Alt_R, Gdk.KEY_Super_L, Gdk.KEY_Super_R,
    Gdk.KEY_Hyper_L, Gdk.KEY_Hyper_R, Gdk.KEY_ISO_Level3_Shift, Gdk.KEY_ISO_Level5_Shift, Gdk.KEY_Mode_switch]);

function modsOf(state) {
    return (state & Gdk.ModifierType.CONTROL_MASK ? Settings.MOD_CONTROL : 0) |
        (state & Gdk.ModifierType.ALT_MASK ? Settings.MOD_ALT : 0) |
        (state & Gdk.ModifierType.SHIFT_MASK ? Settings.MOD_SHIFT : 0);
}

// "2.1.0-alpha" -> [2, 1, 0, true]
function parseVersion(v) {
    const m = /^v?(\d+)\.(\d+)(?:\.(\d+))?(-.+)?/.exec(v ?? '');
    return m ? [+m[1], +m[2], +(m[3] ?? 0), !!m[4]] : null;
}

function newer(a, b) {   // is version a newer than b?
    for (let i = 0; i < 3; i++) {
        if (a[i] !== b[i])
            return a[i] > b[i];
    }
    return b[3] && !a[3];   // a release is newer than its own pre-release
}

export default class CursorMotionBlurPrefs extends ExtensionPreferences {
    fillPreferencesWindow(window) {
        const version = this.metadata['version-name'] ?? `${this.metadata.version}`;
        let set = Settings.load(), changed = {};   // changed: what isn't in the file yet
        let loading = 0, capturing = false, swallow = 0, saveTimer = 0, reloadTimer = 0, checking = false;
        let updMsg = '', updUrl = '';

        window.set_title(`${Settings.NAME} v${version}`);
        window.set_default_size(460, 820);
        window.set_search_enabled(false);

        const change = (key, value) => {
            set[key] = changed[key] = value;
        };
        const save = () => {
            if (saveTimer) {
                GLib.source_remove(saveTimer);
                saveTimer = 0;
            }
            Settings.change(changed);
            changed = {};
        };
        // while dragging, save every ~60 ms (the last value always gets its turn), so the extension follows the slider
        const saveSoon = () => {
            if (!saveTimer) {
                saveTimer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 60, () => {
                    saveTimer = 0;
                    save();
                    return GLib.SOURCE_REMOVE;
                });
            }
        };

        const page = new Adw.PreferencesPage();
        window.add(page);

        // ---- on/off and the hotkey ----
        const top = new Adw.PreferencesGroup();
        page.add(top);
        const enabledRow = new Adw.SwitchRow({title: 'Enable motion blur'});
        enabledRow.connect('notify::active', () => {
            if (loading)
                return;
            change('enabled', enabledRow.active);
            save();
        });
        top.add(enabledRow);
        const hotBtn = new Gtk.Button({valign: Gtk.Align.CENTER});
        const hotRow = new Adw.ActionRow({title: 'Toggle hotkey', activatable_widget: hotBtn});
        hotRow.add_suffix(hotBtn);
        top.add(hotRow);

        // ---- sliders: the label above, as on Windows ----
        const sliders = {};
        const slider = (group, key, lo, hi, tick) => {
            const box = new Gtk.Box({orientation: Gtk.Orientation.VERTICAL, spacing: 4, margin_top: 10, margin_bottom: 6,
                margin_start: 12, margin_end: 12});
            const label = new Gtk.Label({xalign: 0});
            const scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, lo, hi, 1);
            scale.set_draw_value(false);
            scale.set_increments(Math.max(1, Math.floor(tick / 5)), tick);
            for (let v = Math.ceil(lo / tick) * tick; v <= hi; v += tick)
                scale.add_mark(v, Gtk.PositionType.BOTTOM, null);
            scale.connect('value-changed', () => {
                if (loading)
                    return;
                change(key, Math.round(scale.get_value()));
                showLabels();
                saveSoon();
            });
            box.append(label);
            box.append(scale);
            const row = new Adw.PreferencesRow({activatable: false, child: box});
            group.add(row);
            sliders[key] = {label, scale, row};
        };
        const blur = new Adw.PreferencesGroup();
        page.add(blur);
        slider(blur, 'opacity', 1, 100, 10);
        slider(blur, 'drawSpeedCm', 0, 50, 5);
        slider(blur, 'trailMs', 10, 150, 10);

        const more = new Adw.PreferencesGroup();
        page.add(more);
        const hideRow = new Adw.SwitchRow({title: 'Hide the real cursor when moving very fast'});
        hideRow.connect('notify::active', () => {
            if (loading)
                return;
            change('hideWhenFast', hideRow.active);
            sliders.hideSpeedCm.row.set_sensitive(set.hideWhenFast);
            save();
        });
        more.add(hideRow);
        slider(more, 'hideSpeedCm', 20, 300, 20);
        const pauseRow = new Adw.SwitchRow({title: 'Pause in fullscreen apps and games'});
        pauseRow.connect('notify::active', () => {
            if (loading)
                return;
            change('pauseFullscreen', pauseRow.active);
            save();
        });
        more.add(pauseRow);

        // ---- version and reset ----
        const last = new Adw.PreferencesGroup();
        page.add(last);
        const updBtn = new Gtk.Button({valign: Gtk.Align.CENTER});
        const updRow = new Adw.ActionRow({title: `Version ${version}`});
        updRow.add_suffix(updBtn);
        last.add(updRow);
        const resetBtn = new Gtk.Button({label: 'Reset to defaults', halign: Gtk.Align.START, margin_top: 12});
        last.add(resetBtn);

        // ---- showing values ----
        const showHotkey = () => {
            hotBtn.set_label(capturing ? 'Press new keys...' : Settings.hotkeyText(set.hotMods, set.hotKey));
        };
        const showLabels = () => {
            sliders.opacity.label.set_label(`Trail opacity: ${set.opacity}%`);
            sliders.drawSpeedCm.label.set_label(set.drawSpeedCm
                ? `Minimum blur speed: ${set.drawSpeedCm} cm/s on the main screen` : 'Minimum blur speed: none, blur at any speed');
            sliders.trailMs.label.set_label(`Trail length: ${set.trailMs} ms`);
            sliders.hideSpeedCm.label.set_label(`Hide above speed: ${set.hideSpeedCm} cm/s on the main screen`);
        };
        const showUpdate = () => {
            updRow.set_title(updMsg || `Version ${version}`);
            updBtn.set_label(updUrl ? 'Download' : 'Check for updates');
            updBtn.set_sensitive(!checking);
        };
        const loadValues = () => {
            loading++;
            enabledRow.set_active(set.enabled);
            hideRow.set_active(set.hideWhenFast);
            pauseRow.set_active(set.pauseFullscreen);
            for (const key of Object.keys(sliders))
                sliders[key].scale.set_value(set[key]);
            sliders.hideSpeedCm.row.set_sensitive(set.hideWhenFast);
            showHotkey();
            showLabels();
            loading--;
        };

        resetBtn.connect('clicked', () => {   // everything except on/off
            for (const [key, value] of Object.entries(Settings.DEFAULTS).filter(([k]) => k !== 'enabled'))
                change(key, value);
            save();
            loadValues();
        });

        // ---- update check: the releases page redirects to the newest version's tag ----
        updBtn.connect('clicked', () => {
            if (updUrl) {
                new Gtk.UriLauncher({uri: updUrl}).launch(window, null, (l, res) => {
                    try {
                        l.launch_finish(res);
                    } catch {}
                });
                return;
            }
            if (checking)
                return;
            checking = true;
            updMsg = 'Checking...';
            showUpdate();
            const session = new Soup.Session({timeout: 8});
            const msg = Soup.Message.new('HEAD', `https://github.com/${Settings.REPO}/releases/latest`);
            msg.set_flags(Soup.MessageFlags.NO_REDIRECT);
            session.send_and_read_async(msg, GLib.PRIORITY_DEFAULT, null, (s, res) => {
                let ok = true;
                try {
                    s.send_and_read_finish(res);
                } catch {
                    ok = false;
                }
                const status = msg.get_status();
                const loc = ok ? msg.get_response_headers().get_one('Location') ?? '' : '';
                const tag = /\/tag\/(v[^/?#]+)/.exec(loc)?.[1];
                const theirs = parseVersion(tag), ours = parseVersion(version);
                updUrl = '';
                if (!ok || status === 0)
                    updMsg = "Can't check (offline?)";
                else if (status === 403 || status === 429)
                    updMsg = 'GitHub is busy, try later';
                else if (!theirs || !ours)
                    updMsg = "Couldn't read version";
                else if (newer(theirs, ours)) {
                    updMsg = `${tag} is available`;
                    updUrl = loc;
                } else {
                    updMsg = `Up to date (v${version})`;
                }
                checking = false;
                showUpdate();
            });
        });

        // ---- hotkey picking ----
        // The bus name asks the extension to let go of the current hotkey: else pressing it would toggle the blur instead of
        // reaching us.
        let name = 0;
        const capture = on => {
            capturing = on;
            if (on && !name)
                name = Gio.bus_own_name(Gio.BusType.SESSION, Settings.PICKING, Gio.BusNameOwnerFlags.NONE, null, null, null);
            if (!on && name) {
                Gio.bus_unown_name(name);
                name = 0;
            }
            showHotkey();
        };
        hotBtn.connect('clicked', () => {
            capture(true);
            hotBtn.grab_focus();
        });
        const cancelCapture = () => {
            if (capturing)
                capture(false);
        };
        const focus = new Gtk.EventControllerFocus();
        focus.connect('leave', cancelCapture);
        hotBtn.add_controller(focus);
        const keys = new Gtk.EventControllerKey({propagation_phase: Gtk.PropagationPhase.CAPTURE});   // before the button sees them
        keys.connect('key-pressed', (c, keyval, keycode, state) => {
            if (swallow)
                return true;
            if (!capturing)
                return false;
            if (keyval === Gdk.KEY_Escape) {
                cancelCapture();
                swallow = keycode;
                return true;
            }
            if (MODIFIER_KEYS.has(keyval))
                return true;   // modifier only: wait for the real key
            const mods = modsOf(state);
            if (!mods)
                return true;   // without Ctrl, Alt or Shift it would fire while typing in any program
            // the key as the layout names it with no modifier held, so Shift+1 is "Shift+1", not "Shift+!"
            const event = c.get_current_event();
            const [ok, sym] = event ? window.get_display().translate_key(keycode, 0, event.get_layout()) : [false, 0];
            const vk = ok ? Settings.vkFromKeyName(Gdk.keyval_name(sym)) : 0;
            if (!vk)
                return true;
            swallow = keycode;
            change('hotMods', mods);
            change('hotKey', vk);
            save();
            capture(false);
            return true;
        });
        keys.connect('key-released', (c, keyval, keycode) => {
            if (swallow === keycode)
                swallow = 0;
        });
        window.add_controller(keys);
        window.connect('notify::is-active', () => {   // losing focus cancels picking
            if (!window.is_active) {
                cancelCapture();
                swallow = 0;
            }
        });

        // ---- the file changed elsewhere ----
        GLib.mkdir_with_parents(Settings.settingsDir(), 0o755);
        const monitor = Gio.File.new_for_path(Settings.settingsDir()).monitor_directory(Gio.FileMonitorFlags.WATCH_MOVES, null);
        monitor.connect('changed', (m, file, other) => {
            if (file?.get_basename() !== 'settings.ini' && other?.get_basename() !== 'settings.ini')
                return;
            if (reloadTimer)
                GLib.source_remove(reloadTimer);
            reloadTimer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 100, () => {
                reloadTimer = 0;
                if (saveTimer)
                    return GLib.SOURCE_REMOVE;   // our own write is still due: it wins
                const s = Settings.load();
                if (!Settings.same(s, set)) {   // our own writes come back equal, so a drag isn't disturbed
                    set = s;
                    loadValues();
                }
                return GLib.SOURCE_REMOVE;
            });
        });
        window.connect('close-request', () => {
            cancelCapture();
            if (saveTimer)
                save();
            if (reloadTimer)
                GLib.source_remove(reloadTimer);
            reloadTimer = 0;
            monitor.cancel();
            return false;
        });

        loadValues();
        showUpdate();
        return Promise.resolve();
    }
}
