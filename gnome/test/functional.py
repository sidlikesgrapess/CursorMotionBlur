#!/usr/bin/env python3
# Behaviour checks in a throwaway GNOME Shell (env.py): drawing and hiding with the real clock, the settings file, the
# hotkey, fullscreen, the top bar menu, an error, the settings window, the lock screen, two monitors, turning the extension off and on
# mid-trail many times, and a random fuzz. Prints one line per check; exits 1 if any fails. Fails too if the shell logs a
# JavaScript error from the extension.
#
#   python3 -I functional.py [--seed N] [--fuzz-secs S]
import json, os, random, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from env import Env, UUID

opts = dict(a[2:].split("=", 1) for a in sys.argv[1:] if a.startswith("--") and "=" in a)
SEED = int(opts.get("seed", 1))
FUZZ_SECS = float(opts.get("fuzz-secs", 60))
NOTES = "Main.messageTray.getSources().flatMap(s => s.notifications.map(n => n.title + ': ' + n.body)).join(' | ')"
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'ok ' if ok else 'BAD'} {name}" + (f"  ({detail})" if detail else ""))


def circle(e, pxs, secs, cx=700, cy=500):
    """(reports with the trail up, with the cursor hidden, all)"""
    return e.eval(f"cmb.circle({secs}, {pxs}, {cx}, {cy})", timeout=int(secs) + 30)


def keys(e, *names, hold=0):
    e.eval(f"cmb.keys({json.dumps(list(names))}, {hold})")


def settled(e, want, timeout=2.0):
    """Waits until the extension has the settings file's values in want."""
    end = time.time() + timeout
    while time.time() < end:
        s = e.state()["settings"]
        if all(s[k] == v for k, v in want.items()):
            return True
        time.sleep(0.05)
    return False


def js_errors(e):
    log = open(e.log, errors="replace").read()
    return [l for l in log.splitlines() if ("JS ERROR" in l or "JS WARNING" in l) and (UUID in l or "cursormotionblur" in l.lower()) and "cmb-test" not in l]


