# Runs the X11 engine on a hidden X server (`make -C linux/test x11` first; see x11env.py: the real session is out of reach):
#   python3 x11.py draw       the cursor's picture and the blur's pixels, against the engine and the renderer
#   python3 x11.py use        blur, hiding, shapes, clicks, sleep, CPU
#   python3 x11.py desktop    fullscreen, lock screen, hotkey, compositor coming and going, two monitors
#   python3 x11.py failures   killed, frozen, server gone; which engine the tray starts
#   python3 x11.py kills      200 engines killed at random moments
#   python3 x11.py desktops [installer xfwm4 marco picom cinnamon]    under the real ones, on Xvfb, from a private root folder with these programs in
#                             it (CMB_TEST_ROOT, default ~/.cache/cmb-test/root; skipped without one). Not muffin alone: without
#                             Cinnamon around it, it leaves windows unpainted there
# CMB_ENGINE: another engine, for example one built with the sanitizers. CMB_XARGS: more for the X server ("-extension MIT-SHM").
import random, signal
from x11env import X11, HERE, ROOT
import os, shutil, subprocess, sys, tempfile, time

ENGINE = os.environ.get("CMB_ENGINE") or os.path.join(ROOT, "build", "cursormotionblur-engine-x11")
SLOW = 30 if os.environ.get("CMB_ENGINE") else 1
PINK, W, H = "FF00FF", 1920, 1080
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print(("ok   " if ok else "FAIL ") + what, flush=True)


def until(f, secs):
    end = time.time() + secs
    while time.time() < end:
        if f():
            return True
        time.sleep(0.02)
    return False


def see(e, colour=PINK, region=None):
    """What is on the screen, with the cursor: is the cursor there (pixels of exactly its colour: the blur is never opaque), how many
    pixels have something of its colour without being it (the blur), and how many are black."""
    data = open(e.shot(os.path.join(e.dir, "a.ppm"), cursor=True, region=region), "rb").read().split(b"\n", 3)[3]
    c = bytes.fromhex(colour)

    def where(*tests):   # a byte for each pixel, 1 where all three channels pass; whole pictures at a time, as a desktop that fades in has no plain rows
        r, g, b = (int.from_bytes(data[k::3].translate(bytes(t(v) for v in range(256))), "little") for k, t in enumerate(tests))
        return r & g & b
    pure = where(*(lambda v, k=k: v == k for k in c))
    black = where(*[lambda v: v == 0] * 3) & ~pure
    blur = where(*(lambda v, k=k: v > 0x84 if k > 0x80 else v < 0x7C for k in c)) & ~pure & ~black
    return pure.bit_count(), blur.bit_count(), black.bit_count()


def gone(e, t, look=None):   # is the cursor back and the blur gone, and when, from t on, was that last seen not to be so?
    late = time.time() - t   # (a look itself can take 0.4 s on a busy computer, and what it shows is from any moment of that)
    while time.time() - t < 8:
        at = time.time()
        if (look or (lambda: see(e) == (768, 0, 0)))(): return True, late
        late = at - t
    return False, late


def ticks(pid):
    f = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
    s = open(f"/proc/{pid}/status").read()
    return int(f[11]) + int(f[12]), int(s.split("\nvoluntary_ctxt_switches:")[1].split()[0])


def geometry(e):
    g = e.tool("look").split()
    return tuple(map(int, g[:4])) + (g[4],) if g else None


class Session(X11):      # with a desktop window, a compositor and a cursor
    comp = cursor = None

    def _start(self):
        super()._start()
        self.desk = self.tool("win", 0, 0, W, H, "808080")
        self.comp = self.tool("comp")
        self.pick(PINK, 24, 32, 4, 3)
        self.log = open(os.path.join(self.dir, "engine.log"), "w+")
        return self

    def pick(self, *a):
        old, self.cursor = self.cursor, self.tool("cursor", *a)
        if old: self.stop(old)

    def stop(self, p):
        p.kill(); p.wait()

    def start(self):
        p = subprocess.Popen([ENGINE], env=self.xenv(), stderr=self.log)
        self.tools.append(p)
        time.sleep(0.4 if SLOW == 1 else 1)
        return p

    def said(self):
        return open(self.log.name).read()


def draw(e):
    for size in (None, 16, 256):
        e.pick(*((PINK, size, size, 4, 3) if size else ("pattern",)))
        m = e.move(300, 0.2, 30); m.stdout.readline(); time.sleep(0.3)
        r = subprocess.run([os.path.join(ROOT, "build", "x11draw")] + [str(size)] * bool(size), env=e.xenv(), capture_output=True, text=True, timeout=60)
        print(r.stdout + r.stderr, end=""); m.kill(); m.wait()
        check(r.returncode == 0, f"{f'a cursor of {size} px: ' if size else ''}drawn as the engine and the renderer say")


