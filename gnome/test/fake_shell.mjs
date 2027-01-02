// Just enough of GNOME Shell for extension.js to run in node: the gi:// and resource:// modules it imports, as each GNOME version
// has them, with a clock, a mouse and frames the test drives. It counts everything the extension must give back, and can make any
// one call into the shell throw. What each version has was read from mutter's and gnome-shell's sources.
import {registerHooks} from 'node:module';

const modules = {};   // specifier: {export: value}
globalThis.fakeModules = modules;
registerHooks({
    resolve(spec, context, next) {
        return /^(gi|resource):/.test(spec) ? {url: `fake:${spec}`, format: 'module', shortCircuit: true} : next(spec, context);
    },
    load(url, context, next) {
        if (!url.startsWith('fake:'))
            return next(url, context);
        const spec = url.slice(5), from = `globalThis.fakeModules[${JSON.stringify(spec)}]`;
        const source = Object.keys(modules[spec]).map(k => (k === 'default' ? `export default ${from}.default;` : `export const ${k} = ${from}.${k};`)).join('\n');
        return {format: 'module', source, shortCircuit: true};
    },
});

export const shell = {};   // the state, see boot()

// One call into the shell. The one numbered shell.failAt throws: before it does anything, or after if it gives something back.
function call(name, fn, givesBack = false) {
    shell.calls.push(name);
    const fails = shell.calls.length === shell.failAt;
    if (fails && !givesBack)
        throw new Error(`fake failure in ${name}`);
    const r = fn();
    if (fails)
        throw new Error(`fake failure in ${name}`);
    return r;
}

class Emitter {
    constructor(name) {
        this.name = name;
        this.handlers = new Map();
        shell.emitters.push(this);
    }

    connect(signal, fn) {
        return call(`${this.name}.connect ${signal}`, () => {
            this.handlers.set(++shell.nextId, [signal, fn]);
            return shell.nextId;
        });
    }

    disconnect(id) {
        call(`${this.name}.disconnect`, () => {
            if (!this.handlers.delete(id))
                throw new Error(`${this.name}: no handler ${id}`);
        }, true);
    }

    emit(signal, ...args) {
        for (const [s, fn] of [...this.handlers.values()]) {
            if (s === signal)
                fn(this, ...args);   // the shell would log an exception; here it fails the test
        }
    }
}

class Actor extends Emitter {
    constructor(props = {}) {
        super(props.name ?? 'actor');
        Object.assign(this, {children: [], visible: true, parent: null}, props);
        shell.actors.add(this);
    }

    add_child(c) {
        call('add_child', () => {
            this.children.push(c);
            c.parent = this;
        });
    }

    get_last_child() { return call('get_last_child', () => this.children.at(-1) ?? null); }
    set_child_above_sibling(c) { call('set_child_above_sibling', () => this.children.push(...this.children.splice(this.children.indexOf(c), 1))); }
    set_position(x, y) { call('set_position', () => Object.assign(this, {x, y})); }
    set_size(width, height) { call('set_size', () => Object.assign(this, {width, height})); }
    show() { call('show', () => (this.visible = true)); }
    hide() { call('hide', () => (this.visible = false), true); }
    destroy() {
        call('destroy', () => {
            this.parent?.children.splice(this.parent.children.indexOf(this), 1);
            shell.actors.delete(this);
        }, true);
    }
}

// The canvas trail.js draws on: its copies are painted as if they were on the screen.
class LayerNode {
    static new_to_framebuffer(target) { return call('canvas layer', () => Object.assign(new LayerNode(), {target, nodes: []})); }
    add_child(c) { call('canvas add_child', () => this.nodes.push(c)); }
    add_texture_rectangle(b, u1, v1, u2, v2) {
        call('canvas on the screen', () => {
            const sx = (b.x2 - b.x1) / (u2 * this.target.w), sy = (b.y2 - b.y1) / (v2 * this.target.h);
            shell.painted.push(...this.nodes);
            for (const n of this.nodes)
                n.rects = n.rects.map(r => [b.x1 + r[0] * sx, b.y1 + r[1] * sy, b.x1 + r[2] * sx, b.y1 + r[3] * sy]);
        });
    }
}

