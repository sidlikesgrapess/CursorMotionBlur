# The engine on Sway itself (headless, nothing shows on the real screen), with cursor_fake.c in place of the real cursor:
#   python3 sway.py look [scale]     blur, fullscreen, clicks, dying, cost
#   python3 sway.py outputs          two outputs, one of them unplugged while the blur is on it
#   python3 sway.py density          two outputs with different scales: the same hand speed hides the cursor
#   python3 sway.py video            at rest on an older desktop while a video plays
#   python3 sway.py lock|flick|kills as in failures.py
#   python3 sway.py again kde|cosmic the desktop crashes and comes back
# With "kde" or "cosmic" as the last word the same on KWin or cosmic-comp (see env.py).
import json, math, os, re, signal, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import failures
import env as environment
from env import Env, HERE, ROOT, ticks
from failures import check, until

W, H = 1920, 1080
desktop = sys.argv.pop() if sys.argv[-1] in ("kde", "cosmic") else "sway"
what = sys.argv[1] if len(sys.argv) > 1 else "look"
scale = float(sys.argv[2]) if len(sys.argv) > 2 else 1
name = {"sway": "HEADLESS-1 HEADLESS-2", "kde": "Virtual-0 Virtual-1", "cosmic": "WINIT-0"}[desktop].split()
LW, LH = int(W / scale), int(H / scale)
ENGINE = os.path.join(ROOT, "build", "engine-fake")


def red(e):   # nested, COSMIC paints the pointer into its picture, which is red over the test window: that alone is no blur
    n, b = environment.red(e)
    return (0, b) if desktop == "cosmic" and n and b[2] - b[0] <= 40 and b[3] - b[1] <= 40 else (n, b)


def setup(e):
    n = e.outputs
    more = {"LD_PRELOAD": os.path.join(HERE, "upright.so")} if desktop == "cosmic" else {}
    return dict(e.env(), **more, CMB_FAKE_POS=os.path.join(e.dir, "pos"), CMB_FAKE_LOG=os.path.join(e.dir, "hide.log"), CMB_EXTENT=f"{LW * n}x{LH}",
                CMB_FAKE_OUTPUTS="".join(f"{name[i]} {LW * i} 0 {W} {H} {scale};" for i in range(n)))


