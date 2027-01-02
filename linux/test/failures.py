# What happens when things die, in a hidden Hyprland:
#   python3 failures.py tray      the tray starts the engine again, gives up on a crash loop, and takes the engine with it
#   python3 failures.py lost      the desktop goes away: the tray waits for it, but not for ever
#   python3 failures.py flick     how soon a short flick hides the cursor, and that the blur is on screen before it goes
#   python3 failures.py lock      on the lock screen the cursor must stay visible
#   python3 failures.py kills     200 engines killed at random moments while drawing: nothing may be left behind
import json, os, random, re, shutil, signal, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from env import Env, HERE, ROOT, bus_config

fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print(("ok   " if ok else "FAIL ") + what, flush=True)


def until(f, secs):
    end = time.time() + secs
    while time.time() < end:
        r = f()
        if r:
            return r
        time.sleep(0.02)
    return f()


def running(pid):
    try:
        return open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()[0] not in "ZX"
    except OSError:
        return False


def tray(e, env):
    d = os.path.join(e.dir, "bin"); os.makedirs(d)
    shutil.copy(os.path.join(ROOT, "build", "cursormotionblur"), d)
    shutil.copy(os.path.join(ROOT, "build", "engine-fake"), os.path.join(d, "cursormotionblur-engine"))
    opened = os.path.join(e.dir, "opened")
    with open(os.path.join(d, "cursormotionblur-settings"), "w") as f:
        f.write(f"#!/bin/sh\necho >> {opened}\n")
    os.chmod(os.path.join(d, "cursormotionblur-settings"), 0o755)
    exe = os.path.join(d, "cursormotionblur")
    log = open(os.path.join(e.dir, "tray.log"), "w+")
    def kid(p):
        r = subprocess.run(["pgrep", "-P", str(p.pid), "-f", "cursormotionblur-engine"], capture_output=True, text=True).stdout.split()
        return int(r[0]) if r and running(int(r[0])) else 0

    for name, addr in (("without a session bus", "unix:path=/nonexistent"), ("with a session bus", None)):
        en = dict(env)
        bus = None
        if addr:
            en["DBUS_SESSION_BUS_ADDRESS"] = addr
        else:
            conf = bus_config(e.dir, "unix:path=" + os.path.join(e.dir, "bus"))
            bus = subprocess.Popen(["dbus-daemon", "--nofork", "--print-address=1", "--config-file=" + conf], env=en, stdout=subprocess.PIPE, text=True)
            en["DBUS_SESSION_BUS_ADDRESS"] = bus.stdout.readline().strip()
        p = subprocess.Popen([exe], env=en, stderr=log)
        k = until(lambda: kid(p), 2)
        check(k, f"{name}: the engine starts"); time.sleep(0.3)
        n = os.path.getsize(opened) if os.path.exists(opened) else 0
        second = subprocess.run([exe], env=en, timeout=3); time.sleep(0.2)
        check(second.returncode == 0 and os.path.exists(opened) and os.path.getsize(opened) == n + 1 and p.poll() is None, "a second start only opens the settings")
        was = e.read_settings()["Enabled"]
        subprocess.run([exe, "--toggle"], env=en); a = e.read_settings()["Enabled"]
        subprocess.run([exe, "--toggle"], env=en); b = e.read_settings()["Enabled"]
        check((was, a, b) == ("True", "False", "True"), "--toggle switches off and on")
        for i in range(3):
            os.kill(k, signal.SIGKILL); t = time.time()
            new = until(lambda: (lambda x: x if x and x != k else 0)(kid(p)), 3)
            check(new, f"killed: a new engine after {time.time() - t:.1f} s"); k = new
        os.kill(k, signal.SIGKILL); time.sleep(1.6)
        check(not kid(p) and p.poll() is None, "4 times within a minute: stays off, the tray stays")
        subprocess.run([exe, "--toggle"], env=en); time.sleep(0.2); subprocess.run([exe, "--toggle"], env=en)
        k = until(lambda: kid(p), 2)
        check(k, "switched off and on: tries again"); time.sleep(0.3)
        if addr:
            p.kill(); p.wait()
            check(until(lambda: not running(k), 1), "tray killed: the engine goes too")
        else:
            names = subprocess.run(["busctl", "--address=" + en["DBUS_SESSION_BUS_ADDRESS"], "get-property", "io.github.sidlikesgrapess.CursorMotionBlur.Tray",
                                    "/StatusNotifierItem", "org.kde.StatusNotifierItem", "ToolTip"], env=en, capture_output=True, text=True).stdout
            check("- on" in names, "the tray icon answers: " + names.strip()[-60:])
            os.kill(k, signal.SIGSTOP); t = time.time(); p.terminate(); p.wait(5)
            check(not running(k) and time.time() - t < 2, f"Exit with a frozen engine: both gone after {time.time() - t:.1f} s")
            bus.terminate()
    os.remove(os.path.join(d, "cursormotionblur-engine"))
    p = subprocess.Popen([exe], env=dict(env, DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent"), stderr=log); time.sleep(1.5)
    log.seek(0)
    check(p.poll() is None and log.read().count("is missing") == 1, "engine missing: said once, no loop"); p.terminate(); p.wait(3)


def lost(e, env):   # a stand-in engine that says the desktop is gone: at once, but the 5th time only after it has worked for a while
    d = os.path.join(e.dir, "bin"); os.makedirs(d); count = os.path.join(e.dir, "count")
    shutil.copy(os.path.join(ROOT, "build", "cursormotionblur"), d)
    with open(os.path.join(d, "cursormotionblur-engine"), "w") as f:
        f.write(f'#!/bin/sh\necho >> {count}\n[ $(wc -l < {count}) = 5 ] && sleep 10.5\nexit 75\n')
    os.chmod(os.path.join(d, "cursormotionblur-engine"), 0o755)
    p = subprocess.Popen([os.path.join(d, "cursormotionblur")], env=dict(env, DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent"), stderr=subprocess.DEVNULL)
    t = time.time(); runs = lambda: os.path.getsize(count) if os.path.exists(count) else 0
    until(lambda: runs() >= 7 or p.poll() is not None, 35)
    check(runs() >= 7 and p.poll() is None, f"the desktop was gone 4 times, then it worked: the count starts again ({runs()} runs)")
    until(lambda: p.poll() is not None, 15)
    check(p.returncode == 0 and runs() == 10, f"gone 6 times in a row: the tray leaves ({p.poll()}, {runs()} runs, {time.time() - t:.0f} s)")
    if p.poll() is None:
        p.terminate(); p.wait(3)


def kills(e, env):
    fds = lambda: len(os.listdir(f"/proc/{e.pid}/fd"))
    mem = lambda: int(open(f"/proc/{e.pid}/status").read().split("VmRSS:")[1].split()[0]) // 1024
    m = subprocess.Popen([os.path.join(HERE, "vpointer"), "960", "540", "300", "4500", "60"], env=env, stdout=subprocess.DEVNULL)
    r = random.Random(1); had = 0; f0 = m0 = 0
    for i in range(200):
        p = subprocess.Popen([os.path.join(ROOT, "build", "engine-fake")], env=env)
        time.sleep(r.uniform(0, 0.25))
        if i % 10 == 0:
            had += e.surfaces() > 0
        p.send_signal(r.choice([signal.SIGKILL, signal.SIGKILL, signal.SIGTERM])); p.wait(2)
        if i == 20:
            time.sleep(0.1); f0, m0 = fds(), mem()
        if not e.alive():
            break
    time.sleep(0.2)
    check(e.alive(), f"the desktop survives 200 dying engines (surface up in {had} of 20 looks)")
    check(e.surfaces() == 0, "no surface left")
    check(fds() <= f0 + 2, f"no descriptors left in the desktop ({f0} -> {fds()})")
    check(mem() < m0 + 40, f"no memory left in the desktop ({m0} -> {mem()} MB)")
    m.kill(); m.wait()


def hidden_for(log):   # ms, of each time the cursor was hidden
    t = [l.split("@") for l in open(log).read().split()] if os.path.exists(log) else []
    return [int(b[1]) - int(a[1]) for a, b in zip(t, t[1:]) if a[0] == "1"] + ([99999] if t and t[-1][0] == "1" else [])


def is_locked(e):
    if e.desktop == "kde":
        return e.dbus("org.freedesktop.ScreenSaver", "/ScreenSaver", "org.freedesktop.ScreenSaver", "GetActive")
    if e.desktop == "hyprland":
        return "true" in e.hypr("-j", "locked")
    return open(e.shot(os.path.join(e.dir, "lock.ppm")), "rb").read()[-3:] == b"\x20\x20\x20"   # the lock screen's colour


def lock(e, env):
    for before in ((True,) if e.desktop == "kde" else (False, True)):   # the blur was last shown before locking: its surface is still there
        log = os.path.join(e.dir, f"hide{before}.log")
        en = dict(env, CMB_FAKE_LOG=log)
        p = subprocess.Popen([os.path.join(ROOT, "build", "engine-fake")], env=en); time.sleep(0.3)
        move = lambda secs: subprocess.run([os.path.join(HERE, "vpointer"), "960", "540", "300", "4500", str(secs)], env=en, stdout=subprocess.DEVNULL)
        if before:
            move(0.5); time.sleep(0.1)
            check(len(hidden_for(log)) >= 1, "not locked: hidden"); os.remove(log)
        if e.desktop == "kde":   # its own lock screen, which can't be opened again from here
            e.dbus("org.freedesktop.ScreenSaver", "/ScreenSaver", "org.freedesktop.ScreenSaver", "Lock")
        l = e.desktop != "kde" and subprocess.Popen([os.path.join(HERE, "locker"), e.display], env=en, stdout=subprocess.DEVNULL)
        up = until(lambda: is_locked(e), 5); time.sleep(0.3)
        move(2)
        check(up and not hidden_for(log), f"locked{' right after a flick' if before else ''}: never hidden {hidden_for(log)}")
        check(p.poll() is None and e.alive(), "engine and desktop fine")
        if not l:
            p.terminate(); p.wait(2)
            en["DBUS_SESSION_BUS_ADDRESS"] = "unix:path=/nonexistent"
            p = subprocess.Popen([os.path.join(ROOT, "build", "engine-fake")], env=en); time.sleep(0.3); move(2)
            check(is_locked(e) and not hidden_for(log), "and if the locker can't be asked: neither"); p.terminate(); p.wait(2); return
        l.send_signal(signal.SIGUSR1)   # unlock
        if not until(lambda: not is_locked(e), 3):
            print("can't unlock"); l.kill(); p.terminate(); return
        time.sleep(0.6); move(1)
        check(hidden_for(log), "unlocked: hidden again"); p.terminate(); p.wait(2)


def without_blur(log):   # times the cursor was hidden and the desktop had not taken a frame of the blur yet, or no longer had one; and times hidden at all
    clear = blur = None; asked, waiting = set(), set(); picture = up = taken = hidden = False; bad = n = 0
    for l in open(log):
        new = lambda what: (lambda m: m and m[1])(re.search(what, l))
        if x := new(r"create_buffer\(new id wl_buffer#(\d+), 0, 1, 1, 4, "): clear = x
        elif x := new(r"get_subsurface\(new id wl_subsurface#\d+, wl_surface#(\d+), "): blur, up = x, False; asked.clear()
        elif x := new(rf"-> wl_surface#{blur}\.frame\(new id wl_callback#(\d+)"): asked.add(x)
        elif x := new(rf"-> wl_surface#{blur}\.attach\(wl_buffer#(\d+)"): picture = x != clear
        elif new(rf"-> wl_surface#({blur})\.(?:commit|destroy)\("):
            if not picture or "destroy" in l:
                up = taken = False; waiting.clear(); bad += hidden
            else:
                up = True; waiting |= asked
            asked.clear()
        elif x := new(r"wl_callback#(\d+)\.done\("): taken |= up and x in waiting; waiting.discard(x)
        elif re.match(r"[01]@", l): hidden = l[0] == "1"; n += hidden; bad += hidden and not taken
    return bad, n


def flick(e, env):
    log = os.path.join(e.dir, "hide.log")
    env = dict(env, CMB_FAKE_LOG=log)
    p = subprocess.Popen([os.path.join(ROOT, "build", "engine-fake")], env=env); time.sleep(0.4)
    for pause, name in ((2.4, "after a pause"), (0.3, "soon after another")):
        for secs in (0.04, 0.06, 0.12):
            hid = []; start = []
            for i in range(6):
                time.sleep(pause)
                if os.path.exists(log): os.remove(log)
                t = time.monotonic() * 1000
                subprocess.run([os.path.join(HERE, "vpointer"), "960", "540", "300", "4500", str(secs)], env=env, stdout=subprocess.DEVNULL); time.sleep(0.15)
                h = hidden_for(log)
                if h:
                    hid += h; start.append(int(open(log).readline().split("@")[1]) - t)
            print(f"     {secs * 1000:.0f} ms flick {name}: hidden {len(start)} of 6, after {sum(start) / max(1, len(start)):.0f} ms, for {sum(hid) / max(1, len(hid)):.0f} ms")
            enough = secs >= (0.12 if e.desktop == "cosmic" else 0.06)   # nested, COSMIC's frames take twice as long to be confirmed
            check(not enough or len(start) == 6, "every one hides the cursor" if enough else "(too short to count on)")
    p.terminate(); p.wait(2)

    both = os.path.join(e.dir, "both.log")   # what the engine says to the desktop and when it hides the cursor, in one file
    p = subprocess.Popen([os.path.join(ROOT, "build", "engine-fake")], env=dict(env, CMB_FAKE_LOG=both, WAYLAND_DEBUG="1"), stderr=open(both, "a")); time.sleep(0.4)
    move = lambda speed, secs: subprocess.run([os.path.join(HERE, "vpointer"), "960", "540", "300", str(speed), str(secs)], env=env, stdout=subprocess.DEVNULL)
    for pause in [2.4] * 3 + [0.3] * 12 + [0.05] * 6:   # a new surface each time; the same one; the blur of the last one just gone
        time.sleep(pause); move(4500, 0.12)
    time.sleep(0.3); bad, n = without_blur(both)
    check(n >= 15 and not bad, f"never hidden before the blur is on screen ({bad} of {n} times)")
    e.write_settings({"TrailOpacity": 1}); time.sleep(0.2); move(3000, 0.5); time.sleep(0.2); more = without_blur(both)[1] - n
    check(not more, f"a blur too faint to draw anything: the cursor stays ({more} times hidden)")
    move(4500, 2); time.sleep(0.2); more = without_blur(both)[1] - n - more   # here only some frames have something to draw
    check(more <= 1, f"almost too faint: it does not blink ({more} times hidden)"); e.write_settings({})
    p.terminate(); p.wait(2)


if __name__ == "__main__":
    with Env(scale=1, width=1920, height=1080) as e:
        env = dict(e.env(), CMB_FAKE_OUTPUT="WAYLAND-1", CMB_EXTENT="1920x1080")
        {"tray": tray, "lost": lost, "kills": kills, "lock": lock, "flick": flick}[sys.argv[1]](e, env)
    print(f"{fails} failures" if fails else "all good")
    sys.exit(fails != 0)