class PipelineNode {
    static new(pipeline) { return call('canvas node', () => Object.assign(new PipelineNode(), {alpha: pipeline.opacity - 1, rects: []})); }
    add_rectangle(b) { call('canvas rectangle', () => this.rects.push([b.x1, b.y1, b.x2, b.y2])); }
}

class Pipeline {
    static new() { return call('canvas pipeline', () => new Pipeline()); }
    copy() { return call('canvas pipeline copy', () => new Pipeline()); }
    add_snippet() { call('canvas snippet', () => {}); }
    set_layer_texture() {}
    set_layer_filters() {}
    set_layer_wrap_mode() {}
    get_uniform_location() { return 1; }
    set_uniform_1f(at, v) { call('canvas uniform', () => (this.opacity = v)); }
}

class PaintNode {
    constructor(texture, color, filter) { call('new TextureNode', () => Object.assign(this, {texture, alpha: color?.alpha, filter, rects: []})); }
    add_child(c) { call('node.add_child', () => shell.painted.push(c)); }
    add_rectangle(b) { call('add_rectangle', () => this.rects.push([b.x1, b.y1, b.x2, b.y2])); }
}

const source = (ms, fn, repeat) => call('add source', () => {
    shell.sources.set(++shell.nextId, {at: shell.us + ms * 1000, ms, fn, repeat});
    return shell.nextId;
});

const picture = (w, h) => ({get_width: () => w, get_height: () => h});

// The tracker of each version: since 49 hiding is counted; before, it is a switch that every mouse event turns on.
function makeTracker(v) {
    const t = new Emitter('tracker');
    let inhibitors = 0, showing = true;
    Object.assign(t, {
        sprite: picture(24, 24), hot: [3, 1], scale: 1, invisible: false,
        get_sprite: () => call('get_sprite', () => (v >= 50 && !shell.unfocus && !t.get_pointer_visible() ? null : t.sprite)),
        get_hot: () => call('get_hot', () => t.hot),
        get_scale: () => call('get_scale', () => t.scale),
        get_pointer: () => call('get_pointer', () => [{...shell.pointer}, 0]),
        get_pointer_visible: () => !t.invisible && (v >= 49 ? inhibitors <= 0 : showing),
        mouseEvent: () => v < 49 && !showing && set(true),
    });
    const set = on => {
        showing = on;
        if (!on && !shell.unfocus)
            shell.leaves++;   // the app under the pointer is told that it left
        t.emit('visibility-changed');
    };
    if (v >= 49) {
        t.inhibit_cursor_visibility = () => call('inhibit', () => ++inhibitors === 1 && set(false));
        t.uninhibit_cursor_visibility = () => call('uninhibit', () => --inhibitors === 0 && set(true), true);
    } else {
        t.set_pointer_visible = on => call(on ? 'pointer on' : 'pointer off', () => on !== showing && set(on), on);
    }
    return t;
}

