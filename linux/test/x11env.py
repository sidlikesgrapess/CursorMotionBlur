# A throwaway X server for x11.py, invisible: Xwayland with a root window, in a sway without a screen. See env.py.
#
# Importing this runs the script again in a sandbox (bwrap) in which the sockets of the real session don't exist: a private
# /tmp/.X11-unix and runtime folder, and no abstract sockets. An X server started carelessly can take over the real one's socket.
# Of the devices only the graphics chip's render node is there: no camera, no sound, no input. Never start anything here that asks the
# host's PAM (lockers, screensavers, su): it may switch on the camera for face unlock. A lock screen is played by "x11tool win ... lock".
import glob, json, os, re, shutil, socket, struct, subprocess, sys, tempfile, time

SOCKETS = "/tmp/.X11-unix"


def _sockets():   # names and inodes
    return {p: os.lstat(p).st_ino for p in [SOCKETS] + glob.glob(SOCKETS + "/*") + glob.glob(SOCKETS + "/.*") + glob.glob("/tmp/.X*-lock")}


def _desktops():   # "x11.py desktops": the same, with a private Arch as the root folder, which has the desktops
    root = os.environ.get("CMB_TEST_ROOT") or os.path.expanduser("~/.cache/cmb-test/root")
    if not os.path.exists(root + "/usr/bin/Xvfb"):
        print(f"skipped: no private root with the desktops at {root} (CMB_TEST_ROOT)")
        sys.exit(0)
    r, w = os.pipe()
    os.write(w, f"t:x:{os.getuid()}:{os.getgid()}::/home/t:/bin/sh\n".encode())
    os.close(w)
    linux = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    engine = os.environ.get("CMB_ENGINE")
    env = dict(CMB_SANDBOX="1", PATH="/usr/bin", HOME="/home/t", XDG_RUNTIME_DIR="/run/user/t", LANG="C.UTF-8", LIBGL_ALWAYS_SOFTWARE="1",
               XDG_SESSION_TYPE="x11", **({"CMB_ENGINE": "/tmp/engine"} if engine else {}))
    return subprocess.run(["bwrap", "--ro-bind", root, "/", "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", "--perms", "1777", "--tmpfs", SOCKETS,
                           "--tmpfs", "/run", "--dir", "/run/dbus", "--dir", "/run/user", "--perms", "0700", "--dir", "/run/user/t", "--tmpfs", "/home", "--dir", "/home/t",
                           "--ro-bind", linux, "/tmp/linux", "--ro-bind-data", str(r), "/etc/passwd"] +
                          [x for n in ("cinnamon-screensaver", "cinnamon-unlock-desktop") if os.path.exists(f"{root}/usr/bin/{n}")
                           for x in ("--ro-bind", "/dev/null", "/usr/bin/" + n)] + (["--ro-bind", engine, "/tmp/engine"] if engine else []) +
                          ["--unshare-all", "--die-with-parent", "--clearenv"] + [x for k, v in env.items() for x in ("--setenv", k, v)] +
                          ["python3", "/tmp/linux/test/x11.py"] + sys.argv[1:], pass_fds=[r]).returncode


if not os.environ.get("CMB_SANDBOX"):
    before = _sockets()
    linux = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    mine = [linux] + [os.path.abspath(os.environ[k]) for k in ("CMB_ENGINE",) if os.environ.get(k)]   # what is needed of the real /tmp
    code = _desktops() if sys.argv[1:2] == ["desktops"] else subprocess.run(["bwrap", "--dev-bind", "/", "/", "--dev", "/dev"] +
                          [x for n in glob.glob("/dev/dri/renderD*") for x in ("--dev-bind", n, n)] +
                          ["--perms", "1777", "--tmpfs", "/tmp"] + [x for m in mine for x in ("--ro-bind", m, m)] +
                          ["--perms", "1777", "--tmpfs", SOCKETS, "--perms", "0700", "--tmpfs", os.environ["XDG_RUNTIME_DIR"], "--chdir", linux,
                           "--unshare-net", "--unshare-ipc", "--unsetenv", "CMB_TEST_TMP", "--die-with-parent", "--unsetenv", "DISPLAY", "--unsetenv", "WAYLAND_DISPLAY",
                           "--unsetenv", "DBUS_SESSION_BUS_ADDRESS", "--setenv", "CMB_SANDBOX", "1", sys.executable, os.path.abspath(sys.argv[0])] + sys.argv[1:]).returncode
    if _sockets() != before:
        print("FAIL the X sockets of the real session changed:", before, _sockets())
        code = 1
    sys.exit(code)
if os.listdir(SOCKETS) or os.listdir(os.environ["XDG_RUNTIME_DIR"]):
    sys.exit("not in the sandbox: refusing to start an X server here")
if glob.glob("/dev/video*") + glob.glob("/dev/media*") + glob.glob("/dev/snd") + glob.glob("/dev/input"):
    sys.exit("the camera, sound or input devices can be reached from here: refusing to run")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from env import Env, HERE, ROOT, RUNTIME, _dead

TOOL = os.path.join(HERE, "x11tool")