def use(e):
    p = e.start()
    check(p.poll() is None and geometry(e) == (-10, -10, 1, 1, "mapped"), "started, its window out of sight")
    a = ticks(p.pid); time.sleep(3); b = ticks(p.pid)
    check(a == b, f"asleep at rest ({b[0] - a[0]} ticks, {b[1] - a[1]} wakeups in 3 s)")
    m = e.move(300, 1.2, 0.8); time.sleep(0.5); s = see(e)
    check(s[0] == 768 and s[1] == 0, f"slow movement: cursor, no blur {s}"); m.wait()
    m = e.move(4500, 1.5, 6); time.sleep(0.6); s = see(e)
    check(s[0] == 0 and s[1] > 1500, f"fast movement: blur, cursor hidden {s}")
    check(geometry(e) == (0, 0, W, H + 1, "mapped"), "its window is over the screen")
    m.stdout.readline(); time.sleep(0.15); s = see(e)
    check(s == (768, 0, 0), f"stopped: cursor back, blur gone {s}")
    time.sleep(2.2)
    check(geometry(e)[:4] == (-10, -10, 1, 1), "its window goes after 2 s")
    a = ticks(p.pid); time.sleep(3); b = ticks(p.pid)
    check(a == b, f"asleep again ({b[0] - a[0]} ticks, {b[1] - a[1]} wakeups in 3 s)"); m.wait()

    # another picture while the cursor is hidden: colour and size change on the way
    m = e.move(4500, 3, 1); time.sleep(0.5); s = see(e)
    e.pick("0000FF", 60, 60, 30, 30); time.sleep(0.2); t = see(e, "0000FF"); u = see(e)
    check(s[1] > 1500 and t[0] == 0 and t[1] > 1.4 * s[1] and u[1] == 0, f"another cursor in mid-flick: {s[1]} pixels of the first, {t[1]} of the second, {u[1]} left of the first")
    m.stdout.readline(); time.sleep(0.2); s = see(e, "0000FF")
    check(s == (3600, 0, 0), f"and it is the one that comes back {s}"); m.wait()
    e.pick("busy"); m = e.move(4500, 1); time.sleep(0.6); s = see(e)
    check(s[0] == 0 and s[1] > 1500, f"an animated cursor {s}"); m.wait()
    e.pick(PINK, 24, 32, 4, 3, 0); m = e.move(4500, 1); time.sleep(0.6); s = see(e)
    check(s == (0, 0, 0), f"a cursor its app made invisible: no blur {s}"); m.wait()
    e.pick(PINK, 24, 32, 4, 3)

    # clicks
    w = e.tool("win", 200, 100, 1500, 900, "808080")
    m = e.move(4500, 2); time.sleep(0.5); up = geometry(e)[2] == W
    for _ in range(5):
        e.tool("click"); time.sleep(0.05)
    m.wait(); e.stop(w)
    got = w.stdout.read().count("click")
    check(up and got == 5, f"clicks go through the blur ({got} of 5)")

    e.write_settings({"HideWhenFast": "False"}); m = e.move(4500, 1); time.sleep(0.6); s = see(e)
    check(s[0] > 0 and s[1] > 1500, f"hiding switched off: both {s}"); m.wait()
    e.write_settings({}); m = e.move(4500, 6); time.sleep(0.5)
    a = ticks(p.pid); time.sleep(5); b = ticks(p.pid)
    hz = os.sysconf("SC_CLK_TCK")
    mem = int(open(f"/proc/{p.pid}/status").read().split("VmRSS:")[1].split()[0]) / 1024
    check((b[0] - a[0]) / hz / 5 < 0.05 * SLOW, f"CPU while drawing: {(b[0] - a[0]) * 100 / hz / 5:.1f}% of a core, {(b[1] - a[1]) / 5:.0f} wakeups/s, {mem:.1f} MB"); m.wait()
    p.terminate(); p.wait(3)
    check(p.returncode == 0 and geometry(e) is None, f"ends when asked ({p.returncode})")