// Starts a shell of GNOME version v. Only before the extension is imported does it matter which modules exist.
export function boot(v, {x11 = false, failAt = 0, settings = null, scale = 1, monitors = null, canvas = true, theme = {}} = {}) {
    Object.assign(shell, {
        v, failAt, calls: [], emitters: [], actors: new Set(), sources: new Map(), nextId: 100, us: 5e6, pointer: {x: 500, y: 500}, unfocus: 0,
        leaves: 0, unredirect: 0, accels: new Map(), allowed: new Map(), painted: [], notes: [], errors: [], disabled: false, files: 0, file: settings,
        saves: 0, taken: false, mm: 344, dark: false, menu: null, watch: null, reply: null, timeline: null, prefs: false, picking: null, snippets: 0, theme,   // theme: {path: bytes} of its files
    });
    shell.tracker = makeTracker(v);
    const seat = {
        inhibit_unfocus: () => call('inhibit_unfocus', () => shell.unfocus++),
        uninhibit_unfocus: () => call('uninhibit_unfocus', () => shell.unfocus--, true),
    };
    const clutterBackend = {get_default_seat: () => call('get_default_seat', () => seat), get_cogl_context: () => ({})};
    const off = () => call('disable_unredirect', () => shell.unredirect++), on = () => call('enable_unredirect', () => shell.unredirect--, true);
    const M = (x, w, h, geometry_scale = scale, px = geometry_scale) => ({x, y: 0, width: w, height: h, geometry_scale, px});
    const mons = monitors?.map(m => M(...m)) ?? [M(0, 1920, 1080)];
    const display = Object.assign(new Emitter('display'), {
        focus_window: null,
        grab_accelerator: (a, flags) => call('grab_accelerator', () => (shell.grabFlags = flags, shell.taken ? 0 : (shell.accels.set(++shell.nextId, a), shell.nextId))),
        ungrab_accelerator: id => call('ungrab_accelerator', () => shell.accels.delete(id), true),
    });
    globalThis.global = {
        display,
        backend: v >= 48 ? {get_cursor_tracker: () => call('get_cursor_tracker', () => shell.tracker)} : {},
        compositor: v >= 48 ? {disable_unredirect: off, enable_unredirect: on} : {},
        stage: {
            ...v >= 47 && {context: {get_backend: () => clutterBackend}},
            get_capture_final_size: r => call('get_capture_final_size', () => {
                const m = mons.find(o => r.x >= o.x && r.x < o.x + o.width);
                return [!!m, 1, 1, m?.px ?? 0];
            }),
        },
    };
    globalThis.logError = e => shell.errors.push(e.message);

    class Timeline extends Emitter {
        constructor(p) { super('timeline'); Object.assign(this, p, {playing: false}); shell.timeline = this; }
        start() { call('timeline.start', () => (this.playing = true)); }
        is_playing() { return this.playing; }
        stop() { call('timeline.stop', () => (this.playing = false), true); }
    }
    class Color { constructor(c) { call('new Color', () => Object.assign(this, c)); } }
    const wrong = class { constructor() { throw new Error('not the colour of this version'); } };
    const Clutter = {
        Content: class {}, Actor, Timeline, ActorBox: class { x1 = 0; y1 = 0; x2 = 0; y2 = 0; }, TextureNode: PaintNode,
        ScalingFilter: {LINEAR: 0, NEAREST: 1}, PipelineNode, ...canvas && {LayerNode}, ...v >= 50 && {CursorType: {}}, ...v < 47 && {Color}, ...v < 51 && {get_default_backend: () => clutterBackend},
    };
    const Meta = {
        KeyBindingFlags: {NONE: 0, IGNORE_AUTOREPEAT: 16}, ...v >= 51 && {CURSOR_EXTENSION_POINT_NAME: 'x'}, KeyBindingAction: {NONE: 0}, prefs_get_cursor_size: () => theme.size ?? 24, prefs_get_cursor_theme: () => 'T',
        external_binding_name_for_action: id => call('external_binding_name', () => `external-${id}`),
        ...v < 50 && {is_wayland_compositor: () => !x11}, ...v < 48 && {CursorTracker: {get_for_display: () => shell.tracker},
            disable_unredirect_for_display: off, enable_unredirect_for_display: on},
    };
    const GLib = {
        PRIORITY_DEFAULT: 0, PRIORITY_HIGH: -100, SOURCE_REMOVE: false, SOURCE_CONTINUE: true,
        get_monotonic_time: () => shell.us,
        timeout_add: (p, ms, fn) => source(ms, fn), idle_add: (p, fn) => source(0, fn),
        source_remove: id => call('source_remove', () => {
            if (!shell.sources.delete(id))
                shell.errors.push(`no source ${id}`);   // GLib only warns
        }, true),
        build_filenamev: a => a.join('/'), get_user_config_dir: () => '/cfg', mkdir_with_parents: () => call('mkdir', () => 0),
        get_home_dir: () => '/home', get_user_data_dir: () => '/data', get_system_data_dirs: () => ['/usr/share'],
        file_get_contents: path => {
            if (!path.startsWith('/cfg/')) {
                if (!theme[path])
                    throw new Error('no such file');
                return [true, theme[path]];
            }
            if (shell.file === null)
                throw new Error('no such file');
            return [true, new TextEncoder().encode(shell.file)];
        },
        file_set_contents: (p, text) => call('file_set_contents', () => (shell.saves++, shell.file = text, true)),
    };
    class Cancellable { cancel() { this.gone = true; } is_cancelled() { return !!this.gone; } }
    const file = path => ({
        resolve_relative_path: p => file(`${path}/${p}`), query_exists: () => path in theme,
        monitor_directory: () => call('monitor_directory', () => {
            shell.files++;
            return (shell.watch = Object.assign(new Emitter('files'), {cancel: () => call('files.cancel', () => shell.files--, true)}));
        }),
    });
    const Gio = {
        FileMonitorFlags: {WATCH_MOVES: 0}, DBusCallFlags: {NONE: 0}, Cancellable, icon_new_for_string: () => ({}),
        File: {new_for_path: file, new_for_uri: file},
        BusType: {SESSION: 2}, BusNameWatcherFlags: {NONE: 0},
        bus_watch_name: (t, n, f, up, down) => call('bus_watch_name', () => (shell.picking = {up, down}, down(), 7)),
        bus_unwatch_name: () => call('bus_unwatch_name', () => (shell.picking = null), true),
        DBus: {session: {call: (...a) => call('DBus call', () => (shell.reply = () => a.at(-1)({call_finish: () => call('call_finish', () => ({
            recursiveUnpack: () => [0, [], [[0, 0, 0, [], 'eDP-1', [], [], {'primary': true, 'width-mm': shell.mm, 'height-mm': 193}]]]}))}, {})))}},
    };
    const Item = class extends Emitter {
        constructor(label, on) { super('item'); Object.assign(this, {label, on}); }
        setToggleState(s) {
            call('setToggleState', () => {
                if (this.on !== s)
                    this.emit('toggled', this.on = s);
            });
        }
    };
    const Button = class extends Actor {
        constructor() {
            super({name: 'button'});
            shell.menu = {};
            this.menu = {addMenuItem: i => call('addMenuItem', () => i.label && (shell.menu[i.label] = i)),
                addAction: (label, fn) => call('addAction', () => (shell.menu[label] = {activate: fn}))};
        }
    };
    const Main = {
        uiGroup: new Actor({name: 'uiGroup'}), panel: {addToStatusArea: () => call('addToStatusArea', () => {})},
        layoutManager: Object.assign(new Emitter('layout'), {monitors: mons, primaryMonitor: mons[0]}), sessionMode: new Emitter('sessionMode'),
        notify: (t, m) => shell.notes.push(m), extensionManager: {disableExtension: () => ((shell.disabled = true), shell.ext.disable())},
        wm: {allowKeybinding: (n, m) => call('allowKeybinding', () => (m ? shell.allowed.set(n, m) : shell.allowed.delete(n)), !m)},
    };
    shell.login = new Emitter('login');
    const GObjectBase = class { constructor(...a) { this._init(...a); } _init() {} invalidate() { call('invalidate', () => {}); } };
    // Kept objects, because modules are loaded once: each boot changes what is in them.
    const put = (spec, exports) => {
        modules[spec] ??= Object.fromEntries(Object.keys(exports).map(k => [k, k === 'Extension' ? exports[k] : {}]));
        for (const [k, value] of Object.entries(exports)) {
            if (typeof value === 'function')
                modules[spec][k] = k === 'Extension' ? modules[spec][k] : value;
            else
                Object.assign(Object.keys(modules[spec][k]).reduce((o, n) => (delete o[n], o), modules[spec][k]), value);
        }
    };
    put('gi://Clutter', {default: Clutter});
    put('gi://Cogl', {default: {Color: v >= 47 ? Color : wrong, Pipeline, Snippet: {new: () => (shell.snippets++, {})}, SnippetHook: {}, PipelineFilter: {}, PipelineWrapMode: {}, PixelFormat: {},
        Texture2D: {new_with_format: (c, w, h) => call('canvas texture', () => ({w, h}))},
        Offscreen: {new_with_texture: t => ({...t, allocate: () => call('canvas allocate', () => true), orthographic() {}, set_viewport() {}})}}});
    put('gi://Gio', {default: Gio});
    put('gi://GLib', {default: GLib});
    put('gi://GObject', {default: {Object: GObjectBase, registerClass: (p, c) => c ?? p}});
    put('gi://Meta', {default: Meta});
    put('gi://Mtk', {default: {Rectangle: class { constructor(r) { Object.assign(this, r); } }}});
    put('gi://Shell', {default: {ActionMode: {NONE: 0, NORMAL: 1, OVERVIEW: 2, POPUP: 4}}});
    put('gi://St', {default: {Icon: class extends Actor { constructor() { super({name: 'icon'}); } }}});
    shell.main = Main;
    shell.Button = Button;
    shell.Item = Item;
    modules['resource:///org/gnome/shell/misc/loginManager.js'] ??= {getLoginManager: () => call('getLoginManager', () => shell.login)};
    modules['resource:///org/gnome/shell/ui/panelMenu.js'] ??= {Button: function (...a) { return new shell.Button(...a); }};
    modules['resource:///org/gnome/shell/ui/popupMenu.js'] ??= {PopupSwitchMenuItem: function (...a) { return new shell.Item(...a); },
        PopupSeparatorMenuItem: function () { return {}; }};
    modules['resource:///org/gnome/shell/extensions/extension.js'] ??= {Extension: class {
        uuid = 'cursormotionblur@sidlikesgrapess.github.io'; path = '/ext';
        openPreferences() { call('openPreferences', () => (shell.prefs = true)); }
    }};
    // through a proxy: `import * as Main` keeps what it saw first
    modules['resource:///org/gnome/shell/ui/main.js'] ??= Object.fromEntries(Object.keys(Main).map(k => [k, new Proxy(function () {}, {
        get: (t, p) => { const o = shell.main[k], x = o[p]; return typeof x === 'function' ? x.bind(o) : x; },
        apply: (t, self, a) => shell.main[k](...a)})]));
    shell.base = shell.actors.size;
}

