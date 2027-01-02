#!/usr/bin/env python3
# Does the extension draw what the engine and the Windows blend draw? For each case a pointer path is played into a throwaway GNOME
# Shell with the frames in the test's hands (env.py: cmb.drive), the screen is captured, and drawn.c renders the same path with the
# same cursor picture and compares.
# Prints one line per case and a summary; exits 1 if a case is off by more.
#
#   python3 -I visual.py [--scale 2] [--client | --themes]
#     --client   the cursor pictures come from an app (linux/test/cursorclient: wl_pointer.set_cursor, fullscreen so it is the
#                whole frame); one picture is swapped for another between cases
import json, math, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from env import Env, HERE

SCALE = float(sys.argv[sys.argv.index("--scale") + 1]) if "--scale" in sys.argv else 1
CLIENT = "--client" in sys.argv
OUT = os.path.join(HERE, "out", f"visual-x{SCALE:g}" + ("-client" if CLIENT else "-themes" if "--themes" in sys.argv else ""))
os.makedirs(OUT, exist_ok=True)
DRAWN = os.path.join(os.path.dirname(HERE), "build", "drawn")   # `make build/drawn` makes it
GRAY = (0x80, 0x80, 0x80)
MEAN, MOST = 3, 12   # the differences allowed from the Windows blend, over the pixels of the trail, of 255

# name, settings, logical start, logical step per report, reports, ms between reports, ms after the last report
CASES = [
    ("fast-right-hidden", {}, (300, 400), (30, 0), 12, 8, 5),
    ("fast-diagonal-hidden", {}, (300, 300), (20, 14), 12, 8, 3),
    ("fast-right-shown", {"HideWhenFast": "False"}, (300, 400), (30, 0), 12, 8, 5),
    ("medium-shown", {}, (300, 400), (12, 3), 15, 8, 4),
    ("slow-no-blur", {}, (300, 400), (2, 1), 20, 8, 4),
    ("fading-after-stop", {"HideWhenFast": "False"}, (300, 400), (25, 5), 12, 8, 18),
    ("opacity100-trail150", {"TrailOpacity": 100, "TrailMs": 150, "HideWhenFast": "False"}, (200, 300), (18, 9), 25, 8, 6),
    ("opacity20-trail10", {"TrailOpacity": 20, "TrailMs": 10, "HideWhenFast": "False"}, (300, 400), (30, 0), 10, 8, 2),
    ("min-speed-0", {"DrawSpeedCm": 0, "HideWhenFast": "False"}, (300, 400), (3, 2), 20, 8, 4),
    ("1000hz-mouse", {"HideWhenFast": "False"}, (300, 400), (4, 2), 60, 1, 2),
    ("whole-steps-at-125", {}, (320, 400), (28, 8), 12, 8, 5),   # at 1.25 only steps of 4 end on whole pixels
    ("whole-steps-shown", {"HideWhenFast": "False"}, (320, 400), (28, -8), 12, 8, 5, "POINTER"),
    ("text-cursor", {"HideWhenFast": "False"}, (300, 400), (30, 6), 12, 8, 5, "TEXT"),
    ("hand-cursor", {"HideWhenFast": "False"}, (700, 400), (-30, 10), 12, 8, 5, "POINTER"),
]
NOPAUSE = {"PauseInFullscreen": "False"}   # the app is fullscreen
CLIENT_CASES = [
    ("app-gradient-fast", {"HideWhenFast": "False", **NOPAUSE}, (300, 400), (30, 6), 12, 8, 5, "app0"),
    ("app-ring-fast", {"HideWhenFast": "False", **NOPAUSE}, (300, 400), (30, 6), 12, 8, 5, "app1"),
    ("app-gradient-again", {"TrailOpacity": 100, "TrailMs": 150, "HideWhenFast": "False", **NOPAUSE}, (200, 300), (18, 9), 25, 8, 6, "app0"),
    ("app-steps-at-125", {"HideWhenFast": "False", **NOPAUSE}, (320, 400), (28, 8), 12, 8, 5, "app0"),
    ("app-ring-steps-at-125", NOPAUSE, (320, 400), (28, 8), 12, 8, 5, "app1"),
    ("app-ring-hidden", NOPAUSE, (300, 300), (20, 14), 12, 8, 3, "app1"),
    ("app-ring-slow", {"DrawSpeedCm": 0, "HideWhenFast": "False", **NOPAUSE}, (300, 400), (3, 2), 20, 8, 4, "app1"),
]

