// How large the shell draws the pictures of the cursor theme. It keeps that to itself (its tracker says "scale 1"), so this follows
// its rules: mutter's meta-cursor-xcursor.c (and meta-cursor-sprite-xcursor.c before GNOME 50) and the shell's st-cursor.c.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';

// The pictures of a classic theme (an Xcursor file): {width: the cursor size it is meant for}, or {} if there is no such file.
export function classicSizes(bytes) {
    const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), u32 = at => v.getUint32(at, true), sizes = {};
    if (bytes.length < 16 || u32(0) !== 0x72756358)   // "Xcur"
        return sizes;
    for (let i = 0, at = 16; i < Math.min(u32(12), 1000) && at + 12 <= bytes.length; i++, at += 12) {
        const size = u32(at + 4), head = u32(at + 8);
        if (u32(at) === 0xfffd0002 && head + 20 <= bytes.length)   // a picture
            sizes[u32(head + 16)] ??= size;
    }
    return sizes;
}

export class CursorTheme {
    _load(name) {
        const data = [GLib.get_user_data_dir(), ...GLib.get_system_data_dirs()];
        this.name = name;
        // since GNOME 51: SVG pictures, also inside the shell
        const roots = [...data.map(d => Gio.File.new_for_path(d)), Gio.File.new_for_uri('resource:///org/gnome/shell/cursor-theme')];
        this.scalable = 'CURSOR_EXTENSION_POINT_NAME' in Meta && roots.some(r => r.resolve_relative_path(`icons/${name}/cursors_scalable/default/metadata.json`).query_exists(null));
        this.sizes = {};
        const dirs = [`${GLib.get_home_dir()}/.icons`, ...data.map(d => `${d}/icons`)], read = path => {
            try {
                return GLib.file_get_contents(path)[1];
            } catch {
                return null;
            }
        };
        // a theme without pictures takes those of the ones it inherits from, and at last the default's
        const themes = [name, 'default'];
        for (let i = 0; i < themes.length && i < 20; i++) {
            for (const dir of dirs) {
                const pictures = read(`${dir}/${themes[i]}/cursors/left_ptr`);
                if (pictures) {
                    this.sizes = classicSizes(pictures);
                    return;
                }
                const parents = new TextDecoder().decode(read(`${dir}/${themes[i]}/index.theme`) ?? new Uint8Array()).match(/^Inherits\s*=\s*(.+)$/m);
                themes.splice(i + 1, 0, ...parents?.[1].split(/[,;\s]+/).filter(t => t && !themes.includes(t)) ?? []);
            }
        }
    }

    // Stage units per pixel of a picture w wide, shown on a monitor with px pixels per stage unit. An app's own picture can be
    // "scale 1" too, so only the width the theme has for this monitor counts as the theme's. The app's is drawn as it is, or, if
    // the app gave it a size (wp_viewport), at one that nobody tells. One at least as large as the cursor size on this monitor is
    // taken for a sized one made at the monitor's scale. Wrong for a large picture without a size, 64 px at 200%: its trail is half
    // as large as it is; and for a sized one made at another scale.
    unitsPerPixel(w, px) {
        const size = Meta.prefs_get_cursor_size(), name = Meta.prefs_get_cursor_theme(), wanted = size * Math.ceil(px), own = px > 1 && w >= size * px ? 1 / px : 1;
        if (this.name !== name)
            this._load(name);
        if (this.scalable) {   // 4/3 of the cursor size, in the themes there are; drawn at whole units, but made from the unrounded number
            const units = size * 4 / 3;
            return Math.floor(units * px) === w ? Math.floor(units) / w : own;
        }
        const nominal = Object.values(this.sizes);
        if (nominal.length) {   // the nearest one, stretched to the wanted size
            const nearest = nominal.reduce((a, b) => (Math.abs(b - wanted) < Math.abs(a - wanted) ? b : a));
            return this.sizes[w] === nearest ? Math.ceil(w * size / nearest) / w : own;
        }
        return 1 / Math.max(1, Math.min(Math.round(w / size), Math.ceil(px)));   // an unknown theme: a guess
    }
}