// Lets ms pass: timers and idles run when due, one frame every `step` ms while a timeline plays, painted as the shell does.
export function pass(ms, step = 8) {
    for (const end = shell.us + ms * 1000; shell.us < end;) {
        shell.us = Math.min(end, shell.us + step * 1000);
        runSources();
        if (shell.timeline?.playing && !shell.dark) {
            shell.timeline.emit('new-frame', 0);
            paint();
        }
    }
    runSources();
}

function runSources() {
    for (let round = 0; round < 20; round++) {
        const due = [...shell.sources].filter(([, s]) => s.at <= shell.us);
        if (!due.length)
            return;
        for (const [id, s] of due) {
            if (!shell.sources.has(id))
                continue;
            s.at = shell.us + Math.max(s.ms, 1) * 1000;
            if (!s.fn())
                shell.sources.delete(id);
        }
    }
    throw new Error('a timer without end');
}

function paint() {
    const a = shell.main.uiGroup.children.find(c => c.content);
    shell.painted = [];
    if (a?.visible)
        a.content.vfunc_paint_content(a, {add_child: c => c instanceof LayerNode || shell.painted.push(c)}, {});
}

export function move(dx, dy = 0) {
    shell.pointer.x += dx;
    shell.pointer.y += dy;
    shell.tracker.mouseEvent();
    shell.tracker.emit('position-invalidated');
}

// n frames of dx, dy each, `reports` mouse reports in each
export function flick(n, dx, dy = 0, reports = 1) {
    if (shell.pointer.x + n * dx > 1900)   // stay on the monitor
        Object.assign(shell.pointer, {x: 300, y: 300});
    for (let i = 0; i < n; i++) {
        for (let r = 0; r < reports; r++)
            move(dx / reports, dy / reports);
        pass(8);
    }
}

// What the extension still holds: everything must be 0 (or false) once it is off.
export function held() {
    const handlers = shell.emitters.filter(e => e.name !== 'item').reduce((n, e) => n + e.handlers.size, 0);
    return {cursorHidden: !shell.tracker.get_pointer_visible(), unfocus: shell.unfocus, unredirect: shell.unredirect, handlers, sources: shell.sources.size,
        actors: [...shell.actors].filter(a => a.name === 'actor' || a.name === 'button').length, accels: shell.accels.size, allowed: shell.allowed.size,
        files: shell.files, watching: !!shell.picking, playing: !!shell.timeline?.playing};
}