def desktop(e):
    p = e.start()
    m = e.move(4500, 60); time.sleep(0.6)
    blur = lambda: (lambda s: s[0] == 0 and s[1] > 1500)(see(e))
    none = lambda: (lambda s: s[0] == 768 and s[1] == 0 and s[2] == 0)(see(e))

    check(blur(), "blur"); w = e.tool("win", 0, 0, W, H, "808080", "full"); t = time.time()
    check(until(none, 1.2), f"fullscreen window: no blur, cursor back (seen after {time.time() - t:.1f} s)")
    check(geometry(e)[4] == "unmapped", "its window is out of the game's way")
    a = ticks(p.pid)[1]; time.sleep(2); n = ticks(p.pid)[1] - a
    check(n <= 40, f"paused while the mouse moves: {n / 2:.0f} wakeups/s")
    e.write_settings({"PauseInFullscreen": "False"}); check(until(blur, 1.2), "pause switched off: blur over it")
    e.write_settings({}); check(until(none, 1.2), "and on"); e.stop(w); t = time.time()
    check(until(blur, 1.5), f"it closes: blur again (seen after {time.time() - t:.1f} s)")
    w = e.tool("win", 0, 0, W, H, "808080", "lock"); check(until(none, 1.2), "lock screen: no blur, cursor not hidden")
    check(all(none() for _ in range(5)), "and it stays so"); e.stop(w); check(until(blur, 1.5), "unlocked: blur")
    e.write_settings({"PauseInFullscreen": "False"}); w = e.tool("win", 0, 0, W, H, "808080", "lock"); time.sleep(1); s = [see(e) for _ in range(12)]
    check(all(a == 768 and b > 1500 for a, b, _ in s), f"the same with the pause off: a blur, and the cursor stays in each of 12 looks {[t for t in s if t[0] != 768 or t[1] <= 1500][:3]}")
    e.stop(w); e.write_settings({}); until(blur, 1.5)
    w = e.tool("win", 460, 90, 1000, 900, "808080", "lock"); time.sleep(0.1); s = [blur() for _ in range(20)]
    check(all(s), f"a menu opens below the moving mouse: blur in {sum(s)} of 20 looks"); e.stop(w)
    n = 0
    for _ in range(4):
        h = e.tool("hold", 0.8); h.wait(); n += until(blur, 0.5)
    check(n == 4 and p.poll() is None, f"the X server answers nobody for 0.8 s, 4 times: blur right after in {n}, engine not killed")

    on = lambda: e.read_settings()["Enabled"]
    e.tool("key"); check(until(none, 0.5) and on() == "False", "Ctrl+Alt+B: off")
    time.sleep(0.2); a = ticks(p.pid)[1]; time.sleep(2); n = ticks(p.pid)[1] - a
    check(n == 0, f"off, the mouse moving: {n} wakeups in 2 s")
    e.tool("key", 0.05, "caps"); check(until(blur, 0.8) and on() == "True", "and on, with Caps Lock")
    e.tool("key", 1.5); check(on() == "False", "held for 1.5 s: switches once"); e.tool("key")
    e.write_settings({"HotkeyMods": 6}); time.sleep(0.2); e.tool("key"); time.sleep(0.2); check(on() == "True", "another hotkey chosen: the old one is free")
    g = e.tool("grab"); e.write_settings({}); time.sleep(0.3); check("already used" in e.said(), "taken by another program: said"); e.stop(g)

    e.stop(e.comp)
    ok = until(lambda: see(e)[2] == 0, 0.3); time.sleep(0.2)
    check(ok and none() and p.poll() is None, "compositor gone while drawing: nothing drawn, cursor not hidden")
    time.sleep(3.2); check(e.said().count("needs a compositor") == 1 and all(none() for _ in range(5)), "said once, and it stays so")
    e.comp = e.tool("comp"); check(until(blur, 1), "compositor started: blur")

    x = lambda *a: subprocess.run(["xrandr", *a], env=e.xenv(), capture_output=True, text=True)
    out = [l.split()[0] for l in x().stdout.split("\n") if " connected" in l][0]
    x("--setmonitor", "Left", "900/238x1080/286+0+0", out); x("--setmonitor", "Right", "1020/270x1080/286+900+0", "none"); time.sleep(0.3)
    m.kill(); m.wait()
    m = e.move(4500, 1.5, 0, 400, 540, 200); time.sleep(0.6); g, l = geometry(e), see(e); m.wait()
    m = e.move(4500, 1.5, 0, 1500, 540, 200); time.sleep(0.6); h, r = geometry(e), see(e); m.wait()
    check(g[:4] == (0, 0, 900, 1081) and h[:4] == (900, 0, 1020, 1081) and l[1] > 1500 and r[1] > 1500, f"two monitors: {g} {l[1]}, {h} {r[1]}")
    m = e.move(4500, 2); seen = {geometry(e)[:3] for _ in range(60) if not time.sleep(0.02)}; m.wait()
    check(p.poll() is None and {(0, 0, 900), (900, 0, 1020)} <= seen, "across both: the window follows")

    # speeds count on the main monitor's scale: at 1400 px/s this one (64 px/cm) is too slow for a blur, and so is the other (32 px/cm)
    x("--setmonitor", "*Left", "960/150x1080/169+0+0", out); x("--setmonitor", "Right", "960/300x1080/338+960+0", "none"); time.sleep(0.3)
    got = []
    for speed, cx in ((1400, 480), (1400, 1440), (4500, 480), (4500, 1440)):
        m = e.move(speed, 1.2, 0, cx, 540, 200); time.sleep(0.6); got.append(see(e)); m.wait()
    check([s[1] > 1000 for s in got] == [False, False, True, True], f"the same speeds count on a second monitor half as dense {got}")

    # a size no monitor has: the desktop's dpi counts instead, as on Windows (96: 38 px/cm; 192: 76)
    x("--delmonitor", "Right"); got = []
    for mm, dpi in ((100, 0), (100, 192), (100, 96), (300, 96)):
        e.tool("dpi", dpi); x("--setmonitor", "*Left", f"1920/{mm}x1080/{mm * 9 // 16}+0+0", out); time.sleep(0.3)
        m = e.move(1400, 1.2); time.sleep(0.6); got.append(see(e)[1] > 0); m.wait()
    check(got == [True, False, True, False], f"a monitor 10 cm wide: the desktop's dpi counts {got}")

    # Ctrl+Alt+Z, with a layout that has Z where the other has Y
    subprocess.run(["setxkbmap", "-layout", "us,de"], env=e.xenv(), stderr=subprocess.DEVNULL); e.write_settings({"HotkeyKey": 90}); time.sleep(0.4)
    def toggles(code):
        a = on(); e.tool("key", 0.05, "-", code); time.sleep(0.3); return on() != a
    e.tool("group", 0); time.sleep(0.2); us = toggles(52), toggles(29)
    e.tool("group", 1); time.sleep(0.2); de = toggles(52), toggles(29)
    check(us == (True, False) and de == (False, True), f"the hotkey is where the keyboard layout in use has it (us {us}, de {de})")
    if on() == "False": e.write_settings({"HotkeyKey": 90})
    time.sleep(0.3); a = ticks(p.pid)[1]; time.sleep(2); n = ticks(p.pid)[1] - a; check(n == 0, f"and still asleep at rest ({n} wakeups in 2 s)")


