# Pointer Afterimage Motion Blur — CPU benchmarks

## 1.3 vs 1.2 (2027-01-02, 120 Hz)

Same laptop, settings (the defaults) and method as 1.2 vs 1.1 below, each version running in Windhawk in turn. 1.2 is the
average of two runs, 1.3 is one run right after them. CPU as % of all 12 logical CPUs.

| Speed | Mod 1.2 | Mod 1.3 | explorer 1.2 | explorer 1.3 | dwm 1.2 | dwm 1.3 | Private RAM 1.2 | Private RAM 1.3 |
|---|---|---|---|---|---|---|---|---|
| Still | 0.00% | 0.00% | 0.59% | 0.65% | 0.28% | 0.54% | 1.9 MB | 2.0 MB |
| 5 cm/s | 0.12% | 0.17% | 0.74% | 1.04% | 1.00% | 1.11% | 1.9 MB | 2.0 MB |
| 15 cm/s | 0.10% | 0.09% | 0.62% | 0.72% | 0.67% | 0.94% | 1.9 MB | 2.0 MB |
| 25 cm/s | 1.08% | 0.89% | 0.83% | 0.69% | 2.15% | 2.49% | 8.0 MB | 8.0 MB |
| 40 cm/s | 0.86% | 0.85% | 0.95% | 0.69% | 2.54% | 2.96% | 8.0 MB | 8.0 MB |
| 60 cm/s | 1.02% | 0.69% | 0.90% | 0.87% | 2.93% | 2.57% | 8.0 MB | 8.0 MB |
| 80 cm/s | 0.82% | 0.95% | 0.69% | 0.78% | 2.72% | 2.58% | 8.0 MB | 8.0 MB |

- No real difference: a few tenths either way is run-to-run noise. 1.3 changes how the pointer is hidden, not how the
  blur is drawn.
- Memory and handles stayed flat over 60 quick swipes (1.94 MB private at rest, 155 handles).

![1.3 vs 1.2](../assets/benchmark-1.3.png)

Two earlier runs of 1.3 are left out of the comparison: explorer.exe was much quieter during them, even with the mouse
still, so dwm.exe and explorer.exe read lower for reasons outside the mod. That copy of the mod had also been running for
about an hour, and held 0.7 MB more than a freshly started one.

| Speed | Mod 1.3 (run 1 / 2) | explorer (run 1 / 2) | dwm (run 1 / 2) | Private RAM |
|---|---|---|---|---|
| Still | 0.00% / 0.00% | 0.02% / 0.02% | 0.13% / 0.02% | 2.7 MB |
| 5 cm/s | 0.07% / 0.13% | 0.04% / 0.13% | 0.66% / 0.47% | 2.7 MB |
| 15 cm/s | 0.09% / 0.13% | 0.04% / 0.02% | 0.64% / 0.53% | 2.7 MB |
| 25 cm/s | 0.65% / 0.89% | 0.20% / 0.20% | 1.11% / 1.61% | 8.7 MB |
| 40 cm/s | 0.69% / 0.74% | 0.04% / 0.22% | 1.27% / 1.76% | 8.7 MB |
| 60 cm/s | 0.63% / 0.78% | 0.11% / 0.28% | 1.59% / 1.72% | 8.7 MB |
| 80 cm/s | 0.65% / 1.04% | 0.15% / 0.26% | 1.54% / 2.06% | 8.7 MB |

## 1.2 vs 1.1 (2026-11-06, 120 Hz)

Each version running in Windhawk in turn, default settings (opacity 50, minimum blur speed 29 cm/s, trail 25 ms,
hiding on above 30 cm/s). Same laptop and method as below: circles of 400 px radius, about 125 mouse reports per
second, 6 s per speed. CPU as % of all 12 logical CPUs; dwm.exe read from its performance counter
(`\Process(dwm)\% Processor Time`), as the script ran without administrator rights. One run per version.