def main():
    random.seed(SEED)
    with Env() as e:
        check("extension active", e.ext_state() == [1, ""], str(e.ext_state()))
        px_per_cm = e.state()["pxPerCm"]

        # ---- drawing and hiding, real clock ----
        d, h, n = circle(e, 60 * px_per_cm, 1.5)
        check("fast circles draw the blur", d > n * 0.6, f"{d}/{n} reports with the trail up")
        check("fast circles hide the real cursor", h > n * 0.5, f"{h}/{n}")
        time.sleep(0.1)
        st = e.state()
        check("stopping brings the cursor back", not st["hidden"] and e.pointer_shown())
        time.sleep(0.2)
        st = e.state()
        check("the trail goes away and the frames stop", not st["shown"] and not st["playing"], f"shown {st['shown']} playing {st['playing']}")
        d, h, n = circle(e, 5 * px_per_cm, 1.0)
        check("slow circles: no blur, cursor shown", d == 0 and h == 0, f"drawing {d}, hidden {h} of {n}")

        check("the trail is drawn on its canvas", e.ext("!x._content.plain"))

        # ---- at rest ----
        time.sleep(0.3)
        e.eval("""(() => { const {x} = cmb, p = Object.getPrototypeOf(x); cmb.calls = 0;
            for (const k of Object.getOwnPropertyNames(p).filter(k => k !== 'constructor')) { const f = x[k]; x[k] = function (...a) { cmb.calls++; return f.apply(this, a); }; }
            return true; })()""")
        time.sleep(5)
        check("at rest: nothing in the extension runs", e.eval("cmb.calls") == 0, f"{e.eval('cmb.calls')} calls in 5 s")
        e.write_settings({"Enabled": "False"})
        time.sleep(0.4)
        e.eval("cmb.calls = 0")
        circle(e, 60 * px_per_cm, 1.0)
        check("switched off: nothing runs while the mouse moves", e.eval("cmb.calls") == 0, f"{e.eval('cmb.calls')} calls in 1 s")
        e.write_settings({})
        settled(e, {"enabled": True})

        # ---- clicks go through the trail; it costs the shell no layout ----
        d, clicks, on_trail = e.eval("""(async () => { const {Clutter, GLib} = imports.gi;
            const under = new Clutter.Actor({width: 1920, height: 1080, reactive: true}); let clicks = 0, onTrail = 0, n = 0;
            under.connect('button-press-event', () => { clicks++; return Clutter.EVENT_STOP; });
            Main.uiGroup.add_child(under);
            const c = cmb.circle(1, 3000, 700, 500);
            for (let i = 0; i < 10; i++) {
                await cmb.wait(80);
                n += cmb.x._shown;
                const [x, y] = cmb.at();
                onTrail += global.stage.get_actor_at_pos(Clutter.PickMode.REACTIVE, x, y) !== under;
                for (const s of [Clutter.ButtonState.PRESSED, Clutter.ButtonState.RELEASED]) cmb.mouse.notify_button(GLib.get_monotonic_time(), Clutter.BUTTON_PRIMARY, s);
            }
            await c;
            under.destroy();
            return [n, clicks, onTrail]; })()""")
        check("clicks go through the trail", d == 10 and clicks == 10 and on_trail == 0, f"{clicks} of 10 clicks, trail up at {d}")
        layouts = e.eval("""(async () => { let n = 0; const id = global.stage.connect('queue-relayout', () => n++); const [d] = await cmb.circle(2, 3000, 700, 500);
            global.stage.disconnect(id); return [n, d]; })()""")
        check("two seconds of trail don't make the shell lay itself out", layouts[0] <= 4 and layouts[1] > 100, f"{layouts[0]} times")

        # ---- the settings file ----
        e.write_settings({"TrailOpacity": 80, "TrailMs": 60, "DrawSpeedCm": 10, "HideWhenFast": "False"})
        check("settings file is read again", settled(e, {"opacity": 80, "trailMs": 60, "drawSpeedCm": 10, "hideWhenFast": False}))
        d, h, n = circle(e, 60 * px_per_cm, 1.0)
        check("hiding off: blur without hiding", d > n * 0.6 and h == 0, f"drawing {d}, hidden {h} of {n}")
        e.write_settings({"Enabled": "False"})
        settled(e, {"enabled": False})
        d, h, n = circle(e, 80 * px_per_cm, 1.0)
        check("disabled: nothing drawn or hidden", d == 0 and h == 0, f"drawing {d}, hidden {h} of {n}")
        e.write_settings({})
        settled(e, {"enabled": True, "opacity": 50})

        # ---- hotkey ----
        keys(e, "Control_L", "Alt_L", "b")
        on1 = e.read_settings()["Enabled"]
        keys(e, "Control_L", "Alt_L", "b")
        on2 = e.read_settings()["Enabled"]
        check("Ctrl+Alt+B toggles Enabled in the file", (on1, on2) == ("False", "True"), f"{on1}, {on2}")
        e.ext("(cmb.toggles = 0, x._setEnabled = function (on) { cmb.toggles++; Object.getPrototypeOf(x)._setEnabled.call(x, on); }, true)")
        keys(e, "Control_L", "Alt_L", "b", hold=1500)
        n = e.eval("cmb.toggles")
        check("holding it down for 1.5 s toggles once", n == 1, f"{n} times")
        e.write_settings({"HotkeyMods": 6, "HotkeyKey": 0x78})   # Ctrl+Shift+F9
        settled(e, {"hotMods": 6, "hotKey": 0x78})
        keys(e, "Control_L", "Alt_L", "b")
        old = e.read_settings()["Enabled"]
        keys(e, "Control_L", "Shift_L", "F9")
        new = e.read_settings()["Enabled"]
        check("a new hotkey replaces the old one", (old, new) == ("True", "False"), f"old keys -> {old}, new keys -> {new}")
        e.write_settings({"HotkeyMods": 3, "HotkeyKey": 0x25})   # Ctrl+Alt+Left: GNOME's workspace switching
        settled(e, {"hotKey": 0x25})
        time.sleep(0.3)
        note = e.eval(NOTES)
        check("a taken hotkey is reported", "already used" in note, note[:120])
        e.eval("Main.messageTray.getSources().forEach(s => s.destroy()); true")
        lock(e)
        note = e.eval(NOTES)
        check("... but not again after a lock", "already used" not in note and e.ext_state() == [1, ""], note[:240])
        e.write_settings({})
        settled(e, {"enabled": True, "hotKey": 0x42})
        e.eval("Main.messageTray.getSources().forEach(s => s.destroy()); true")

        # ---- fullscreen (an app: linux/test/cursorclient) ----
        e.client()
        e.cc("fullscreen 1")
        time.sleep(0.5)
        e.move_to(700, 500)
        d, h, n = circle(e, 60 * px_per_cm, 1.0)
        st = e.state()
        check("paused in fullscreen", d == 0 and h == 0 and st["paused"], f"drawing {d}, hidden {h} of {n}, paused {st['paused']}")
        e.write_settings({"PauseInFullscreen": "False"})
        settled(e, {"pauseFullscreen": False})
        was = e.enters()
        d, h, n = circle(e, 60 * px_per_cm, 1.0)
        time.sleep(0.2)
        check("Pause in fullscreen off: drawn over the fullscreen app", d > n * 0.6, f"drawing {d} of {n}")
        check("hiding doesn't tell the app that the pointer left", h > 0 and e.enters() == was, f"hidden {h} of {n}, {e.enters() - was} times told")
        e.write_settings({})
        settled(e, {"pauseFullscreen": True})
        e.cc("fullscreen 0")
        time.sleep(0.3)

        # ---- top bar menu ----
        e.ext("(x._enabledItem.toggle(), true)")
        time.sleep(0.2)
        a = e.read_settings()["Enabled"]
        e.ext("(x._enabledItem.toggle(), true)")
        time.sleep(0.2)
        b = e.read_settings()["Enabled"]
        check("menu switch toggles Enabled", (a, b) == ("False", "True"), f"{a}, {b}")
        e.eval(f"Main.panel.statusArea['{UUID}'].menu._getMenuItems().find(i => i.label?.text === 'Exit').activate(imports.gi.Clutter.get_current_event?.() ?? null); true")
        time.sleep(0.5)
        state = e.ext_state()
        check("Exit turns the extension off", state[0] == 2 and not e.eval(f"global.settings.get_strv('enabled-extensions').includes('{UUID}')"), str(state))
        e.eval(f"Main.extensionManager.enableExtension('{UUID}'); true")
        time.sleep(0.5)
        check("turned on again", e.ext_state() == [1, ""], str(e.ext_state()))

        # ---- errors ----
        fail = "() => { throw new Error('cmb-test'); }"
        for where, js in (("a frame", f"x._engine.render = {fail}"), ("painting", f"x._content._copies = x._content._drawCanvas = {fail}"),
                          ("hiding the cursor", f"x._on = {fail}, x._show = {fail}"),
                          ("the motion handler", f"x._timeline = {{start: {fail}, stop() {{}}}}"), ("reading the settings", f"x._apply = {fail}")):
            # the cursor is hidden when it happens, except where the first motion fails
            if where != "the motion handler":
                e.eval("(async () => { cmb.going = cmb.circle(0.6, 3000, 700, 500); await cmb.wait(300); return true; })()")
            else:
                time.sleep(0.3)   # it starts the frames, so none may be running
            hidden = not e.pointer_shown()
            e.ext(f"({js}, true)")
            if where == "reading the settings":
                e.write_settings({"TrailOpacity": 60})
            e.eval("cmb.going.then(() => cmb.circle(0.3, 3000, 700, 500)).then(() => cmb.wait(300))")
            note = e.eval(NOTES)
            check(f"an error in {where}: cursor back, extension off, shell alive, told once", e.ext_state()[0] == 2 and e.pointer_shown() and e.alive() and note.count("cmb-test") == 1,
                  f"hidden before: {hidden}; {e.ext_state()} {note[:90]}")
            e.write_settings({})
            e.eval(f"Main.messageTray.getSources().forEach(s => s.destroy()); delete cmb.x._apply; delete cmb.x._on; delete cmb.x._show; Main.extensionManager.enableExtension('{UUID}'); true")
            time.sleep(0.5)
            d, h, n = circle(e, 60 * px_per_cm, 0.5)
            check("... and works when switched on again", e.ext_state() == [1, ""] and d > 0 and h > 0, f"{d}, {h} of {n}")

        # ---- off and on mid-trail ----
        bad, children = 0, e.eval("Main.uiGroup.get_n_children()")
        for i in range(100):
            circle(e, 80 * px_per_cm, 0.04)
            e.eval(f"Main.extensionManager.disableExtension('{UUID}'); true")
            if not e.pointer_shown():
                bad += 1
            e.eval(f"Main.extensionManager.enableExtension('{UUID}'); true")
        time.sleep(0.3)
        check("100 times off and on mid-trail: cursor always back", bad == 0 and e.alive() and e.ext_state() == [1, ""], f"cursor left hidden {bad} times")
        now = e.eval("Main.uiGroup.get_n_children()")
        own = e.eval("Main.uiGroup.get_children().filter(c => String(c.content).includes('TrailContent')).length")
        check("no actors left behind", own == 1 and now - children < 10, f"{own} trail; {children} actors before, {now} after")   # the shell may add one of its own

        # ---- settings window ----
        e.eval(f"Main.extensionManager.openExtensionPrefs('{UUID}', '', {{}}); true")
        title = None
        for _ in range(100):
            title = e.eval("global.display.list_all_windows().map(w => w.get_title()).find(t => t?.startsWith('CursorMotionBlur')) ?? null")
            if title:
                break
            time.sleep(0.1)
        check("settings window opens", title is not None and "v" in title, str(title))
        for _ in range(100):   # it has a title before it is on the screen
            if e.eval("(w => !!w?.get_title()?.startsWith('CursorMotionBlur') && w.get_compositor_private()?.mapped && w.get_frame_rect().width > 400)(global.display.focus_window)"):
                break
            time.sleep(0.1)
        time.sleep(1.0)
        out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out")
        os.makedirs(out, exist_ok=True)
        e.shot(os.path.join(out, "prefs.png"))
        settings_window(e)
        e.eval("global.display.list_all_windows().filter(w => w.get_title()?.startsWith('CursorMotionBlur')).forEach(w => w.delete(global.get_current_time())); true")
        time.sleep(0.3)

        # ---- lock screen: the shell turns extensions off in its session mode (here without the lock screen itself) ----
        locked = lock(e)
        check("locked: off (cursor back), unlocked: on", locked[0] != 1 and e.ext_state() == [1, ""] and e.pointer_shown(), f"{locked} then {e.ext_state()}")

        # ---- fuzz ----
        rss0 = rss(e)
        t_end = time.time() + FUZZ_SECS
        steps = 0
        while time.time() < t_end and e.alive():
            r = random.random()
            if r < 0.5:
                circle(e, random.choice([3, 20, 40, 80, 200]) * px_per_cm, random.uniform(0.05, 0.4), random.randint(300, 1500), random.randint(300, 700))
            elif r < 0.6:
                e.move_to(random.randint(0, 1919), random.randint(0, 1079))
            elif r < 0.7:
                e.write_settings({"TrailOpacity": random.randint(1, 100), "TrailMs": random.randint(10, 150), "DrawSpeedCm": random.randint(0, 50),
                                  "HideWhenFast": random.choice(["True", "False"]), "HideSpeedCm": random.randint(20, 300)})
            elif r < 0.75:
                e.cc("cursor %d" % random.randint(0, 1))
            elif r < 0.8:
                e.cc("fullscreen %d" % random.randint(0, 1))
            elif r < 0.85:
                keys(e, "Control_L", "Alt_L", "b")
            elif r < 0.9:
                e.eval(f"Main.extensionManager.disableExtension('{UUID}'); Main.extensionManager.enableExtension('{UUID}'); true")
            else:
                e.write_settings({"Enabled": "False"})
                time.sleep(0.05)
                e.write_settings({})
            steps += 1
        e.write_settings({})
        time.sleep(0.5)
        rss1 = rss(e)
        check(f"fuzz {FUZZ_SECS:g} s ({steps} steps, seed {SEED}): shell alive, extension on, cursor shown",
              e.alive() and e.ext_state() == [1, ""] and e.pointer_shown(), str(e.ext_state()))
        check("memory doesn't run away", rss1 - rss0 < 60 * 1024, f"shell RSS {rss0 // 1024} -> {rss1 // 1024} MB")
        errs = js_errors(e)
        check("no JavaScript errors from the extension", not errs, "; ".join(errs[:3]))
        check("no shader compiled over and over", "fragment shaders have been generated" not in open(e.log, errors="replace").read())
        two_monitors()
    sys.exit(0 if all(results) else 1)


