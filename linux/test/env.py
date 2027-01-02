# A throwaway Hyprland for tests, invisible: sway runs headless (no screen, no input devices) and Hyprland runs nested
# inside it, so nothing appears on the real screen and the real session is never touched. Used by the test scripts:
#
#   with Env(scale=2) as e:
#       e.hypr("monitors")             # hyprctl against the test Hyprland
#       e.shot("a.ppm", cursor=True)   # grim of its monitor
#
#   with Env(desktop="sway", outputs=2) as e:   # the headless sway itself, without Hyprland
#       e.sway("output HEADLESS-1 scale 1.5")   # swaymsg against it
#
#   with Env(desktop="kde", scale=1.25) as e:   # KWin, or "cosmic" (inside a headless sway), from the Arch root in CMB_TEST_ROOT; it runs
#                                               # cut off from the real session: own /tmp, runtime folder, D-Bus, no network, no Xwayland
import fcntl, json, os, re, resource, shutil, socket, subprocess, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUNTIME = os.environ["XDG_RUNTIME_DIR"]
# Nothing a test starts can reach the real session, even without an env= of its own. Two point to nowhere instead of being unset, because
# without them the libraries try the usual names, and that is the real session again.
for _k in ("DISPLAY", "WAYLAND_SOCKET", "HYPRLAND_INSTANCE_SIGNATURE", "SWAYSOCK", "XAUTHORITY"):
    os.environ.pop(_k, None)
