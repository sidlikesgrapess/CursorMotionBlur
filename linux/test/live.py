# Runs the engine against a hidden Hyprland (nothing shows on the real screen), with cursor_fake.c in place of the real cursor:
#   python3 live.py [scale]
import json, os, signal, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from env import Env, HERE, ROOT, red, ticks

W, H = 1920, 1080
scale = float(sys.argv[1]) if len(sys.argv) > 1 else 1
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print(("ok   " if ok else "FAIL ") + what, flush=True)


with Env(scale=scale, width=W, height=H) as e:
    LW, LH = int(W / scale), int(H / scale)
    log = os.path.join(e.dir, "hide.log")
    env = dict(e.env(), CMB_FAKE_OUTPUT="WAYLAND-1", CMB_FAKE_LOG=log, CMB_FAKE_SCALE=str(scale), CMB_EXTENT=f"{LW}x{LH}")
    errs = open(os.path.join(e.dir, "engine.log"), "w")
    start = lambda: subprocess.Popen([os.environ.get("CMB_ENGINE") or os.path.join(ROOT, "build", "engine-fake")], env=env, stderr=errs)
    def move(speed, secs):
        time.sleep(0.06)   # the last movement is over: a jump soon after it would be a part of it
        subprocess.run([os.path.join(HERE, "vpointer"), "--to", str(LW // 2 + LH // 3), str(LH // 2)], env=env, stdout=subprocess.DEVNULL); time.sleep(0.15)   # no jump at the start
        return subprocess.Popen([os.path.join(HERE, "vpointer"), str(LW // 2), str(LH // 2), str(LH // 3), str(speed / scale), str(secs)], env=env, stdout=subprocess.DEVNULL)
    layers = lambda: e.hypr("-j", "layers").count('"cursormotionblur"')
    hides = lambda: [l.split('@')[0] for l in open(log).read().split()] if os.path.exists(log) else []

    p = start(); time.sleep(0.5)
    check(p.poll() is None and layers() == 0, "started, nothing on screen")
    a = ticks(p.pid); time.sleep(2); b = ticks(p.pid)
    check(a == b, f"asleep at rest ({b[0] - a[0]} ticks, {b[1] - a[1]} wakeups in 2 s)")

    m = move(600, 1); time.sleep(0.6)
    check(red(e)[0] == 0 and not hides(), "slow movement: no blur"); m.wait()
    m = move(4500, 2); time.sleep(0.7)
    n, box = red(e, "trail.ppm")
    check(n > 300, f"fast movement: blur ({n} samples, box {box})")
    check(hides() == ["1"], f"fast movement: cursor hidden {hides()}")
    m.wait(); time.sleep(0.15)
    check(red(e)[0] == 0 and hides() == ["1", "0"], f"stopped: blur gone, cursor back {hides()}")
    check(layers() == 1, "surface kept for the next one"); time.sleep(2.2)
    check(layers() == 0, "and taken away after 2 s")

    m = move(4500, 1.5); time.sleep(0.6); had = red(e)[0]
    p.send_signal(signal.SIGKILL); p.wait(); time.sleep(0.05)
    check(had and red(e)[0] == 0 and e.alive(), "killed while drawing: blur gone at once"); m.wait()

    p = start(); time.sleep(0.4); m = move(4500, 2.5); time.sleep(0.7); had = red(e)[0]
    p.send_signal(signal.SIGSTOP); t = time.time(); p.wait(3); t = time.time() - t; time.sleep(0.05)
    check(had and p.returncode == -9 and red(e)[0] == 0 and e.alive(), f"frozen while drawing: killed and gone after {t:.2f} s"); m.wait()

    p = start(); time.sleep(0.4); m = move(4500, 3); time.sleep(0.6); had = red(e)[0]
    e.write_settings({"Enabled": "False"}); time.sleep(0.2)
    check(had and red(e)[0] == 0 and layers() == 0, "switched off while drawing")
    e.write_settings({"HideWhenFast": "False"}); n0 = len(hides()); time.sleep(0.5)
    check(red(e)[0] > 300 and len(hides()) == n0, "switched on again, without hiding the cursor"); m.wait()

    # the edge of the screen, and focus jumps
    e.write_settings({}); time.sleep(0.2)
    m = subprocess.Popen([os.path.join(HERE, "vpointer"), str(LW - 5), str(LH - 5), str(LH // 3), str(4500 / scale), "1.5"], env=env, stdout=subprocess.DEVNULL)
    time.sleep(0.2); worst = max(red(e)[0] for _ in range(4))
    check(p.poll() is None and worst > 0, f"blur at the edge of the screen ({worst})"); m.wait(); time.sleep(0.3)
    n0 = len(hides()); most = 0
    for i in range(6):
        subprocess.run([os.path.join(HERE, "vpointer"), "--to", str(100 + (i % 2) * (LW - 300)), str(200 + 60 * i)], env=env, stdout=subprocess.DEVNULL)
        most = max(most, red(e)[0]); time.sleep(0.3)
    check(most == 0 and len(hides()) == n0, f"the desktop moves the pointer: nothing drawn ({most})")

    for i in range(3):
        e.hypr("reload"); time.sleep(0.05)
    m = move(4500, 1); time.sleep(0.6)
    check(red(e)[0] > 300, "still works after the config is reloaded"); m.wait()
    if os.environ.get("CMB_SHOT"):
        import shutil; shutil.copy(os.path.join(e.dir, "trail.ppm"), os.environ["CMB_SHOT"])
    e.ended = True
    e.hyprland.kill(); e.hyprland.wait()
    try:
        p.wait(2)
    except subprocess.TimeoutExpired:
        pass
    check(p.returncode in (75, -9), f"desktop gone: the engine ends ({p.returncode})")
    print(open(os.path.join(e.dir, "engine.log")).read(), end="")
print(f"{fails} failures" if fails else "all good")
sys.exit(fails != 0)