def lock(e):
    """Into the lock screen's session mode and back; the extension's state while locked."""
    e.eval("Main.sessionMode.pushMode('unlock-dialog'); true")
    time.sleep(0.7)
    locked = e.ext_state()
    e.eval("Main.sessionMode.popMode('unlock-dialog'); true")
    time.sleep(0.7)
    return locked


def settings_window(e):
    """Works the open settings window with the mouse. The places in it are those of out/prefs.png."""
    x, y = e.eval("(r => [r.x, r.y])(global.display.list_all_windows().find(w => w.get_title()?.startsWith('CursorMotionBlur')).get_frame_rect())")
    hotkey, opacity, reset = (x + 374, y + 152), (x + 228, y + 252), (x + 92, y + 726)

    e.eval("cmb.click(%d, %d)" % hotkey)
    free = e.ext("x._picking && x._action === null")
    keys(e, "Control_L", "Alt_L", "b")
    s = e.read_settings()
    check("picking a hotkey: the current one reaches the window, the blur stays on", free and (s["Enabled"], s["HotkeyMods"], s["HotkeyKey"]) == ("True", "3", "66") and not e.ext("x._picking"), f"let go {free}, {s}")
    e.eval("cmb.click(%d, %d)" % hotkey)
    keys(e, "Control_L", "Shift_L", "F9")
    time.sleep(0.3)
    s = e.read_settings()
    keys(e, "Control_L", "Shift_L", "F9")
    on = e.read_settings()["Enabled"]
    check("a newly picked hotkey is saved and works", (s["HotkeyMods"], s["HotkeyKey"], s["Enabled"], on) == ("6", "120", "True", "False"), f"{s}, then {on}")
    e.eval("cmb.click(%d, %d)" % hotkey)
    keys(e, "Escape")
    check("Escape gives the old one back", not e.ext("x._picking") and e.ext("!!x._action"))
    keys(e, "Control_L", "Shift_L", "F9")

    was = e.read_settings()
    e.eval("cmb.drag(%d, %d, 40, () => cmb.x._setEnabled(false))" % opacity)
    s = e.read_settings()
    check("switched off while a slider is dragged: stays off, the slider is saved", (was["Enabled"], s["Enabled"]) == ("True", "False") and int(s["TrailOpacity"]) > int(was["TrailOpacity"]),
          f"{was['Enabled']} {was['TrailOpacity']}% -> {s['Enabled']} {s['TrailOpacity']}%")
    e.eval("cmb.click(%d, %d)" % reset)
    s = e.read_settings()
    check("Reset sets everything but on/off", (s["Enabled"], s["TrailOpacity"], s["HotkeyMods"], s["HotkeyKey"]) == ("False", "50", "3", "66"), str(s))
    e.eval("cmb.click(%d, %d)" % hotkey)
    e.eval("global.display.list_all_windows().filter(w => w.get_title()?.startsWith('CursorMotionBlur')).forEach(w => w.delete(global.get_current_time())); true")
    time.sleep(0.7)
    check("the window closed while picking: the hotkey is back", not e.ext("x._picking") and e.ext("!!x._action"))
    e.write_settings({})
    settled(e, {"enabled": True, "hotKey": 0x42})