SETUP = """(() => {
    const {Clutter} = imports.gi;
    Main.messageTray.getSources().forEach(s => s.destroy());
    cmb.bg = new Clutter.Actor({width: global.stage.width, height: global.stage.height, reactive: true});
    cmb.bg.set_background_color(cmb.color(128, 128, 128));
    Main.uiGroup.add_child(cmb.bg);
    cmb.drive();
    return true;
})()"""


def bg(e, rgb):
    if CLIENT:
        e.cc("bg %d %d %d" % rgb)
    else:
        e.eval("cmb.bg.set_background_color(cmb.color(%d, %d, %d)); true" % rgb)
    time.sleep(0.15)


def play(e, steps):
    e.eval(f"(async () => {{ for (const s of {json.dumps(steps)}) await cmb.step(...s); return true; }})()")


def set_shape(e, shape):
    if shape.startswith("app"):
        e.cc("cursor " + shape[3:])
    else:
        e.eval(f"cmb.shape(cmb.bg, '{shape}'); true")
    time.sleep(0.1)


def to_ppm(png):
    ppm = png[:-4] + ".ppm"
    subprocess.run(["magick", png, "-alpha", "off", ppm], check=True)
    os.remove(png)
    return ppm


def read_ppm(path):
    data = open(path, "rb").read()
    parts = data.split(maxsplit=4)
    return int(parts[1]), int(parts[2]), parts[4]


def crop_ppm(src, dst, x0, y0, w, h):
    W, H, px = read_ppm(src)
    rows = [px[((y0 + y) * W + x0) * 3:((y0 + y) * W + x0 + w) * 3] for y in range(h)]
    with open(dst, "wb") as f:
        f.write(b"P6\n%d %d\n255\n" % (w, h) + b"".join(rows))
    return dst


def sprite(e, shape, clock):
    set_shape(e, shape)
    e.eval("cmb.fresh(); true")
    play(e, [[clock, 701, 500], [clock + 1000, 700, 500]])
    time.sleep(0.2)
    w, h, hx, hy = e.state()["cursor"]
    px, py = round(700 * SCALE), round(500 * SCALE)
    x0, y0 = math.floor(px - hx), math.floor(py - hy)   # mutter puts the cursor's corner on the pixel at or before
    files = []
    for name, rgb in (("black", (0, 0, 0)), ("white", (255, 255, 255))):
        bg(e, rgb)
        full = to_ppm(e.shot(os.path.join(OUT, f"sprite-{shape}-{name}-full.png"), cursor=True))
        files.append(crop_ppm(full, os.path.join(OUT, f"sprite-{shape}-{name}.ppm"), x0, y0, w, h))
        os.remove(full)
    bg(e, GRAY)
    return files, (w, h, hx, hy)


def fits(e, shape, x, y):
    """The largest difference between the real cursor and one full copy drawn by the extension in its place."""
    set_shape(e, shape)
    play(e, [[1000, x, y]])
    time.sleep(0.2)
    real = to_ppm(e.shot(os.path.join(OUT, f"real-{shape}.png"), cursor=True))
    e.eval(f"cmb.stamp({x}, {y})")
    time.sleep(0.2)
    ours = to_ppm(e.shot(os.path.join(OUT, f"stamp-{shape}.png"), cursor=True))
    e.eval("cmb.unstamp()")
    a, b = read_ppm(real)[2], read_ppm(ours)[2]
    return max(abs(p - q) for p, q in zip(a, b)) if a != b else 0


def themes():
    """Other cursor themes and sizes: scalable ones, and one with fixed sizes, some of them not the wanted one."""
    bad = 0
    for theme, size in (("Adwaita", 32), ("Adwaita", 48), ("breeze_cursors", 24), ("AdwaitaLegacy", 24), ("AdwaitaLegacy", 32), ("AdwaitaLegacy", 64)):
        with Env(scale=SCALE, theme=theme, cursor=size) as e:
            e.eval(SETUP)
            off = [fits(e, shape, 700, 500) for shape in ("DEFAULT", "TEXT", "POINTER")]
            bad += max(off) > 2
            print(f"{'ok ' if max(off) <= 2 else 'BAD'} {theme} {size}: one full copy is the real cursor, off by at most {max(off)}")
    sys.exit(1 if bad else 0)