def failures(e):
    m = e.move(4500, 60)
    for sig, name, most in ((signal.SIGKILL, "killed", 0.4), (signal.SIGSEGV, "crashed", 0.5), (signal.SIGTERM, "ended", 0.4), (signal.SIGSTOP, "frozen", 0.9)):   # frozen: up to 5 s if it was just asking a busy X server
        p = e.start(); time.sleep(0.4); s = see(e)
        p.send_signal(sig); t = time.time(); p.wait(8); end = time.time() - t
        back, took = gone(e, t)
        check(s[0] == 0 and s[1] > 1500 and back and e.tool("look") == "" and (took < most or name == "frozen" and 4.9 < took < 5.9),
              f"{name} in the middle of a hide: ended after {end:.2f} s, cursor away or blur there until {took:.2f} s")
    p = e.start(); time.sleep(0.4); ok = until(lambda: see(e)[0] == 0, 1); h = e.tool("hold", 1); time.sleep(0.4); p.send_signal(signal.SIGSTOP); h.wait(); t = time.time()
    p.wait(8); took = time.time() - t; back, _ = gone(e, t)
    check(ok and back and took < 6, f"frozen while it waits for the X server: ended after {took:.1f} s, cursor back")
    m.kill(); m.wait()

    d = os.path.join(e.dir, "bin"); os.makedirs(d)
    shutil.copy(os.path.join(ROOT, "build", "cursormotionblur"), d)
    for n in ("cursormotionblur-engine", "cursormotionblur-engine-x11"):
        with open(os.path.join(d, n), "w") as f: f.write(f"#!/bin/sh\necho {n} > {d}/ran\nexit 78\n")
        os.chmod(os.path.join(d, n), 0o755)
    base = {k: v for k, v in e.xenv().items() if k not in ("DISPLAY", "XDG_SESSION_TYPE")}
    base["DBUS_SESSION_BUS_ADDRESS"] = "unix:path=/nonexistent"
    for env, want in (({"DISPLAY": e.x}, "-x11"), ({"DISPLAY": e.x, "XDG_SESSION_TYPE": "x11"}, "-x11"), ({"DISPLAY": e.x, "XDG_SESSION_TYPE": "tty"}, "-x11"),
                      ({"DISPLAY": e.x, "WAYLAND_DISPLAY": "wayland-1"}, ""), ({"DISPLAY": e.x, "XDG_SESSION_TYPE": "wayland"}, ""), ({}, "")):
        p = subprocess.Popen([os.path.join(d, "cursormotionblur")], env=dict(base, **env), stderr=subprocess.DEVNULL); time.sleep(0.4); p.terminate(); p.wait(3)
        ran = open(d + "/ran").read().strip(); os.remove(d + "/ran")
        check(ran == "cursormotionblur-engine" + want, f"the tray with {env} starts {ran}")

    blur = lambda: (lambda s: s[0] == 0 and s[1] > 1500)(see(e))
    kid = lambda: subprocess.run(["pgrep", "-P", str(p.pid)], capture_output=True, text=True).stdout.split()
    shutil.copy(ENGINE, os.path.join(d, "cursormotionblur-engine-x11"))
    p = subprocess.Popen([os.path.join(d, "cursormotionblur")], env=dict(e.xenv(), DBUS_SESSION_BUS_ADDRESS=base["DBUS_SESSION_BUS_ADDRESS"]), stderr=subprocess.DEVNULL)
    e.tools.append(p); m = e.move(4500, 7); ok = until(blur, 2); os.kill(int(kid()[0]), signal.SIGKILL); t = time.time()
    back, took = gone(e, t); check(ok and back and took < 0.5 and until(blur, 3), f"the real engine under the tray, killed: cursor away until {took:.1f} s, and blur again after {time.time() - t:.1f} s")
    p.terminate(); t = time.time(); p.wait(3); back, took = gone(e, t); check(back and took < 0.5 and e.tool("look") == "", "Exit: both gone"); m.kill(); m.wait()

    p = e.start(); m = e.move(4500, 5); time.sleep(0.6)
    tray = subprocess.Popen([os.path.join(d, "cursormotionblur")], env=dict(e.xenv(), DBUS_SESSION_BUS_ADDRESS=base["DBUS_SESSION_BUS_ADDRESS"]), stderr=subprocess.DEVNULL)
    e.tools.append(tray); time.sleep(0.6); up = tray.poll() is None
    e.server.terminate(); t = time.time(); p.wait(3)   # not killed: it would leave its lock file
    check(p.returncode == 75, f"X server gone: ends with {p.returncode} after {time.time() - t:.2f} s"); m.kill()
    left = until(lambda: tray.poll() is not None, 3); check(up and left and time.time() - t < 1.5, f"and the tray leaves its place to the next session's ({time.time() - t:.1f} s)")
    p = e.start(); p.wait(3); check(p.returncode == 75, f"no X server at all: {p.returncode}")