class X11(Env):
    def __init__(self, width=1920, height=1080, settings=None):
        super().__init__(scale=1, width=width, height=height, settings=settings)
        self.tools = []

    def _start(self):
        self.dir = tempfile.mkdtemp(prefix="cmbtest-", dir=os.environ.get("CMB_TEST_TMP"))
        self.config = os.path.join(self.dir, "config")
        os.makedirs(os.path.join(self.config, "CursorMotionBlur"))
        self.write_settings(self.settings)
        self.clean = {k: v for k, v in os.environ.items() if k not in
                      ("WAYLAND_DISPLAY", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "SWAYSOCK", "XCURSOR_SIZE", "XCURSOR_THEME", "XAUTHORITY")}
        self.clean["XDG_CONFIG_HOME"] = self.config
        with open(os.path.join(self.dir, "sway.conf"), "w") as f:
            f.write(f"output HEADLESS-1 mode --custom {self.width}x{self.height}@60Hz position 0 0 scale 1\n"
                    "default_border none\nfocus_follows_mouse no\nxwayland disable\nswaybg_command -\n")
        sway = shutil.copyfile(shutil.which("sway"), os.path.join(self.dir, "sway"))
        os.chmod(sway, 0o755)
        before = {n for n in os.listdir(RUNTIME) if not (re.fullmatch(r"wayland-\d+", n) and _dead(os.path.join(RUNTIME, n)))}
        log = open(os.path.join(self.dir, "sway.log"), "w")
        self.procs.append(subprocess.Popen([sway, "-c", os.path.join(self.dir, "sway.conf")], stdout=log, stderr=log,
                                           env=dict(self.clean, WLR_BACKENDS="headless", WLR_LIBINPUT_NO_DEVICES="1", WLR_HEADLESS_OUTPUTS="1")))
        ipc = os.path.join(RUNTIME, f"sway-ipc.{os.getuid()}.{self.procs[0].pid}.sock")
        for _ in range(100):
            time.sleep(0.1)
            r = subprocess.run(["swaymsg", "-s", ipc, "-r", "-t", "get_outputs"], capture_output=True, text=True)
            new = [n for n in set(os.listdir(RUNTIME)) - before if re.fullmatch(r"wayland-\d+", n) and not _dead(os.path.join(RUNTIME, n))]
            if r.returncode == 0 and new and any(o.get("active") for o in json.loads(r.stdout or "[]")):
                break
        else:
            raise RuntimeError("the headless sway didn't start; see " + self.dir)
        self.display = new[0]
        subprocess.Popen([os.path.join(HERE, "vpointer"), "--to", "5", "5"], env=self.env()).wait()   # sway needs a pointer before Xwayland asks
        # A number far from the real session's, and with the lock file. Never -displayfd: that skips the lock file, and Xwayland then
        # deletes the socket of a running server of the same user and takes its number.
        for n in range(170, 200):
            if not os.path.lexists(f"/tmp/.X11-unix/X{n}") and not os.path.lexists(f"/tmp/.X{n}-lock"):
                break
        else:
            raise RuntimeError("no free X display number")
        self.x = f":{n}"
        self.server = subprocess.Popen(["Xwayland", self.x, "-fullscreen", "-geometry", f"{self.width}x{self.height}", "-noreset"] + os.environ.get("CMB_XARGS", "").split(),
                                       env=dict(self.clean, WAYLAND_DISPLAY=self.display),
                                       stdout=open(os.path.join(self.dir, "x.log"), "w"), stderr=subprocess.STDOUT)
        self.procs.append(self.server)
        for _ in range(100):
            time.sleep(0.1)
            if self.server.poll() is not None:
                raise RuntimeError("the test X server didn't start; see " + self.dir)
            if os.path.exists(f"/tmp/.X11-unix/X{n}"):
                break
        k = socket.socket(socket.AF_UNIX)
        k.connect(f"/tmp/.X11-unix/X{n}")
        owner = struct.unpack("3i", k.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))[0]
        k.close()
        if owner != self.server.pid or int(open(f"/tmp/.X{n}-lock").read()) != owner:
            raise RuntimeError(f"display {self.x} isn't the server started here")
        time.sleep(0.5)
        return self

    def __exit__(self, *a):
        for p in self.tools:
            if p.poll() is None:
                p.kill(); p.wait()
        super().__exit__(*a)

    def env(self):         # for grim and the virtual mouse, which talk to the sway around the X server
        return dict(self.clean, WAYLAND_DISPLAY=self.display, CMB_EXTENT=f"{self.width}x{self.height}")

    def xenv(self, **more):   # for X programs
        return dict(self.clean, DISPLAY=self.x, XDG_SESSION_TYPE="x11", **more)

    def tool(self, *args):    # runs it; "comp", "win", "cursor", "grab", "hold" and "line" stay
        a = [TOOL] + [str(x) for x in args]
        if args[0] not in ("comp", "win", "cursor", "grab", "hold", "line"):
            return subprocess.run(a, env=self.xenv(), capture_output=True, text=True, timeout=10).stdout.strip()
        p = subprocess.Popen(a, env=self.xenv(), stdout=subprocess.PIPE, text=True)
        self.tools.append(p)
        assert p.stdout.readline() == "ready\n"
        return p

    def move(self, speed, secs, stay=0, cx=960, cy=540, r=300, hz=125):   # circles; its .stdout.readline() waits for the end of the movement
        p = subprocess.Popen([os.path.join(HERE, "vpointer")] + [str(a) for a in (cx, cy, r, speed, secs, hz, stay)], env=self.env(), stdout=subprocess.PIPE, text=True)
        self.tools.append(p)
        return p