def mover(env):   # all in logical px, but the speed in real ones
    def go(speed, secs, cx=LW // 2, cy=LH // 2, r=LH // 3):
        time.sleep(0.06)   # the last movement is over: a jump soon after it would be a part of it
        subprocess.run([os.path.join(HERE, "vpointer"), "--to", str(int(cx + r)), str(cy)], env=env); time.sleep(0.15)   # no jump at the start
        return subprocess.Popen([os.path.join(HERE, "vpointer"), str(cx), str(cy), str(r), str(speed / scale), str(secs)], env=env, stdout=subprocess.DEVNULL)
    return go


def up(debug):   # surfaces of an engine started with WAYLAND_DEBUG=1
    s = open(debug).read()
    return s.count(".get_layer_surface(") - len(re.findall(r" -> zwlr_layer_surface_v1#\d+\.destroy", s))


def off_ring(e, r):   # how far the blur's pixels are from the circle the pointer goes round, at worst: is each picture where it belongs?
    data = open(e.shot(os.path.join(e.dir, "ring.ppm")), "rb").read().split(b"\n", 3)[3]
    far = [0]
    for y in range(0, H, 4):
        a, b = data[y * W * 3:(y + 1) * W * 3:3], data[y * W * 3 + 1:(y + 1) * W * 3:3]
        far += [abs(math.hypot(x - 12 - W / 2, y - 12 - H / 2) - r) for x in range(0, W, 4) if a[x] > b[x] + 8]
    return len(far) - 1, max(far)


def look(e):
    env = setup(e); move = mover(env); log = env["CMB_FAKE_LOG"]
    hides = lambda: [l.split("@")[0] for l in open(log).read().split()] if os.path.exists(log) else []
    errs = open(os.path.join(e.dir, "engine.log"), "w")
    start = lambda: subprocess.Popen([ENGINE], env=env, stderr=errs)
    debug = os.path.join(e.dir, "debug.log")
    p = subprocess.Popen([ENGINE], env=dict(env, WAYLAND_DEBUG="1"), stderr=open(debug, "w")); time.sleep(0.5)
    check(p.poll() is None and up(debug) == 0, "started, nothing on screen")
    a = ticks(p.pid)
    win = subprocess.Popen([os.path.join(HERE, "cursorclient")], env=dict(env, CC_DEBUG="1"), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=open(os.path.join(e.dir, "win.log"), "w"), text=True)
    say = lambda s: (win.stdin.write(s + "\n"), win.stdin.flush(), win.stdout.readline())
    win.stdout.readline(); say("bg 0 0 0"); say("maximize 1"); say("maximize 0"); time.sleep(1.5); b = ticks(p.pid)
    check(a == b, f"asleep at rest while a window opens and changes ({b[0] - a[0]} ticks, {b[1] - a[1]} wakeups in 2 s)")

    m = move(600, 1); time.sleep(0.6)
    check(red(e)[0] == 0 and not hides(), f"slow movement: no blur {hides()}"); m.wait()
    m = move(4500, 2); time.sleep(0.7); n, box = red(e)
    check(n > 300, f"fast movement: blur ({n} samples, box {box})")
    check(hides() == ["1"], f"cursor hidden {open(log).read().split()}"); m.wait(); time.sleep(0.15)
    check(red(e)[0] == 0 and hides() == ["1", "0"], f"stopped: blur gone, cursor back {hides()}")
    subprocess.run([os.path.join(HERE, "vpointer"), "--click", str(LW // 2), str(LH // 2)], env=env); time.sleep(0.1)
    check(up(debug) == 1 and "button 1" in open(os.path.join(e.dir, "win.log")).read(), "a click goes through the surface to the window")
    time.sleep(2.2); check(up(debug) == 0, "surface taken away after 2 s")

    r = 300; m = move(9000, 2.5, r=r / scale); time.sleep(0.5)
    got = []
    while len(got) < 12:
        shot = off_ring(e, r)
        if m.poll() is not None:   # over, as the screenshots take long on a busy computer
            break
        got.append(shot)
    m.wait()
    # a picture in the place of the one before would be over 50 px off; a look 36 ms late cuts 43 px off this circle
    check(len(got) > 3 and all(n > 50 and d < 50 for n, d in got), f"picture and place change together ({[round(d) for n, d in got]} px off)"); time.sleep(0.15)

    say("fullscreen 1"); time.sleep(0.2)
    if desktop == "cosmic":   # it tells up to 0.2 s after being asked, so that the start of the first movement still has its blur
        move(4500, 0.5).wait(); time.sleep(0.3)
    n0 = len(hides()); m = move(4500, 3); time.sleep(0.6)
    check(red(e)[0] == 0 and up(debug) == 0 and len(hides()) == n0, "fullscreen app in front: nothing drawn, no surface")
    say("fullscreen 0"); time.sleep(1.6 if desktop == "cosmic" else 0.8); check(red(e)[0] > 300, "left fullscreen while moving: blur again"); m.wait()
    m = move(4500, 1.5); time.sleep(0.4); say("fullscreen 1"); time.sleep(0.9 if desktop == "cosmic" else 0.7)
    check(red(e)[0] == 0 and up(debug) == 0 and hides()[-1] == "0", "fullscreen while moving: stops"); m.wait()
    e.write_settings({"PauseInFullscreen": "False"}); m = move(4500, 1); time.sleep(0.6)
    check(red(e)[0] > 300, "fullscreen, but not to pause: blur"); m.wait(); e.write_settings({}); say("fullscreen 0"); time.sleep(0.2)

    n0 = os.path.getsize(debug); m = move(4500, 3); m.wait(); p.terminate(); p.wait(2)
    stamp = lambda l: (lambda h, mi, s: int(h) * 3600 + int(mi) * 60 + float(s))(*re.match(r"\[\s*(\d+):(\d+):([\d.]+)\]", l).groups())
    t = sorted(stamp(l) for l in open(debug).read()[n0:].split("\n")[1:] if re.search(r"wl_callback#\d+\.done", l))
    t = [x for x in t if t[-1] - 2.3 < x < t[-1] - 0.3]
    # Without a real screen the engine and the desktop each go by their own timer, and now and then a frame just misses the other's:
    # 52 to 62. Half the rate is what mustn't happen.
    frames = (1 + sum(y - x > 0.004 for x, y in zip(t, t[1:]))) / 2
    p = start(); time.sleep(0.4)
    m = move(4500, 3.4); time.sleep(0.4); a = ticks(p.pid); time.sleep(2.5); b = ticks(p.pid); m.wait()
    rss = [int(l.split()[1]) for l in open(f"/proc/{p.pid}/smaps_rollup") if l.startswith("Pss:")][0]
    p.kill(); p.wait()
    check(frames > 50, f"{frames:.0f} frames/s of 60; {(b[0] - a[0]) / 2.5:.1f}% of a core while drawing, {rss} kB")

    p = start(); time.sleep(0.4); m = move(4500, 1.5); time.sleep(0.6); had = red(e)[0]
    p.kill(); p.wait(); time.sleep(0.05)
    check(had and red(e)[0] == 0 and e.alive(), "killed while drawing: blur gone at once"); m.wait()
    p = start(); time.sleep(0.4); m = move(4500, 2); time.sleep(0.6); had = red(e)[0]
    p.send_signal(signal.SIGSTOP); t = time.time(); p.wait(3); t = time.time() - t; time.sleep(0.05)
    check(had and p.returncode == -9 and red(e)[0] == 0 and e.alive(), f"frozen while drawing: killed and gone after {t:.2f} s"); m.wait()

    p = start(); time.sleep(0.4); m = move(4500, 6, LW - 5, LH - 5); worst = until(lambda: red(e)[0], 5.5)   # a quarter of the way is on the screen
    check(p.poll() is None and worst > 0, f"blur at the edge of the screen ({worst})"); m.terminate(); m.wait()
    win.kill(); win.wait(); m = move(4500, 2); time.sleep(0.5)
    os.kill(e.pid, signal.SIGTERM)   # asked to quit, it takes its sockets with it
    try:
        p.wait(2)
    except subprocess.TimeoutExpired:
        pass
    check(p.returncode == 75, f"desktop gone: the engine ends ({p.returncode})"); m.wait()
    print(open(os.path.join(e.dir, "engine.log")).read(), end="")


def outputs(e):
    env = setup(e); move = mover(env)
    p = subprocess.Popen([ENGINE], env=env); time.sleep(0.4)
    side = lambda: (lambda n, b: "none" if not n else "left" if b[2] < W else "right" if b[0] >= W else "both")(*red(e))
    for k, where in ((0, "left"), (1, "right"), (0, "left")):
        m = move(4500, 1, LW * k + LW // 2); time.sleep(0.6); got = side(); m.wait()
        check(got == where, f"moving on the {where} output: blur there ({got})")
    m = move(6000, 3, LW, r=LH // 3); seen = {side() for _ in range(12)}; m.wait()
    check({"left", "right"} <= seen and p.poll() is None, f"going back and forth between them: {sorted(seen)}")
    if desktop == "kde":
        p.terminate(); p.wait(2); return
    # a fullscreen window on the other output, not in front
    win = [subprocess.Popen([os.path.join(HERE, "cursorclient")], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)]
    e.sway("focus output HEADLESS-1"); win[0].stdout.readline(); win[0].stdin.write("bg 0 0 0\nfullscreen 1\n"); win[0].stdin.flush(); time.sleep(0.3)
    m = move(4500, 1, LW + LW // 2); time.sleep(0.6); a = side(); m.wait()
    e.sway("focus output HEADLESS-2"); m = move(4500, 1, LW + LW // 2); time.sleep(0.6); b = side(); m.wait()
    check((a, b) == ("none", "right"), f"fullscreen on the other output: pauses only while it has the focus ({a}, {b})"); win[0].kill(); win[0].wait()
    for i in range(3):
        m = move(4500, 2, LW + LW // 2); time.sleep(0.6); had = side()
        e.sway("output HEADLESS-2 unplug" if i == 2 else "output HEADLESS-2 disable"); time.sleep(0.4)
        check(had == "right" and p.poll() is None and e.alive(), f"its output goes away while drawing ({'unplugged' if i == 2 else 'switched off'}): fine"); m.wait()
        if i < 2:
            e.sway("output HEADLESS-2 enable"); time.sleep(0.4)
    env["CMB_EXTENT"] = f"{LW}x{LH}"; m = move(4500, 1); time.sleep(0.6)
    check(red(e)[0] > 300, "and the other one still has its blur"); m.wait(); p.terminate(); p.wait(2)


def density(e):   # the same hand speed on both: the second output has scale 2, so the pointer goes twice as many of its pixels
    e.sway("output HEADLESS-2 scale 2")
    env = dict(setup(e), CMB_EXTENT=f"{W + W // 2}x{H}", CMB_FAKE_OUTPUTS=f"{name[0]} 0 0 {W} {H} 1;{name[1]} {W} 0 {W} {H} 2;")
    move = mover(env); log = env["CMB_FAKE_LOG"]; p = subprocess.Popen([ENGINE], env=env); time.sleep(0.5)
    for out, cx in ((0, W // 2), (1, W + W // 4)):
        for speed, hides in ((750, 0), (2000, 1)):   # logical px/s; the limit is about 1140
            if os.path.exists(log): os.remove(log)
            move(speed, 1.2, cx, H // 4, H // 6).wait(); time.sleep(0.2)
            got = failures.hidden_for(log)
            check((len(got) == 1) == hides, f"{name[out]}, {speed} logical px/s: {'hidden' if got else 'not hidden'} {got}")
    p.terminate(); p.wait(2)


def video(e):   # an older desktop, where nobody is told of rest while an app keeps the screen on
    env = setup(e); move = mover(env); debug = os.path.join(e.dir, "debug.log")
    e.sway('for_window [app_id=".*"] inhibit_idle open')
    win = subprocess.Popen([os.path.join(HERE, "cursorclient")], env=env, stdout=subprocess.PIPE, stdin=subprocess.PIPE, text=True); win.stdout.readline()
    p = subprocess.Popen([ENGINE], env=dict(env, WAYLAND_DEBUG="1", LD_PRELOAD=os.path.join(HERE, "idlev1.so")), stderr=open(debug, "w")); time.sleep(0.4)
    m = move(4500, 1); time.sleep(0.6); n = red(e)[0]; m.wait()
    check("get_idle_notification(" in open(debug).read() and n > 300, "idle-notify version 1: blur")
    time.sleep(2.5); a = ticks(p.pid); time.sleep(4); b = ticks(p.pid)
    check(b[1] - a[1] < 4 * 30, f"at rest: {(b[1] - a[1]) / 4:.0f} wakeups/s, {(b[0] - a[0]) / 4:.1f}% of a core")
    check(up(debug) == 0, "and the surface is gone")
    m = move(4500, 1); time.sleep(0.6); check(red(e)[0] > 300, "moving again: blur"); m.wait()
    p.terminate(); p.wait(2); win.kill(); win.wait()


def again(e):   # KDE and COSMIC come back after a crash; the tray starts the engine again after 75
    env = setup(e); move = mover(env); p = subprocess.Popen([ENGINE], env=env)
    m = move(4500, 2); time.sleep(0.5); had = red(e)[0]
    os.kill(e.pid, signal.SIGKILL); m.wait(); p.wait(2); e.box.wait(5)
    check(had and p.returncode == 75, f"desktop killed: the engine ends ({p.returncode})")
    e.restart(); p = subprocess.Popen([ENGINE], env=env); time.sleep(0.3); m = move(4500, 1); time.sleep(0.6)
    check(red(e)[0] > 300 and p.poll() is None, "it is back: so is the blur"); m.wait(); p.terminate(); p.wait(2)


if __name__ == "__main__":
    with Env(desktop=desktop, scale=scale, width=W, height=H, outputs=2 if what in ("outputs", "density") else 1) as e:
        globals()[what](e) if what in ("look", "outputs", "density", "video", "again") else getattr(failures, what)(e, setup(e))
    print(f"{failures.fails} failures" if failures.fails else "all good")
    sys.exit(failures.fails != 0)