| Speed | Mod 1.1 | Mod 1.2 | explorer 1.1 | explorer 1.2 | dwm 1.1 | dwm 1.2 | Private RAM 1.1 | Private RAM 1.2 |
|---|---|---|---|---|---|---|---|---|
| Still | 0.00% | 0.00% | 0.61% | 0.69% | 1.37% | 1.37% | 2.1 MB | 2.0 MB |
| 5 cm/s | 0.17% | 0.20% | 0.54% | 0.61% | 1.52% | 1.35% | 2.1 MB | 2.0 MB |
| 15 cm/s | 0.20% | 0.22% | 0.54% | 0.67% | 1.52% | 1.50% | 2.1 MB | 2.0 MB |
| 25 cm/s | 1.61% | 1.43% | 0.67% | 0.74% | 2.64% | 2.01% | 2.4 MB | 8.0 MB |
| 40 cm/s | 1.08% | 0.76% | 0.72% | 0.65% | 2.31% | 1.77% | 2.4 MB | 8.0 MB |
| 60 cm/s | 1.04% | 1.00% | 0.74% | 0.74% | 2.61% | 1.94% | 2.4 MB | 8.0 MB |
| 80 cm/s | 1.24% | 1.11% | 0.59% | 0.61% | 2.76% | 2.05% | 2.7 MB | 8.0 MB |

The working set was 11 MB for both while still, and 11-12 MB (1.1) and 21 MB (1.2) while the blur was drawn.

- The blur was on from 25 cm/s in both versions; below that, both only listen to the mouse.
- The mod's CPU is about the same or a little lower; a few tenths either way is run-to-run noise. dwm.exe is lower
  while the blur is drawn, as 1.2 sends only the changed part of its window each frame.