os.environ.update(WAYLAND_DISPLAY="/nonexistent/wayland", DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent")
# No crash of a test ends up in the system's core dumps: 1 is the kernel's sign not to start the program that keeps them (0 isn't).
resource.setrlimit(resource.RLIMIT_CORE, (1, 1))
BOX = os.environ.get("CMB_TEST_ROOT") or os.path.expanduser("~/.cache/cmb-test/root")


def _new_entry(folder, before, timeout=10, match=None):
    end = time.time() + timeout
    while time.time() < end:
        now = {n for n in set(os.listdir(folder)) - before if not match or re.fullmatch(match, n)}
        if now:
            return now.pop()
        time.sleep(0.05)
    raise RuntimeError("nothing new in " + folder)


def _dead(path):   # a socket left by something killed: its name is used again, so it doesn't count as taken
    s = socket.socket(socket.AF_UNIX)
    try:
        s.connect(path)
        return False
    except ConnectionRefusedError:
        return True
    except OSError:
        return False
    finally:
        s.close()


def bus_config(folder, address):   # for a private D-Bus that starts no services: those of the host would show up on the real screen
    path = os.path.join(folder, "bus.conf")
    with open(path, "w") as f:
        f.write(f'<busconfig><type>session</type><listen>{address}</listen><auth>EXTERNAL</auth><policy context="default"><allow send_destination="*" '
                'eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>')
    return path


def _parent(pid):
    try:
        return int(open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()[1])
    except (OSError, ValueError, IndexError):
        return -1


def red(e, name="a.ppm"):   # how many pixels the trail colours, and their box; the background is grey
    data = open(e.shot(os.path.join(e.dir, name)), "rb").read()
    head = data.split(b"\n", 3)
    w, h = map(int, head[1].split())
    px = head[3]
    n, x0, y0, x1, y1 = 0, w, h, 0, 0
    r, g = px[0::3], px[1::3]
    for y in range(0, h, 2):
        a, b = r[y * w:(y + 1) * w], g[y * w:(y + 1) * w]
        if a == b:
            continue
        for x in range(0, w, 2):
            if a[x] > b[x] + 8:
                n += 1; x0 = min(x0, x); x1 = max(x1, x); y0 = min(y0, y); y1 = max(y1, y)
    return n, (x0, y0, x1, y1)


def ticks(pid):
    f = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
    s = open(f"/proc/{pid}/status").read()
    return int(f[11]) + int(f[12]), int(s.split("\nvoluntary_ctxt_switches:")[1].split()[0])


class Env:
    def __init__(self, scale=2, width=2880, height=1800, lua_extra="", settings=None, hw_cursor=False, desktop="hyprland", outputs=1):
        self.desktop, self.outputs = desktop, outputs
        self.scale, self.width, self.height, self.lua_extra, self.hw_cursor = scale, width, height, lua_extra, hw_cursor
        self.settings = settings or {}
        self.procs = []

    # ---- start / stop ----
    def __enter__(self):
        try:
            with open(os.path.join(RUNTIME, "cmbtest.lock"), "w") as lock:   # one at a time: a start is told apart by what is new
                fcntl.flock(lock, fcntl.LOCK_EX)
                return self._start()
        except BaseException:
            self.__exit__()
            raise

    def _start(self):
        self.dir = tempfile.mkdtemp(prefix="cmbtest-", dir=os.environ.get("CMB_TEST_TMP"))
        self.config = os.path.join(self.dir, "config")
        os.makedirs(os.path.join(self.config, "CursorMotionBlur"))
        self.write_settings(self.settings)
        if self.desktop == "kde":
            return self._start_kde()
        clean = {k: v for k, v in os.environ.items() if k != "WAYLAND_DISPLAY"}
        # sway, headless
        with open(os.path.join(self.dir, "sway.conf"), "w") as f:
            own = self.scale if self.desktop == "sway" else 1
            f.write("".join(f"output HEADLESS-{i + 1} mode --custom {self.width}x{self.height}@60Hz position {int(self.width / own) * i} 0 scale {own}\n" for i in range(self.outputs)) +
                    "default_border none\ndefault_floating_border none\nfocus_follows_mouse no\nxwayland disable\nswaybg_command -\n")
        # the installed sway may carry a capability, which keeps it from being stopped from here: run a plain copy
        sway = shutil.copyfile(shutil.which("sway"), os.path.join(self.dir, "sway"))
        os.chmod(sway, 0o755)
        before = {n for n in os.listdir(RUNTIME) if not (re.fullmatch(r"wayland-\d+", n) and _dead(os.path.join(RUNTIME, n)))}
        env = dict(clean, WLR_BACKENDS="headless", WLR_LIBINPUT_NO_DEVICES="1", WLR_RENDERER="gles2", WLR_HEADLESS_OUTPUTS=str(self.outputs))
        self.procs.append(subprocess.Popen([sway] + (["-d"] if os.environ.get("CMB_SWAY_DEBUG") else []) + ["-c", os.path.join(self.dir, "sway.conf")], env=env,
                                           stdout=open(os.path.join(self.dir, "sway.log"), "w"), stderr=subprocess.STDOUT))
        end = time.time() + 10
        self.sway_display = None
        while not self.sway_display and time.time() < end:
            time.sleep(0.05)
            for n in set(os.listdir(RUNTIME)) - before:
                if re.fullmatch(r"wayland-\d+", n) and not _dead(os.path.join(RUNTIME, n)):
                    self.sway_display = n
        if not self.sway_display:
            raise RuntimeError("the headless sway made no socket; see " + self.dir)
        # wait until sway answers on its IPC with its output up
        ipc = os.path.join(RUNTIME, f"sway-ipc.{os.getuid()}.{self.procs[0].pid}.sock")
        for _ in range(100):
            r = subprocess.run(["swaymsg", "-s", ipc, "-r", "-t", "get_outputs"], capture_output=True, text=True)
            if r.returncode == 0 and any(o.get("active") for o in json.loads(r.stdout or "[]")) \
                    and os.path.exists(os.path.join(RUNTIME, self.sway_display)):
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("the headless sway didn't start; see " + self.dir)
        if self.desktop == "sway":
            self.display, self.pid, self.ipc, self.sig = self.sway_display, self.procs[0].pid, ipc, "-"
            return self
        if self.desktop == "cosmic":
            return self._start_cosmic(ipc)
        # Hyprland nested in it
        with open(os.path.join(self.dir, "hyprland.lua"), "w") as f:
            f.write(f'hl.monitor({{ output = "WAYLAND-1", mode = "{self.width}x{self.height}@60", position = "0x0", scale = "{self.scale}" }})\n'
                    'hl.config({ cursor = { no_hardware_cursors = %s, inactive_timeout = 0 },\n' % ("false" if self.hw_cursor else "true") +
                    '  misc = { disable_hyprland_logo = true, disable_splash_rendering = true, background_color = 0xff808080 },\n'
                    '  xwayland = { enabled = false }, animations = { enabled = false }, debug = { enable_stdout_logs = true } })\n' + self.lua_extra)
        hyprdir = os.path.join(RUNTIME, "hypr")
        before = set(os.listdir(hyprdir))
        env = dict(clean, WAYLAND_DISPLAY=self.sway_display, XDG_CONFIG_HOME=self.config, HYPRLAND_NO_SD_VARS="1",
                   XDG_CACHE_HOME=os.path.join(self.dir, "cache"),   # crash reports of the test instance stay here
                   LD_PRELOAD=os.path.join(HERE, "xdgv5.so"))   # see xdgv5.c
        self.hyprland = subprocess.Popen(os.environ.get("CMB_WRAP", "").split() + ["Hyprland", "--config", os.path.join(self.dir, "hyprland.lua")], env=env,
                                         stdout=open(os.path.join(self.dir, "hyprland.log"), "w"), stderr=subprocess.STDOUT)
        self.procs.append(self.hyprland)
        self.sig = _new_entry(hyprdir, before)
        # hyprland.lock (pid, Wayland socket) is written just before Hyprland enters its event loop; its pid also proves
        # this is the instance started here, so the real session is never driven by mistake
        end = time.time() + 30
        self.display = None
        while time.time() < end and not self.display and self.hyprland.poll() is None:
            try:
                lock = open(os.path.join(hyprdir, self.sig, "hyprland.lock")).read().split()
                if len(lock) == 2 and (int(lock[0]) == self.hyprland.pid or (os.environ.get("CMB_WRAP") and _parent(int(lock[0])) == self.hyprland.pid)):
                    self.display, self.pid = lock[1], int(lock[0])
            except (FileNotFoundError, ValueError):
                pass
            time.sleep(0.1)
        if not self.display:
            raise RuntimeError("the test Hyprland didn't start; see " + self.dir)
        for _ in range(100):   # the monitor appears once sway has shown the window
            if json.loads(self.hypr("-j", "monitors") or "[]"):
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("the test Hyprland has no monitor; see " + self.dir)
        time.sleep(0.5)
        self.hypr("dismissnotify")   # the "started without start-hyprland" banner would be in every shot
        time.sleep(0.2)
        return self

    # ---- KWin and cosmic-comp, in the box ----
    # Nothing in there can log anyone in: no PAM files, /run, camera or sound of the host.
    def _box(self, cmd, log, **env):
        os.makedirs(self.run, mode=0o700, exist_ok=True)
        args = ["bwrap", "--unshare-net", "--unshare-pid", "--unshare-ipc", "--unshare-uts", "--die-with-parent", "--new-session", "--clearenv",
                "--ro-bind", BOX + "/usr", "/usr", "--symlink", "usr/bin", "/bin", "--symlink", "usr/lib", "/lib", "--symlink", "usr/lib", "/lib64",
                "--proc", "/proc", "--dev", "/dev", "--dev-bind", "/dev/dri/renderD128", "/dev/dri/renderD128", "--ro-bind", "/sys", "/sys", "--tmpfs", "/tmp",
                "--ro-bind", "/etc/passwd", "/etc/passwd", "--ro-bind-try", "/etc/fonts", "/etc/fonts", "--bind", self.dir, self.dir, "--dir", "/home/t"]
        if self.desktop == "cosmic":
            args += ["--ro-bind", os.path.join(RUNTIME, self.sway_display), self.run + "/outside"]
        env = dict(env, XDG_RUNTIME_DIR=self.run, HOME="/home/t", PATH="/usr/bin", LANG="C.UTF-8", DBUS_SESSION_BUS_ADDRESS=self.bus)
        for k, v in env.items():
            args += ["--setenv", k, v]
        p = subprocess.Popen(args + cmd, stdout=open(os.path.join(self.dir, log), "a"), stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        self.procs.append(p)
        return p

    def _boxed_up(self, name):   # waits for the desktop in the box; its process as seen from out here
        for _ in range(200):
            if os.path.exists(self.display) and not _dead(self.display) and subprocess.run([os.path.join(HERE, "vpointer"), "--hello"], env=dict(self.env(), CMB_MOUSE_DISPLAY=self.display)).returncode == 0:
                break
            if self.box.poll() is not None:
                break
            time.sleep(0.05)
        kids = [self.box.pid]
        for k in kids:
            kids += [int(x) for x in subprocess.run(["pgrep", "-P", str(k)], capture_output=True, text=True).stdout.split()]
        found = [k for k in kids if os.path.exists(f"/proc/{k}/comm") and open(f"/proc/{k}/comm").read().strip() == name]
        if not found:
            raise RuntimeError(name + " didn't start; see " + self.dir)
        self.pid = found[0]
        return self

    def _bus(self):
        self.run, self.bus, self.sig = os.path.join(self.dir, "run"), "unix:path=" + os.path.join(self.dir, "run", "bus"), "-"
        self._box(["dbus-daemon", "--nofork", "--config-file=" + bus_config(self.dir, self.bus)], "bus.log")
        for _ in range(100):
            if os.path.exists(os.path.join(self.run, "bus")):
                return
            time.sleep(0.02)
        raise RuntimeError("no private D-Bus; see " + self.dir)

    def _start_kde(self):
        self._bus()
        return self._kwin()

    def restart(self):   # after it was killed
        os.unlink(self.display)
        return self._kwin() if self.desktop == "kde" else self._cosmic()

    def _kwin(self):
        self.display = os.path.join(self.run, "wayland-k")
        self.box = self._box(["kwin_wayland", "--virtual", "--width", str(int(self.width / self.scale)), "--height", str(int(self.height / self.scale)), "--scale", str(self.scale), "--output-count",
                              str(self.outputs), "--socket", "wayland-k"], "kwin.log", KWIN_SCREENSHOT_NO_PERMISSION_CHECKS="1", XDG_CURRENT_DESKTOP="KDE")
        return self._boxed_up("kwin_wayland")

    def _start_cosmic(self, ipc):
        self.ipc = ipc
        self._bus()
        return self._cosmic()

    def _cosmic(self):
        self.display = os.path.join(self.run, "wayland-1")
        self.box = self._box(["cosmic-comp"], "cosmic.log", COSMIC_BACKEND="winit", COSMIC_DISABLE_XWAYLAND="1", WAYLAND_DISPLAY="outside", RUST_LOG="info", XDG_CURRENT_DESKTOP="COSMIC")
        return self._boxed_up("cosmic-comp")

    def dbus(self, name, path, iface, method, *args):
        import dbus
        return getattr(dbus.bus.BusConnection(self.bus).get_object(name, path, introspect=False), method)(*args, dbus_interface=iface)

    def _kwin_shot(self, path):
        import dbus
        r, w = os.pipe()
        got = self.dbus("org.kde.KWin", "/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2", "CaptureWorkspace",
                        dbus.Dictionary({"native-resolution": True}, signature="sv"), dbus.types.UnixFd(w))
        os.close(w)
        w, h, stride = int(got["width"]), int(got["height"]), int(got["stride"])
        with os.fdopen(r, "rb") as f:
            raw = f.read()
        raw = b"".join(raw[y * stride:y * stride + w * 4] for y in range(h))
        rgb, n = bytearray(w * h * 3), 0 if int(got["format"]) in (16, 17, 18) else 2   # QImage: RGBA, or ARGB in little-endian words
        rgb[0::3], rgb[1::3], rgb[2::3] = raw[n::4], raw[1::4], raw[2 - n::4]
        with open(path, "wb") as f:
            f.write(b"P6\n%d %d\n255\n" % (w, h) + rgb)
        return path

    def __exit__(self, *a):
        h = getattr(self, "hyprland", None)
        crashed = h is not None and h.poll() is not None and not getattr(self, 'ended', False)   # ended: the test did it
        if crashed:
            print("the test Hyprland exited by itself (crash?); logs kept in", self.dir)
        for p in reversed(self.procs):
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
        sigdir = os.path.join(RUNTIME, "hypr", getattr(self, "sig", "-"))
        if (os.environ.get("CMB_KEEP") or crashed) and hasattr(self, "dir"):
            shutil.copy(os.path.join(sigdir, "hyprland.log"), os.path.join(self.dir, "hyprland-instance.log")) if os.path.exists(os.path.join(sigdir, "hyprland.log")) else None
        if self.desktop == "hyprland" and getattr(self, "display", None):   # known to be the one started here
            shutil.rmtree(sigdir, ignore_errors=True)
        if not os.environ.get("CMB_KEEP") and not crashed and hasattr(self, "dir"):
            shutil.rmtree(self.dir, ignore_errors=True)

    # ---- talking to it ----
    def env(self):
        e = dict(os.environ)
        if self.desktop in ("kde", "cosmic"):
            if self.desktop == "cosmic":
                e["CMB_MOUSE_DISPLAY"] = self.sway_display
            e.update(WAYLAND_DISPLAY=self.display, XDG_CONFIG_HOME=self.config, DBUS_SESSION_BUS_ADDRESS=self.bus)
            return e
        if self.desktop == "sway":
            e.update(WAYLAND_DISPLAY=self.display, SWAYSOCK=self.ipc, XDG_CONFIG_HOME=self.config)
            return e
        e.update(WAYLAND_DISPLAY=self.display, HYPRLAND_INSTANCE_SIGNATURE=self.sig, XDG_CONFIG_HOME=self.config)
        return e

    def hypr(self, *args):
        r = subprocess.run(["hyprctl", *args], env=self.env(), capture_output=True, text=True, timeout=10)
        return r.stdout.strip()

    def sway(self, cmd, kind="command"):
        r = subprocess.run(["swaymsg", "-s", self.ipc, "-r", "-t", kind, cmd], env=self.env(), capture_output=True, text=True, timeout=10)
        return json.loads(r.stdout or "null")

    def alive(self):
        return {"hyprland": self.procs[-1], "sway": self.procs[0]}.get(self.desktop, getattr(self, "box", None)).poll() is None

    def write_settings(self, values):
        s = dict(Enabled="True", TrailOpacity=50, DrawSpeedCm=29, TrailMs=25, HideWhenFast="True", HideSpeedCm=30,
                 PauseInFullscreen="True", HotkeyMods=3, HotkeyKey=66)
        s.update(values)
        path = os.path.join(self.config, "CursorMotionBlur", "settings.ini")
        with open(path + ".tmp", "w") as f:
            f.write("".join(f"{k}={v}\n" for k, v in s.items()))
        os.rename(path + ".tmp", path)

    def read_settings(self):
        path = os.path.join(self.config, "CursorMotionBlur", "settings.ini")
        return dict(l.strip().split("=", 1) for l in open(path) if "=" in l)

    def surfaces(self):   # how many the engine has; sway doesn't tell, so there: whether a blur is seen
        return self.hypr("-j", "layers").count('"cursormotionblur"') if self.desktop == "hyprland" else int(red(self)[0] > 0)

    def shot(self, path, cursor=False, region=None):
        if self.desktop == "kde":
            return self._kwin_shot(path)
        args = ["grim", "-t", "ppm"] + (["-c"] if cursor else []) + (["-g", region] if region else []) + [path]
        subprocess.run(args, env=self.env(), check=True, timeout=10)
        return path