def main():
    results, bad = [], 0
    cases = [c for c in (CLIENT_CASES if CLIENT else CASES) if all(float(v * SCALE).is_integer() for v in (*c[2], *c[3]))]
    with Env(scale=SCALE) as e:
        e.eval(SETUP)
        if CLIENT:
            e.eval("cmb.bg.destroy(); true")
            e.client()
            e.cc("fullscreen 1")
            time.sleep(0.5)
        state = e.ext_state()
        print("extension:", state)
        if state[0] != 1:
            sys.exit(2)
        for shape in ("app0", "app1") if CLIENT else ("DEFAULT", "TEXT", "POINTER"):
            off = [fits(e, shape, x, y) for x, y in ((700, 500), (701, 503))]
            bad += max(off) > 2
            print(f"{'ok ' if max(off) <= 2 else 'BAD'} one full copy is the real {shape} cursor: off by at most {max(off)}")
        clock = 10000
        sprites = {}
        for case in cases:
            name, settings, (x0, y0), (dx, dy), n, dt, after = case[:7]
            shape = case[7] if len(case) > 7 else "DEFAULT"
            if shape not in sprites:
                clock += 10000
                sprites[shape] = sprite(e, shape, clock)
            (black, white), (w, h, hx, hy) = sprites[shape]
            set_shape(e, shape)
            e.write_settings(settings)
            time.sleep(0.2)
            clock += 10000
            tWarp, tStart = clock, clock + 1000
            T = tStart + n * dt + after
            e.eval("cmb.fresh(); true")
            steps = [[tWarp, x0, y0]] + [[tStart + i * dt, x0 + i * dx, y0 + i * dy] for i in range(1, n + 1)] + [[T]]
            play(e, steps)
            time.sleep(0.3)
            st = e.state()
            shot = to_ppm(e.shot(os.path.join(OUT, f"{name}.png"), cursor=True))
            s = {"TrailOpacity": 50, "DrawSpeedCm": 29, "TrailMs": 25, "HideWhenFast": "True", "HideSpeedCm": 30}
            s.update(settings)
            path = [f"{t},{round(x * SCALE)},{round(y * SCALE)}" for t, x, y in steps[:-1] + [[T, *steps[-2][1:]]]]
            got = subprocess.run([DRAWN, black, white, str(st["size"]), str(math.ceil(hx)), str(math.ceil(hy)), shot, os.path.join(OUT, f"{name}.expected.ppm"),
                                  str(GRAY[0]), str(st["pxPerCm"]), str(st["w"]), str(st["h"]), str(s["TrailOpacity"]), str(s["DrawSpeedCm"]), str(s["TrailMs"]),
                                  str(int(s["HideWhenFast"] == "True")), str(s["HideSpeedCm"]), *path], capture_output=True, text=True)
            if got.returncode:
                print("BAD", name, "drawn failed:", got.stderr)
                bad += 1
                continue
            r = json.loads(got.stdout)
            ok = r["win"][0] <= MEAN and r["win"][1] <= MOST and r["hidden"] == int(st["hidden"]) and r["copies"] == st["copies"]
            bad += not ok
            results.append(dict(r, name=name, ok=ok, extension=st))
            print(f"{'ok ' if ok else 'BAD'} {name:24s} copies {st['copies']:3d} ({r['copies']:3d})  hidden {int(st['hidden'])} ({r['hidden']})  {r['touched']:6d} px changed by {r['change']:5.1f}"
                  f"   off by {r['win'][0]}, at most {r['win'][1]:g}  (no rounding: {r['ideal'][0]}, {r['ideal'][1]:g})")
        print("shell still running:", e.alive())
    json.dump(results, open(os.path.join(OUT, "results.json"), "w"), indent=1)
    print(f"{bad} bad" if bad else f"all {len(cases)} cases match")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    themes() if "--themes" in sys.argv else main()
