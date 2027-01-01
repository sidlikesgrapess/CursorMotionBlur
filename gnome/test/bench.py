#!/usr/bin/env python3
# CPU while the pointer circles at different speeds, blur off vs on, in a throwaway GNOME Shell (env.py): the GNOME version
# of tools/speedcpu.py (circles of 250 px, ~125 reports per second). The shell renders with llvmpipe
# (on the CPU) here, so its whole-process numbers include drawing that a real GPU would do; the main thread's time is the
# better guide to what the extension adds.
#
#   python3 -I bench.py [--cm=2,4,8,12,40,80] [--secs=5] [--set=TrailOpacity:92,TrailMs:30] [--json=out.json]
import json, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from env import Env

opts = dict(a[2:].split("=", 1) for a in sys.argv[1:] if a.startswith("--") and "=" in a)
SECS = float(opts.get("secs", 5))
CM = [float(c) for c in opts.get("cm", "2,4,8,12,40,80").split(",")]
OVERRIDE = dict(kv.split(":", 1) for kv in opts["set"].split(",")) if "set" in opts else {}
def cpu(pid, tid=None):
    f = open(f"/proc/{pid}/task/{tid}/stat" if tid else f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
    return (int(f[11]) + int(f[12])) / os.sysconf("SC_CLK_TCK")


def main():
    results = []
    with Env() as e:
        # counts the frames and their time in JavaScript, setting up the paint included
        e.ext("(() => { const f = Object.getPrototypeOf(x)._frame; cmb.frames = cmb.us = 0; x._frame = () => { const t = imports.gi.GLib.get_monotonic_time(); "
              "f.call(x); cmb.us += imports.gi.GLib.get_monotonic_time() - t; cmb.frames++; }; "
              "const c = x._content, p = c._paint; c._paint = n => { const t = imports.gi.GLib.get_monotonic_time(); p(n); cmb.us += imports.gi.GLib.get_monotonic_time() - t; }; return true; })()")
        pid, n = e.shell_pid(), os.cpu_count()
        pxPerCm = e.state()["pxPerCm"]
        print(f"{'speed':10s} {'blur':4s} {'main thread %':>14s} {'whole shell %':>14s} {'frames':>7s} {'JS us/frame':>12s}")
        for cm in [0] + CM:
            for on in (False, True):
                e.write_settings(dict(OVERRIDE, Enabled="True" if on else "False"))
                time.sleep(0.4)
                e.move_to(1210, 540)
                time.sleep(0.8)
                f0, us0 = e.eval("[cmb.frames, cmb.us]")
                m0, p0, t0 = cpu(pid, pid), cpu(pid), time.time()
                if cm:
                    e.eval(f"cmb.circle({SECS}, {cm * pxPerCm}, 960, 540)", timeout=int(SECS) + 20)
                else:
                    time.sleep(SECS)
                dt = time.time() - t0
                m, p = (cpu(pid, pid) - m0) / dt * 100, (cpu(pid) - p0) / dt * 100
                f1, us1 = e.eval("[cmb.frames, cmb.us]")
                frames, us = f1 - f0, (us1 - us0) / max(f1 - f0, 1)
                r = dict(speed="still" if not cm else f"{cm:g} cm/s", blur=on, main=m, shell=p, frames=frames, jsUs=us)
                results.append(r)
                print(f"{r['speed']:10s} {'on' if on else 'off':4s} {m:13.1f}% {p:13.1f}% {frames:7d} {us:12.0f}")
        print(f"(% of one core; {n} logical CPUs; JS us/frame = the extension's own time per frame, wall clock)")
    if "json" in opts:
        json.dump(results, open(opts["json"], "w"), indent=1)


main()