def kills(e):
    shm = lambda: len(open("/proc/sysvipc/shm").readlines())
    fds = lambda: len(os.listdir(f"/proc/{e.server.pid}/fd"))
    mem = lambda: int(open(f"/proc/{e.server.pid}/status").read().split("VmRSS:")[1].split()[0]) // 1024
    m = e.move(4500, 90, 0)
    r = random.Random(1); had = 0; f0 = m0 = 0; s0 = shm()
    for i in range(200):
        p = subprocess.Popen([ENGINE], env=e.xenv(), stderr=e.log)
        time.sleep(r.uniform(0, 0.25))
        if i % 10 == 0: had += e.tool("look").startswith("0 0")
        p.send_signal(r.choice([signal.SIGKILL, signal.SIGKILL, signal.SIGTERM, signal.SIGSEGV])); p.wait(2)
        if i == 20: time.sleep(0.2); f0, m0 = fds(), mem()
        if e.server.poll() is not None: break
    time.sleep(0.3); s = see(e)
    check(e.server.poll() is None and had > 3, f"the X server survives 200 dying engines (window up in {had} of 20 looks)")
    check(s == (768, 0, 0) and e.tool("look") == "", f"cursor there, no window left {s}")
    check(fds() <= f0 + 2 and mem() < m0 + 40 and shm() <= s0, f"nothing left in the server: descriptors {f0} -> {fds()}, {m0} -> {mem()} MB, shared memory {s0} -> {shm()}")
    m.kill(); m.wait(); p = e.start(); m = e.move(4500, 1); time.sleep(0.6); s = see(e)
    check(s[0] == 0 and s[1] > 1500, f"and the next one works {s}"); m.wait()