def two_monitors():
    # the main monitor at scale 2 (960 x 540 logical), a second one at scale 1 to its right (x 960-2239)
    with Env(scale=2, second=(1280, 1024, 1)) as e:
        e.move_to(480, 270)
        a = e.eval("cmb.moveTo(481, 270).then(() => cmb.wait(25)).then(cmb.state)")   # while frames still run
        e.move_to(1600, 500)
        b = e.eval("cmb.moveTo(1601, 500).then(() => cmb.wait(25)).then(cmb.state)")
        check("two monitors: pixels per cm follow the scale", abs(a["pxPerCm"] - 2 * b["pxPerCm"]) < 0.01, f"{a['pxPerCm']:.2f} at scale 2, {b['pxPerCm']:.2f} at scale 1")
        check("two monitors: the cursor's size in each monitor's pixels", a["cursor"][0] == 2 * b["cursor"][0], f"{a['cursor']} / {b['cursor']}")
        d, h, n = circle(e, 60 * b["pxPerCm"], 1.0, 1600, 500)
        check("two monitors: blur and hiding on the second", d > n * 0.6 and h > n * 0.5, f"drawing {d}, hidden {h} of {n}")
        d, h, n = circle(e, 60 * b["pxPerCm"], 1.5, 960, 270)
        st = e.state()
        check("two monitors: circling across the edge", e.alive() and d > n * 0.3, f"drawing {d} of {n}")
        time.sleep(0.2)
        check("two monitors: cursor back after", e.pointer_shown() and not e.state()["hidden"])
        errs = js_errors(e)
        check("two monitors: no JavaScript errors", not errs, "; ".join(errs[:3]))


def rss(e):
    for line in open(f"/proc/{e.shell_pid()}/status"):
        if line.startswith("VmRSS"):
            return int(line.split()[1])
    return 0


if __name__ == "__main__":
    main()
