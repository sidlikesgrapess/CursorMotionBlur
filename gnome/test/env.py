# A throwaway GNOME Shell for tests, invisible: gnome-shell --headless with a virtual monitor, inside bubblewrap on a
# private Arch root (linux/test/make-root.sh makes it; it is only read), with its own home, session bus and settings. Nothing touches the real session or system.
# Used by the test scripts:
#
#   with Env() as e:
#       e.eval("1 + 1")                 # JavaScript inside the shell (Main, global, ... in scope), result as JSON
#       e.state()                       # what the extension is doing (cmb.state() below)
#       e.shot("a.png", cursor=True)    # a screenshot of the stage
import json, os, shutil, signal, subprocess, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
UUID = "cursormotionblur@sidlikesgrapess.github.io"
SRC = os.path.join(os.path.dirname(HERE), UUID)
ROOTFS = os.environ.get("CMB_GNOME_ROOT", os.path.expanduser("~/.cache/cmb-test/root"))
GPU = os.environ.get("CMB_GPU")   # a render node (/dev/dri/renderD128: it draws, it has no screen) to use in place of the software renderer
LINUX_TEST = os.path.join(REPO, "linux", "test")   # cursorclient, a Wayland app with cursors of its own

# An extension that lets the tests in: it opens org.gnome.Shell.Eval and has what they need in globalThis.cmb, the same for every
# GNOME version. The extension under test is x: its fields are read as they are.
HELPER = """import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const wait = ms => new Promise(r => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => { r(); return GLib.SOURCE_REMOVE; }));
const seat = () => (global.stage.context?.get_backend() ?? Clutter.get_default_backend()).get_default_seat();
const cmb = {
    wait,
    tracker: global.backend.get_cursor_tracker?.() ?? Meta.CursorTracker.get_for_display(global.display),
    get x() { return Main.extensionManager.lookup('@UUID@')?.stateObj; },
    move(px, py) { (cmb.mouse ??= seat().create_virtual_device(Clutter.InputDeviceType.POINTER_DEVICE)).notify_absolute_motion(GLib.get_monotonic_time(), px, py); },
    at() { const [c] = cmb.tracker.get_pointer(); return [c.x, c.y]; },
    async moveTo(px, py) {
        for (let k = 0; k < 1000; k++) {
            if (k % 100 === 0)   // again now and then: a new device's first absolute move lands at x 0
                cmb.move(px, py);
            await wait(1);
            const [cx, cy] = cmb.at();
            if (cx === px && cy === py)
                return true;
        }
        throw new Error(`the pointer didn't get to ${px}, ${py}`);
    },
    state() {
        const {x} = cmb, p = x._picture, e = x._engine;
        return {settings: x.settings, shown: x._shown, playing: x._timeline.is_playing(), hidden: x._undoHide.length > 0, paused: !x._undoListen.length,
            copies: x._content.trail?.copies.length ?? 0, cursor: p && [p.w, p.h, p.hx, p.hy], pxPerCm: e.pxPerCm, w: e.w, h: e.h, size: p?.size, looks: e.hist.length};
    },
    // Takes the frames into the test's hands: the clock is what step() says, and it looks only then.
    drive() {
        const {x} = cmb;
        x._frame = () => {};
        x._now = () => cmb.clock;
    },
    // a new path
    fresh() {
        const {x} = cmb, {pxPerCm, w, h} = x._engine;
        x._stop();
        x._engine = Object.assign(new x._engine.constructor(), {pxPerCm, w, h});
    },
    async step(t, px, py) {
        const {x} = cmb;
        if (px !== undefined)
            await cmb.moveTo(px, py);
        cmb.clock = t;
        x._moved = true;
        Object.getPrototypeOf(x)._frame.call(x);
        return true;
    },
    // draws one copy at full strength in place of the real cursor: it must be the same picture
    async stamp(px, py) {
        const {x} = cmb;
        let at;
        await cmb.step(cmb.clock ?? 0, px, py);
        const {pxPerCm, w, h} = x._engine, was = x._engine;
        x._engine = {pxPerCm, w, h, hist: [], hideWanted: true, awake: () => true, shift() {}, reset() {}, sample: (s, X, Y) => { at = [X, Y]; },
            render: (s, p) => ({copies: [{x: 0, y: 0, a: 1}], x: at[0], y: at[1], w: p.w, h: p.h})};
        await cmb.step(cmb.clock);
        return (cmb.unstamp = () => { x._engine = was; x._stop(); return true; }) && true;
    },
    color: (red, green, blue) => new (Clutter.Color ?? Cogl.Color)({red, green, blue, alpha: 255}),
    // the shell's own cursor over actor: 'DEFAULT', 'TEXT' or 'POINTER'
    shape(actor, name) {
        const C = Meta.Cursor;
        if (actor.set_cursor_type)   // since 50
            actor.set_cursor_type(Clutter.CursorType[name]);
        else
            global.display.set_cursor(C[name] ?? C[{TEXT: 'IBEAM', POINTER: 'POINTING_HAND'}[name]]);
    },
    // circles at px/s for secs (~125 reports a second): [reports with the trail up, with the cursor hidden, all]
    async circle(secs, pxs, cx, cy) {
        const t0 = GLib.get_monotonic_time();
        let drawn = 0, hidden = 0, n = 0;
        for (let t = 0; t < secs; t = (GLib.get_monotonic_time() - t0) / 1e6, n++) {
            cmb.move(cx + 250 * Math.cos(pxs / 250 * t), cy + 250 * Math.sin(pxs / 250 * t));
            await wait(8);
            drawn += !!cmb.x?._shown;
            hidden += !cmb.tracker.get_pointer_visible();
        }
        return [drawn, hidden, n];
    },
    async click(px, py) {
        await cmb.moveTo(px, py);
        for (const s of [Clutter.ButtonState.PRESSED, Clutter.ButtonState.RELEASED]) {
            cmb.mouse.notify_button(GLib.get_monotonic_time(), Clutter.BUTTON_PRIMARY, s);
            await wait(50);
        }
        await wait(200);
        return true;
    },
    // drags from px, py to the right, a unit every 16 ms, and calls half() in the middle
    async drag(px, py, units, half) {
        await cmb.moveTo(px, py);
        cmb.mouse.notify_button(GLib.get_monotonic_time(), Clutter.BUTTON_PRIMARY, Clutter.ButtonState.PRESSED);
        for (let i = 1; i <= units; i++) {
            await wait(16);
            cmb.move(px + i, py);
            if (i === units >> 1)
                half();
        }
        cmb.mouse.notify_button(GLib.get_monotonic_time(), Clutter.BUTTON_PRIMARY, Clutter.ButtonState.RELEASED);
        await wait(400);
        return true;
    },
    // presses the keys in turn, holds them for ms and lets go
    async keys(names, ms = 0) {
        cmb.keyboard ??= seat().create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
        const vals = names.map(k => Clutter[`KEY_${k}`]);
        for (const [list, state] of [[vals, Clutter.KeyState.PRESSED], [[...vals].reverse(), Clutter.KeyState.RELEASED]]) {
            for (const k of list) {
                cmb.keyboard.notify_keyval(GLib.get_monotonic_time(), k, state);
                await wait(10);
            }
            await wait(state === Clutter.KeyState.PRESSED ? ms : 0);
        }
        await wait(200);
        return true;
    },
};

export default class TestHelper extends Extension {
    enable() {
        global.context.unsafe_mode = true;
        globalThis.cmb = cmb;
    }

    disable() {}
}
""".replace("@UUID@", UUID)