class Desk(Session):     # Xvfb with a real window manager and compositor
    def __init__(self, name):
        super().__init__(W, H)
        self.name = name

    def _start(self):
        self.dir = tempfile.mkdtemp()
        self.config = os.path.join(self.dir, "config")
        os.makedirs(os.path.join(self.config, "CursorMotionBlur"))
        self.write_settings({})
        self.x = ":170"
        self.clean = dict({k: v for k, v in os.environ.items()}, XDG_CONFIG_HOME=self.config, HOME=self.dir, XDG_CURRENT_DESKTOP="X-Cinnamon" if self.name == "cinnamon" else "")
        self.out = open(os.path.join(self.dir, "out.log"), "w")
        self.server = self.run("Xvfb", self.x, "-screen", "0", f"{W}x{H}x24", "-noreset", "-fbdir", self.dir)
        until(lambda: os.path.exists("/tmp/.X11-unix/X170"), 5); time.sleep(0.3)
        self.run("dbus-daemon", "--session", "--nofork", "--address=unix:path=/run/dbus/system_bus_socket")   # Cinnamon asks for one
        bus = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1"], env=self.xenv(), stdout=subprocess.PIPE, stderr=self.out, text=True)
        self.procs.append(bus)
        self.clean["DBUS_SESSION_BUS_ADDRESS"] = bus.stdout.readline().strip()
        self.log = open(os.path.join(self.dir, "engine.log"), "w+")
        self.tool("mode", W, H)
        self.manager()
        return self

    def run(self, *a):
        p = subprocess.Popen(a, env=self.xenv(), stdout=self.out, stderr=self.out)
        self.procs.append(p)
        return p

    def ask(self, *a):
        return subprocess.run(a, env=self.xenv(), capture_output=True, text=True, timeout=20).stdout

    def manager(self):
        self.wm = self.run(*{"xfwm4": ("xfwm4", "--compositor=on"), "marco": ("marco",), "picom": ("picom", "--config", "/etc/xdg/picom.conf"),
                             "cinnamon": ("cinnamon",)}[self.name])
        time.sleep(8 if self.name == "cinnamon" else 3)
        assert self.wm.poll() is None, open(self.out.name).read()[-3000:]

    def composite(self, on):
        if self.name == "xfwm4": self.ask("xfconf-query", "-c", "xfwm4", "-p", "/general/use_compositing", "-n", "-t", "bool", "-s", "true" if on else "false")
        elif self.name == "marco": self.ask("gsettings", "set", "org.mate.Marco.general", "compositing-manager", "true" if on else "false")
        elif on: self.manager()
        else: self.wm.terminate(); self.wm.wait(5)

    def shot(self, path, cursor=True, region=None):   # what Xvfb would send to a screen, with the cursor
        fb = None
        for _ in range(6):   # the server may draw while we read: two that are the same are whole
            old, fb = fb, open(os.path.join(self.dir, "Xvfb_screen0"), "rb").read()[-W * H * 4:]
            if fb == old: break
        rgb = bytearray(W * H * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = fb[2::4], fb[1::4], fb[0::4]
        if region:
            (x, y), (w, h) = (map(int, r.split(c)) for r, c in zip(region.split(), ",x"))
            rgb = b"".join(rgb[(k * W + x) * 3:(k * W + x + w) * 3] for k in range(y, y + h))
        open(path, "wb").write(b"P6\n0 0\n255\n" + rgb)
        return path

    def move(self, speed, secs, stay=0, cx=960, cy=540, r=300):
        p = subprocess.Popen([os.path.join(HERE, "x11tool"), "circle"] + [str(a) for a in (cx, cy, r, speed, secs)], env=self.xenv(), stdout=subprocess.DEVNULL)
        self.tools.append(p)
        return p


def weakest(e):   # how far the blur takes the green out of the grey: 0 to 1; None while the cursor is there
    for _ in range(3):   # Xvfb draws its cursor itself, and takes it away for a moment while something is drawn below it: look again
        data = open(e.shot(os.path.join(e.dir, "s.ppm")), "rb").read().split(b"\n", 3)[3]
        if data.count(bytes.fromhex(PINK) * 24): return None
        if min(data[1::3]) < 120: break
    return 1 - min(data[1::3]) / 128


def desk(e):
    say = lambda ok, what: check(ok, f"{e.name}: {what}")
    under = lambda kind: e.tool("win", 0, 0, W, H, "808080", kind)
    blur = lambda: (lambda s: s[0] == 0 and s[1] > 1500)(see(e))
    none = lambda: (lambda s: s[0] == 768 and s[1] == 0 and s[2] == 0)(see(e))
    plain = lambda: see(e) == (768, 0, 0) or see(e) == (768, 0, 0)   # twice: see weakest()

    # the desktop's own cursor, over whatever it shows
    p = e.start(); a = open(e.shot(os.path.join(e.dir, "a.ppm")), "rb").read()
    m = e.move(4500, 60); time.sleep(0.6); n = t = 0
    while n <= 700 and t < 10:       # the compositor may still be busy with its own start
        b = open(e.shot(os.path.join(e.dir, "b.ppm")), "rb").read(); n = sum(x != y for x, y in zip(a[1::3], b[1::3])); t += 1
    m.kill(); m.wait(); time.sleep(0.2)
    say(n > 700, f"its own cursor blurs ({n} pixels changed)")
    p.terminate(); p.wait(3)

    # the pixels, over a panel and over a fullscreen window
    e.pick("pattern")
    kinds = {"picom": (("full", "fullscreen window"),), "cinnamon": (("wmfull", "fullscreen window"),)}   # Cinnamon's own panel: below
    for kind, name in kinds.get(e.name, (("wmfull", "fullscreen window"), ("dock", "panel"))):
        w = under(kind); time.sleep(1); e.stop(e.cursor); e.cursor = None; e.pick("pattern"); time.sleep(0.2)
        r = subprocess.run([os.path.join(ROOT, "build", "x11draw")], env=e.xenv(), capture_output=True, text=True, timeout=90)
        print("     " + r.stdout.strip().replace("\n", "\n     ") + r.stderr)
        say(r.returncode == 0, f"over a {name}: every pixel of 36 screens as the engine and the renderer say, no shadow, no fade")
        e.stop(w)

    w = under("plain" if e.name == "picom" else "dock"); time.sleep(0.8); e.pick(PINK, 24, 32, 4, 3)
    cpu = lambda: (ticks(e.wm.pid)[0] + ticks(e.server.pid)[0]) / os.sysconf("SC_CLK_TCK")   # picom has the X server draw
    a = cpu(); m = e.move(4500, 4); m.wait(); without = (cpu() - a) / 4
    p = e.start(); time.sleep(0.8)
    a = ticks(p.pid); time.sleep(3); b = ticks(p.pid)
    say(a == b, f"asleep at rest ({b[1] - a[1]} wakeups in 3 s)")
    m = e.move(4500, 60); time.sleep(0.12); first = [weakest(e) for _ in range(3)]; time.sleep(0.4); full = weakest(e) or 0; s = see(e); m.kill(); m.wait(); until(plain, 1); t = see(e)
    say(s[0] == 0 and s[1] > 1500 and t == (768, 0, 0), f"flick: blur, cursor hidden {s}; stopped: back {t}")
    say(all(f is None or f > 0.55 for f in first), f"the first one is as strong at once ({full:.2f}: {[f and round(f, 2) for f in first]})")
    m = e.move(300, 0.6); time.sleep(0.4); s = see(e); say(s == (768, 0, 0), f"slow: no blur {s}"); m.wait()
    m = e.move(4500, 60); time.sleep(0.5); looks = [see(e) for _ in range(40)]; m.kill(); m.wait(); time.sleep(0.3)
    # Only a missing blur or a cursor that shows is flicker. On a busy computer the compositor now and then paints our next picture in the
    # last one's place only, and the trail is shorter until its next paint; the engine can't help that.
    odd = [s for s in looks if s[0] == 768 or s[1] < 500]
    say(not odd, f"no flicker in 40 looks at a steady flick, a cut trail in {sum(s[1] < 1500 for s in looks)} {odd[:4]}")
    a, x = cpu(), ticks(p.pid)[0]; m = e.move(4500, 4); m.wait(); hz = os.sysconf("SC_CLK_TCK")
    print(f"     {e.name}: CPU while the mouse moves: compositor and X server {without * 100:.0f}% of a core without the blur, {(cpu() - a) * 25:.0f}% with; engine {(ticks(p.pid)[0] - x) * 25 / hz:.1f}%")

    top = e.tool("win", 400, 200, 1100, 700, "808080", "plain" if e.name == "picom" else "dock"); time.sleep(0.8)
    m = e.move(4500, 2, r=200); time.sleep(0.5); up = geometry(e)[2] == W
    for _ in range(5): e.tool("click"); time.sleep(0.05)
    m.wait(); e.stop(top); got = top.stdout.read().count("click")
    say(up and got == 5, f"clicks go through ({got} of 5)")

    m = e.move(4500, 120); say(until(blur, 1.5), "blur")
    if e.name == "cinnamon":
        m.kill(); m.wait(); time.sleep(0.8); got = []
        for _ in range(8):       # each starts from rest on the panel
            l = e.tool("line", 960, 1070, 960, 170, 0.2); time.sleep(0.12); got.append(see(e)[1]); l.wait(); time.sleep(0.2)
        say(min(got) > 1000, f"8 flicks that start on its panel, each with a blur {got}")
        m = e.move(4500, 120, 0, 960, 980, 70); time.sleep(0.6); looks = [see(e)[:2] for _ in range(40)]
        bad = [s for s in looks if s[0] or s[1] < 300]; say(not bad, f"over the panel's edge: blur and no cursor in {40 - len(bad)} of 40 looks {bad[:4]}")
        js = lambda s: e.ask("gdbus", "call", "--session", "--dest", "org.Cinnamon", "--object-path", "/org/Cinnamon", "--method", "org.Cinnamon.Eval", s)
        m.kill(); m = e.move(4500, 120); time.sleep(0.6)
        said = js("let a = new imports.gi.Clutter.Actor({ reactive: true, width: 1920, height: 1080, background_color: new imports.gi.Clutter.Color({ red: 128, green: 128, blue: 128, alpha: 255 }) });"
                  "global.stage.add_child(a); global.stage.set_child_above_sibling(a, null); global.cmbTest = a; imports.ui.main.pushModal(a)")
        time.sleep(0.15); looks = [see(e)[0] or see(e)[0] for _ in range(24)]       # its lock screen is made like this; twice: see weakest()
        say("true" in said and min(looks) >= 768, f"the shell covers all, like its lock screen: cursor there in {sum(n >= 768 for n in looks)} of 24 looks ({said.strip()})")
        js("imports.ui.main.popModal(global.cmbTest); global.cmbTest.destroy()"); say(until(blur, 1.5), "and gone: blur"); time.sleep(0.5)   # until it has given the keyboard back
    e.tool("key"); ok = until(plain, 0.6); off = e.read_settings()["Enabled"]
    e.tool("key"); say(ok and off == "False" and until(blur, 1) and e.read_settings()["Enabled"] == "True", "Ctrl+Alt+B: off and on")

    f = under("full" if e.name == "picom" else "wmfull"); t = time.time(); e.stop(e.cursor); e.cursor = None; e.pick(PINK, 24, 32, 4, 3)
    say(until(plain, 1.5) and all(plain() for _ in range(5)), f"fullscreen: paused (seen after {time.time() - t:.1f} s)")
    weak = []; seen = 0
    for i in range(5 if e.name == "picom" else 1):   # picom fades our window in only now and then
        if i: f = under("full"); time.sleep(1)
        e.stop(f); t = time.time()
        while time.time() - t < (1.2 if i else 2):
            s = weakest(e)      # a steady flick goes from 0.62 to 0.91, by where the mouse reports fall
            if s is not None and s < 0.55: s = weakest(e)
            if s is not None: seen += 1; weak += [round(s, 2)] if s < 0.55 else []
    say(seen and not weak, f"closed: blur again, never a hidden cursor with a faint blur ({seen} looks, too faint: {weak[:6]})")

    e.composite(False); until(plain, 5); s = see(e)
    say(s[0] == 768 and s[1] == 0 and all(plain() for _ in range(5)) and p.poll() is None, f"compositor off while drawing: nothing drawn, cursor there {s}")
    e.composite(True); ok = until(blur, 4); say(ok and e.wm.poll() is None, "and on: blur" if ok else f"and on: no blur; compositor {e.wm.poll()}, engine {p.poll()}: {open(e.out.name).read()[-600:]}")

    e.pick(PINK, 24, 32, 4, 3, 255, "gone"); time.sleep(0.3); say(e.cursor.poll() is not None and until(blur, 1), "a cursor whose program has ended blurs too")
    e.pick(PINK, 24, 32, 4, 3)
    for sig, name in ((signal.SIGKILL, "killed"), (signal.SIGSTOP, "frozen")):
        ok = until(blur, 1.5); p.send_signal(sig); t = time.time(); p.wait(8); back, took = gone(e, t, plain)
        say(ok and back and (took < (1.2 if e.name == "picom" else 0.9) or name == "frozen" and 4.9 < took < 6.2) and e.tool("look") == "", f"{name} in the middle of a hide: cursor away or blur there until {took:.2f} s"); p = e.start()
    m.kill(); m.wait(); p.terminate(); p.wait(3)      # (picom fades out the window of a dead program, for about 0.35 s)


def installer():     # on GNOME: is the extension on after the next log in, whatever was in the lists?
    d = tempfile.mkdtemp(); uuid = "cursormotionblur@sidlikesgrapess.github.io"
    os.makedirs(os.path.join(d, "gnome", uuid)); shutil.copy(os.path.join(ROOT, "dist-files", "install.sh"), d)
    test = """for off in "$@"; do
        gsettings set org.gnome.shell enabled-extensions "['x@y']"; gsettings set org.gnome.shell disabled-extensions "$off"; sh $D/install.sh >/dev/null || echo failed
        echo "$(gsettings get org.gnome.shell enabled-extensions) $(gsettings get org.gnome.shell disabled-extensions)"; done"""
    u = f"'{uuid}'"
    r = subprocess.run(["dbus-run-session", "--", "sh", "-c", test, "sh", "[]", f"[{u}]", f"[{u}, 'a@b']", f"['a@b', {u}]", f"['a@b', {u}, 'c@d']"], capture_output=True, text=True,
                       env=dict(os.environ, D=d, HOME=d, XDG_CURRENT_DESKTOP="GNOME", WAYLAND_DISPLAY="none", XDG_SESSION_TYPE="wayland")).stdout.split("\n")[:-1]
    on = f"['x@y', {u}] "
    check(r == [on + "@as []", on + "@as []", on + "['a@b']", on + "['a@b']", on + "['a@b', 'c@d']"], f"installed again on GNOME: on, and out of the list of what is off {r if len(r) != 5 else ''}")


t0 = time.time()
if sys.argv[1] == "desktops":
    for name in sys.argv[2:] or ("installer", "xfwm4", "marco", "picom", "cinnamon"):
        if name == "installer":
            installer(); continue
        with Desk(name) as e:
            desk(e)
            said = e.said()
            if "Sanitizer" in said or "runtime error" in said: check(False, "sanitizers:\n" + said)
    print((f"{fails} failures" if fails else "all good") + f" ({time.time() - t0:.0f} s)")
    sys.exit(fails != 0)
with Session(W, H) as e:
    {"draw": draw, "use": use, "desktop": desktop, "failures": failures, "kills": kills}[sys.argv[1]](e)
    said = e.said()
    if "Sanitizer" in said or "runtime error" in said: check(False, "sanitizers:\n" + said)
print((f"{fails} failures" if fails else "all good") + f" ({time.time() - t0:.0f} s)")
sys.exit(fails != 0)
