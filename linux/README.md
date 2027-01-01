# CursorMotionBlur for Linux (WIP)

> **Work in progress: the Linux version is barely tested.** Only Hyprland with Intel graphics has been used on a real screen. KDE, Sway, COSMIC, the X11 desktops and GNOME were only run in hidden test sessions. AMD and NVIDIA graphics are untested. If something is off, please [open an issue](../../../issues) with your desktop, distro and graphics card.

The Windows app's **live motion blur for your mouse cursor**, on Linux. Same settings, same tray menu, same settings file, and the blur is blended by the Windows app's own code, so with the same cursor path it comes out identical to the pixel.

| Desktop | How it works there | Tested |
| --- | --- | --- |
| Hyprland | the app | used on a real screen, Intel graphics |
| KDE Plasma 6 (Wayland) | the app | the real KWin 6.8 in a hidden session. Reading and hiding the cursor needs a real screen: **not tried yet** |
| Sway, labwc and the like | the app | the real Sway in a hidden session, as above |
| COSMIC | the app | as above, see the limits |
| Cinnamon, Xfce, MATE, i3 with picom (X11) | the app, X11 engine | their real window managers on a hidden test server |
| GNOME 51 | the extension | the real GNOME Shell in a hidden session |
| GNOME 46 to 50 | the extension | a simulated shell only |

"Hidden" means the desktop's own program ran and was checked pixel by pixel, but without a real screen and mouse.

## Using it

1. Grab `CursorMotionBlur-<version>-linux-x86_64.tar.gz` from [Releases](../../../releases), unpack it and run `./install.sh`. It goes to `~/.local`, except one helper program that goes to `/usr/local/lib/cursormotionblur` and needs your password once (why: see below; not on X11). On GNOME it installs the extension instead: log out and in once. If you change desktops, run it again there. Or build it yourself.
2. A settings window opens (not on GNOME). After that it lives in the tray, on GNOME in the top bar. Right-click for **Enabled / Settings / Exit**. No tray in your bar? Run `cursormotionblur` again to get the settings.
3. Ctrl+Alt+B toggles it on GNOME and X11. Elsewhere bind `cursormotionblur --toggle` yourself, as Wayland doesn't let apps grab a hotkey. KDE: *System Settings > Keyboard > Shortcuts > Add New > Command*. Sway: `bindsym Ctrl+Mod1+b exec cursormotionblur --toggle`. Hyprland:

```
bind = CTRL ALT, B, exec, cursormotionblur --toggle
```
```lua
hl.bind("CTRL + ALT + B", hl.dsp.exec_cmd("cursormotionblur --toggle"))
```

The settings are the Windows ones (see the [table](../README.md#using-it)), in `~/.config/CursorMotionBlur/settings.ini`.

## How it works

Four small programs, all outside your desktop:

- `cursormotionblur`: the tray icon. Starts the engine, and starts it again if it dies.
- `cursormotionblur-engine`: draws. While the mouse moves it asks the kernel's display driver once per refresh where the cursor is, and shows the blur on a surface that takes no clicks. At rest it sleeps.
- `cursormotionblur-cursor`: reads the cursor's picture (so the blur has its real shape and size) and hides it on fast flicks. The kernel only allows that with a special right (`CAP_SYS_ADMIN`), which is what the password is for. So this program does nothing else, only touches cursor pictures, is [short](app/helper.c), and sits where only root can change it.
- `cursormotionblur-settings`: the settings window, only while it's open.

If something crashes or hangs, the blur disappears within half a second, the real cursor comes back by itself, and the blur is back a second later. If it keeps crashing it stays off and says so. Your desktop isn't affected.

## GNOME

GNOME lets no normal program draw over the others, so there it's an extension (`../gnome`) that runs inside the shell. It draws with the graphics card: colours can differ from the Windows blur by about 2 of 255 on average, never more than 10 in the tests, which you can't see. The first error switches it off, brings the cursor back and says so. It takes Wayland sessions; in a GNOME X11 session (46 to 49) the installer puts in the X11 version.

## X11

In an X11 session (Cinnamon, Xfce, MATE, Plasma X11, i3) the tray starts `cursormotionblur-engine-x11` instead. The X server gives it the cursor's place and picture and hides the cursor, so there's no helper and no password, and the hotkey (Ctrl+Alt+B) works by itself. Tested with Cinnamon, Xfce's and MATE's window managers and picom on a hidden test server (`make && make -C test x11`, then `test/x11.py`), not yet on a real screen, and not with Plasma X11.

- **It needs a compositor.** Cinnamon, Xfce and MATE have one; with i3 start `picom`. Without one there's no blur and the cursor is left alone.
- **Lock screens and old fullscreen games** go round the window manager and look alike, so both pause the blur. With *Pause in fullscreen* off they get a blur, but the cursor isn't hidden there.
- **picom with background blur** also blurs behind this window: add `"class_g = 'cursormotionblur'"` to `blur-background-exclude`.

## Known limits

- **Needs the hardware cursor**, which is the default. With `cursor:no_hardware_cursors` or while zoomed in there's no blur.
- **Only tested on Intel graphics.** AMD and NVIDIA are untested. NVIDIA's own driver may not let the picture be read; then there's no blur.
- **No blur on rotated screens** yet.
- **The blur is about one refresh behind the pointer**, like on Windows.
- **Starting at log in** is a switch in the settings window. It uses `~/.config/autostart`. Hyprland started through uwsm runs that, plain Hyprland doesn't: start `cursormotionblur` from your Hyprland config instead.
- **COSMIC:** flicks of about 60 ms blur but don't hide the cursor, and fullscreen is noticed up to 0.2 s late.
- **KDE:** only Plasma 6.8 was tested.
- **X11:** if the engine freezes while waiting for the X server, the cursor can stay hidden up to 5 seconds (normally half a second).
- **Cinnamon:** the cursor stays visible while a menu is open.
- **GNOME 46 to 50:** only tested against a simulated shell.
- **GNOME at 125% with cursor size 32:** the blur can sit half a pixel off.

## Build

```sh
sudo pacman -S --needed base-devel gtk4 libdrm wayland wayland-protocols systemd-libs libcap
cd linux && make && sudo make install       # PREFIX=/usr DESTDIR=... for packages
```

`make -C test check` compares the drawing with the Windows code bit for bit. `test/live.py` and `test/failures.py` run the engine in a hidden Hyprland inside a hidden sway, nothing shows on screen. `test/test_helper.c` checks reading, hiding and putting back your real cursor. `test/x11.py` and `make -C ../gnome test` do the same for X11 and GNOME; `test/make-root.sh` downloads the desktops they need into `~/.cache/cmb-test` (about 800 MB, no root rights).