- 1.2 holds about 8 MB while the blur is drawn: its window stays put while the pointer is still (so apps under it,
  such as Office menus, don't flicker), and is larger than the blur. It gives the memory back 1.5 s after the mouse
  stops. explorer.exe, which owns the window, stays the same.

![1.2 vs 1.1](../assets/benchmark-1.2.png)

## 1.1, single version (2026-10-14)

Measured 2026-10-14 on the mod running in Windhawk (1.1 plus the shell-hook change), with default
settings and "Hide the real cursor when moving very fast" on.

**Setup:** Intel Core 5 210H laptop, screen 2880×1800 at 200% scaling (64 px blur copies), pointer size 1, 12 logical
CPUs. The mouse moved in circles of 400 px radius for 6 s per speed, with input injected at about
125 reports per second. "% of whole CPU" is out of all 12 logical CPUs; "% of one core" is the same
time out of a single CPU.

## 120 Hz

| Speed | Mod (% of whole CPU) | Mod (% of one core) | Compositor dwm.exe (% of whole CPU) |
|---|---|---|---|
| Still | 0.00% | 0% | 0.43% |
| Slow (500 px/s) | 0.87% | 10.4% | 2.88% |
| Normal (1500 px/s) | 1.02% | 12.2% | 4.19% |
| Fast (4000 px/s) | 1.67% | 20.0% | 3.93% |
| Flick (8000 px/s) | 1.89% | 22.7% | 4.41% |

## Earlier run, refresh rate not recorded (probably 60 Hz)

| Speed | Mod (% of whole CPU) | Mod (% of one core) | Compositor dwm.exe (% of whole CPU) |
|---|---|---|---|
| Still | 0.00% | 0% | 0.52% |
| Slow (500 px/s) | 0.69% | 8.3% | 2.13% |
| Normal (1500 px/s) | 0.91% | 10.9% | 2.54% |
| Fast (4000 px/s) | 1.28% | 15.4% | 2.69% |
| Flick (8000 px/s) | 1.15% | 13.8% | 2.84% |

## Other measurements, same day

| Check | Result |
|---|---|
| Idle CPU, mouse still, 10 s | 0.0 ms (no wake-ups) |
| Mouse still with Task Manager (admin) in front, 5 s | 31 ms (cursor checked every 100 ms) |
| Back on the desktop, mouse still, 5 s | 0.0 ms |
| Blur shown over Task Manager while moving | 99% of checks |
| Hide when fast | hidden 95–100% of checks, cursor back 28–52 ms after stopping |
| Handles / GDI / USER objects over 5 move-and-rest rounds | flat at 124 / 5 / 7 (no leaks) |

## Notes

- The mod draws at most one frame per half refresh: every 4 ms at 120 Hz against 8 ms at 60 Hz, so
  higher refresh rates cost more.
- Blur copies are capped at 100 per frame, so very fast flicks don't keep adding work.
- dwm.exe works harder whenever anything moves on screen, the pointer included, so only part of its
  number comes from the blur.
- On a 100% screen the copies are 32 px (a quarter of the pixels); expect roughly half to two-thirds
  of these numbers.
- Script: `tools/speedcpu.py` (circles the mouse and reads the processes' CPU times with `GetProcessTimes`).

## Explorer band-window version (2026-10-14, 120 Hz)

Same setup; the blur is drawn by the mod's process into a window that explorer.exe creates above the Start menu.
Two runs, CPU as % of all 12 logical CPUs; "private" is the mod process's committed private memory.

| Speed | Mod CPU (run 1 / 2) | explorer.exe | dwm.exe | Mod RAM (working set / private) |
|---|---|---|---|---|
| Still | 0.00% / 0.00% | 0.78% / 0.63% | 0.54% / 0.37% | 11.0 / 1.9 MB |
| Slow (500 px/s) | 1.00% / 1.06% | 0.93% / 0.95% | 4.34% / 4.34% | 11.1 / 2.0 MB |
| Normal (1500 px/s) | 1.08% / 1.00% | 1.06% / 0.89% | 4.45% / 3.88% | 11.3 / 2.9 MB |
| Fast (4000 px/s) | 1.63% / 1.30% | 1.02% / 1.00% | 4.08% / 3.99% | 11.6 / 2.9 MB |
| Flick (8000 px/s) | 1.95% / 1.32% | 0.61% / 0.39% | 4.49% / 4.32% | 12.0 / 2.9 MB |

- explorer.exe's own baseline (still) is 0.6-0.8%, so the band window adds only about 0.2-0.3% there while moving.
- The working set includes shared DLL pages (windhawk.exe and system DLLs); the private figure is the mod's own
  memory. It grows by ~1 MB while moving (the drawing canvas) and is given back after 1.5 s idle.
- Script: `tools/speedcpu.py`, extended with explorer.exe and memory columns.

## 1.1 vs 1.0 (2026-10-14, 120 Hz)

Each version installed in Windhawk in turn, same settings (opacity 92, trail 30 ms, hiding on); 1.1 with
"Minimum blur speed" at 10 cm/s (about 960 px/s on this screen). Circles of 400 px radius, about 125 mouse reports
per second, 6 s per speed. CPU as % of all 12 logical CPUs; "blur on" is how often the blur window was showing.

| Speed | Mod 1.0 | Mod 1.1 | Blur on 1.0 | Blur on 1.1 | explorer 1.0 | explorer 1.1 | dwm 1.0 | dwm 1.1 | Private RAM 1.0 | Private RAM 1.1 |
|---|---|---|---|---|---|---|---|---|---|---|
| Still | 0.00% | 0.00% | 0% | 0% | 0.74% | 0.82% | 0.43% | 0.28% | 2.1 MB | 2.0 MB |
| 2 cm/s | 0.98% | 0.15% | 98% | 0% | 0.85% | 0.78% | 3.84% | 0.78% | 2.3 MB | 2.0 MB |
| 4 cm/s | 0.82% | 0.17% | 99% | 0% | 0.91% | 0.76% | 3.90% | 0.56% | 2.6 MB | 2.0 MB |
| 8 cm/s | 1.24% | 0.37% | 99% | 22%* | 0.91% | 0.72% | 4.05% | 1.41% | 2.8 MB | 2.0 MB |
| 12 cm/s | 0.91% | 1.17% | 99% | 98% | 0.87% | 0.95% | 3.97% | 4.34% | 3.1 MB | 2.5 MB |
| 40 cm/s | 1.73% | 1.41% | 99% | 99% | 0.46% | 1.17% | 4.10% | 4.36% | 3.1 MB | 2.5 MB |
| 80 cm/s | 1.91% | 1.56% | 99% | 99% | 0.87% | 1.09% | 3.77% | 4.73% | 3.1 MB | 3.0 MB |

\* The test jumps the pointer 400 px to the circle's edge before each speed; that jump turns the blur on, and it
stays on above half the draw speed (5 cm/s) until the speed dips below it. Starting at 8 cm/s from rest draws nothing.

- Below the draw speed, 1.1's remaining CPU is mostly Windows delivering the mouse reports: a program that only
  listens to raw mouse input measured the same (0.11-0.15%).
- explorer.exe owns 1.1's window above the Start menu, which adds about 0.2-0.3% there while drawing.

![1.1 vs 1.0](../assets/benchmark-1.1.png)