class ShellError(RuntimeError):
    pass


class Env:
    def __init__(self, width=1920, height=1080, scale=1, settings=None, enable=True, second=None, theme="Adwaita", cursor=24):
        """second: (width, height, scale) of a second monitor, to the right of the first."""
        self.width, self.height, self.scale, self.second = width, height, scale, second
        self.settings, self.enable = settings or {}, enable
        self.theme, self.cursor = theme, cursor
        self.proc = None

    def __enter__(self):
        for again in range(3):
            try:
                return self._start()
            except BaseException as err:
                self.__exit__()
                # about 1 in 20 shells is killed while it starts when several start at once, with and without the extension
                if again == 2 or not isinstance(err, ShellError) or not self.proc or self.proc.returncode != 137:
                    raise
                print("gnome-shell was killed while starting: once more")

    def _start(self):
        if not os.path.exists(os.path.join(ROOTFS, "usr/bin/gnome-shell")):
            raise SystemExit(f"no test root at {ROOTFS}: run linux/test/make-root.sh first")
        self.dir = tempfile.mkdtemp(prefix="cmbgnome-", dir=os.environ.get("CMB_TEST_TMP"))
        self.home, self.run, self.out = (os.path.join(self.dir, d) for d in ("home", "run", "out"))
        for d in (self.home, self.out):
            os.makedirs(d)
        os.makedirs(self.run, mode=0o700)
        ext = os.path.join(self.home, ".local/share/gnome-shell/extensions")
        shutil.copytree(SRC, os.path.join(ext, UUID))
        os.makedirs(os.path.join(ext, "cmbtest@test"))
        with open(os.path.join(ext, "cmbtest@test/metadata.json"), "w") as f:
            json.dump({"uuid": "cmbtest@test", "name": "cmbtest", "description": "test helper", "shell-version": ["46", "47", "48", "49", "50", "51"]}, f)
        with open(os.path.join(ext, "cmbtest@test/extension.js"), "w") as f:
            f.write(HELPER)
        self.write_settings(self.settings)
        enabled = ["cmbtest@test"] + ([UUID] if self.enable else [])
        os.makedirs(os.path.join(self.home, ".config/glib-2.0/settings"))
        with open(os.path.join(self.home, ".config/glib-2.0/settings/keyfile"), "w") as f:
            f.write("[org/gnome/shell]\n"
                    f"enabled-extensions={enabled!r}\n"
                    "disable-user-extensions=false\n"
                    "welcome-dialog-last-shown-version='999'\n"
                    "[org/gnome/desktop/interface]\nenable-animations=false\nenable-hot-corners=false\n"
                    f"cursor-size={self.cursor}\ncursor-theme='{self.theme}'\n"
                    "[org/gnome/desktop/background]\npicture-uri=''\npicture-uri-dark=''\nprimary-color='#808080'\n"
                    "[org/gnome/mutter]\nexperimental-features=['scale-monitor-framebuffer']\n")
        if self.scale != 1 or self.second:
            self._monitors_xml()
        with open(os.path.join(self.dir, "passwd"), "w") as f:
            f.write(f"root:x:0:0::/root:/bin/sh\ntest:x:{os.getuid()}:{os.getgid()}::/home/test:/bin/sh\n")
        uid = os.getuid()
        # a session bus, and a stand-in for the system bus (the shell won't start without one; nothing answers on it)
        script = (f"dbus-daemon --session --address=unix:path=/run/user/{uid}/bus --nofork --nopidfile & "
                  "dbus-daemon --session --address=unix:path=/run/dbus/system_bus_socket --nofork --nopidfile & "
                  f"while [ ! -S /run/user/{uid}/bus ] || [ ! -S /run/dbus/system_bus_socket ]; do sleep 0.02; done; "
                  f"exec gnome-shell --headless --wayland --no-x11 --virtual-monitor {self.width}x{self.height}"
                  + (f" --virtual-monitor {self.second[0]}x{self.second[1]}" if self.second else ""))
        # /dev is a new, empty one: never bind the host's cameras, sound devices, PAM or /run in here
        cmd = ["bwrap", "--overlay-src", ROOTFS, "--tmp-overlay", "/", "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp", "--tmpfs", "/run/dbus",
               "--bind", self.home, "/home/test", "--bind", self.run, f"/run/user/{uid}", "--bind", self.out, "/out",
               "--ro-bind", os.path.join(self.dir, "passwd"), "/etc/passwd", "--ro-bind", LINUX_TEST, "/tests",
               *(["--dev-bind", GPU, GPU, "--ro-bind", "/sys", "/sys"] if GPU else ["--setenv", "LIBGL_ALWAYS_SOFTWARE", "1"]),
               "--unshare-pid", "--unshare-net", "--unshare-ipc", "--die-with-parent", "--new-session",
               "--clearenv", "--setenv", "HOME", "/home/test", "--setenv", "USER", "test", "--setenv", "PATH", "/usr/bin",
               "--setenv", "XDG_RUNTIME_DIR", f"/run/user/{uid}", "--setenv", "DBUS_SESSION_BUS_ADDRESS", f"unix:path=/run/user/{uid}/bus",
               "--setenv", "GSETTINGS_BACKEND", "keyfile", "--setenv", "LANG", "C.UTF-8",
               "--setenv", "XDG_SESSION_TYPE", "wayland", "--setenv", "XDG_CURRENT_DESKTOP", "GNOME",
               "--setenv", "SHELL_DEBUG", os.environ.get("CMB_SHELL_DEBUG", ""),
               "sh", "-c", script]
        self.log = os.path.join(self.dir, "shell.log")
        self.proc = subprocess.Popen(cmd, stdout=open(self.log, "w"), stderr=subprocess.STDOUT, start_new_session=True)
        self.bus = f"unix:path={os.path.join(self.run, 'bus')}"
        end = time.time() + 60
        while True:
            if self.proc.poll() is not None:
                raise ShellError(f"gnome-shell exited ({self.proc.returncode}):\n" + self.tail())
            try:
                if self.eval("1") == 1:
                    break
            except ShellError:
                pass
            if time.time() > end:
                raise ShellError("gnome-shell didn't come up:\n" + self.tail())
            time.sleep(0.3)
        # no overview (it opens once the startup animation is over), nothing in the way
        end = time.time() + 20
        while self.eval("Main.layoutManager._startingUp || Main.overview.animationInProgress") and time.time() < end:
            time.sleep(0.1)
        for _ in range(50):
            self.eval("Main.overview.hide(); Main.messageTray.getSources().forEach(s => s.destroy()); true")
            time.sleep(0.1)
            if not self.eval("Main.overview.visible"):
                break
        self.move_to(int(self.width / self.scale) // 2, int(self.height / self.scale) // 2)
        return self

    def move_to(self, x, y):
        """Puts the pointer at x, y (logical) and waits until the shell has it there."""
        self.eval(f"cmb.moveTo({x}, {y})")

    def _monitors_xml(self):
        os.makedirs(os.path.join(self.home, ".config"), exist_ok=True)
        def logical(i, x, w, h, scale, primary):
            return (f"<logicalmonitor><x>{x}</x><y>0</y><scale>{scale}</scale>{'<primary>yes</primary>' if primary else ''}"
                    f"<monitor><monitorspec><connector>Meta-{i}</connector><vendor>MetaVendor</vendor><product>MetaVirtualMonitor</product>"
                    f"<serial>0x{i:02x}</serial></monitorspec><mode><width>{w}</width><height>{h}</height><rate>60.000</rate></mode></monitor>"
                    "</logicalmonitor>\n")
        xml = logical(0, 0, self.width, self.height, self.scale, True)
        if self.second:
            xml += logical(1, int(self.width / self.scale), *self.second, False)
        mode = "" if os.path.isdir(os.path.join(ROOTFS, "usr/lib/mutter-14")) else "<layoutmode>logical</layoutmode>"   # GNOME 46 doesn't know it
        with open(os.path.join(self.home, ".config/monitors.xml"), "w") as f:
            f.write(f'<monitors version="2"><configuration>{mode}\n{xml}</configuration></monitors>')

    def __exit__(self, *a):
        if getattr(self, "_cc", None):
            try:
                self._cc.close()
            except OSError:
                pass
        if self.proc and self.proc.poll() is None:
            try:
                os.killpg(self.proc.pid, signal.SIGTERM)
                self.proc.wait(5)
            except (ProcessLookupError, subprocess.TimeoutExpired):
                try:
                    os.killpg(self.proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                self.proc.wait()
        if getattr(self, "dir", None) and not os.environ.get("CMB_KEEP") and not (a and a[0]):
            shutil.rmtree(self.dir, ignore_errors=True)
        elif getattr(self, "dir", None):
            print("test files kept in", self.dir)

    # ---- talking to it ----
    def shell_pid(self):
        """gnome-shell's pid as the host sees it (a descendant of our bwrap)."""
        kids = {}
        for d in os.listdir("/proc"):
            if d.isdigit():
                try:
                    st = open(f"/proc/{d}/stat").read()
                    kids.setdefault(int(st.rsplit(")", 1)[1].split()[1]), []).append((int(d), st[st.index("(") + 1:st.rindex(")")]))
                except OSError:
                    pass
        todo = [self.proc.pid]
        while todo:
            for pid, comm in kids.get(todo.pop(), []):
                if comm == "gnome-shell":
                    return pid
                todo.append(pid)
        return None

    def alive(self):
        return self.proc.poll() is None

    def tail(self, n=40):
        try:
            return "".join(open(self.log).readlines()[-n:])
        except OSError:
            return ""

    def eval(self, js, timeout=20):
        r = subprocess.run(["busctl", f"--address={self.bus}", "--json=short", f"--timeout={timeout}", "call", "org.gnome.Shell",
                            "/org/gnome/Shell", "org.gnome.Shell", "Eval", "s", js], capture_output=True, text=True)
        if r.returncode:
            raise ShellError(r.stderr.strip())
        ok, val = json.loads(r.stdout)["data"]
        if not ok:
            raise ShellError(f"{val or 'Eval refused'} in: {js[:300]}")
        return json.loads(val) if val else None

    def ext(self, expr):
        """An expression on the extension object `x`."""
        return self.eval(f"(x => {expr})(cmb.x)")

    def state(self):
        return self.eval("cmb.state()")

    def pointer_shown(self):
        return self.eval("cmb.tracker.get_pointer_visible()")

    def enters(self):
        """How often the app of client() was told that the pointer came to it."""
        return open(os.path.join(self.out, "cc.out")).read().count("enter ")

    def ext_state(self):
        # ExtensionState: 1 ACTIVE, 2 INACTIVE, 3 ERROR
        return self.eval(f"(e => e ? [e.state, e.error ? String(e.error) : ''] : null)(Main.extensionManager.lookup('{UUID}'))")

    def shot(self, path, cursor=False):
        name = os.path.basename(path)
        self.eval(f"""(async () => {{
            const {{default: Shell}} = await import('gi://Shell');
            const {{default: Gio}} = await import('gi://Gio');
            const f = Gio.File.new_for_path('/out/{name}');
            const s = f.replace(null, false, Gio.FileCreateFlags.NONE, null);
            await new Shell.Screenshot().screenshot({str(cursor).lower()}, s);
            s.close(null);
            return true;
        }})()""")
        shutil.move(os.path.join(self.out, name), path)
        return path

    # ---- a window: linux/test/cursorclient, run by the shell, told what to do through a pipe ----
    def client(self):
        fifo, log = os.path.join(self.out, "cc.in"), os.path.join(self.out, "cc.out")
        os.mkfifo(fifo)
        open(log, "w").close()
        self.eval("""(() => { const {Gio} = imports.gi;
            globalThis.cmbClient = Gio.Subprocess.new(['sh', '-c', 'CC_DEBUG=1 exec /tests/cursorclient < /out/cc.in > /out/cc.out 2>&1'], Gio.SubprocessFlags.NONE);
            return true; })()""")
        self._cc = open(fifo, "w", buffering=1)
        self._cc_seen = 0
        self._cc_wait("ready")

    def _cc_wait(self, word, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            lines = open(os.path.join(self.out, "cc.out")).read().splitlines()
            for line in lines[self._cc_seen:]:
                self._cc_seen += 1
                if line.strip() == word:
                    return
            time.sleep(0.02)
        raise ShellError(f"cursorclient didn't say {word}: " + open(os.path.join(self.out, "cc.out")).read()[-500:])

    def cc(self, cmd):
        self._cc.write(cmd + "\n")
        self._cc_wait("ok")

    def write_settings(self, s):
        d = os.path.join(self.home, ".config/CursorMotionBlur")
        os.makedirs(d, exist_ok=True)
        base = {"Enabled": "True", "TrailOpacity": 50, "DrawSpeedCm": 29, "TrailMs": 25, "HideWhenFast": "True", "HideSpeedCm": 30,
                "PauseInFullscreen": "True", "HotkeyMods": 3, "HotkeyKey": 66}
        base.update(s)
        tmp = os.path.join(d, "settings.ini.tmp")
        with open(tmp, "w") as f:
            f.write("".join(f"{k}={v}\n" for k, v in base.items()))
        os.rename(tmp, os.path.join(d, "settings.ini"))

    def read_settings(self):
        out = {}
        for line in open(os.path.join(self.home, ".config/CursorMotionBlur/settings.ini")):
            k, _, v = line.strip().partition("=")
            out[k] = v
        return out
