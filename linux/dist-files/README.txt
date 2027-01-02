CursorMotionBlur for Linux (WIP)
================================

Work in progress: the Linux version is barely tested.

A live motion blur for your mouse cursor, the Linux version of the Windows tray app. A small program draws the blur
over the desktop; a tray icon and a settings window control it.

Works on KDE Plasma 6, Hyprland, Sway, COSMIC and other Wayland desktops with layer-shell, on GNOME 46 to 51 (as an
extension, which install.sh puts in by itself), and in X11 sessions with a compositor: Cinnamon, Xfce and MATE have one, for
i3 and the like start picom. Only Hyprland with Intel graphics has been used on a real screen so far; the others were tested
in hidden sessions, and AMD and NVIDIA graphics are untested. If something is off on yours, please open an issue with your
desktop, distro and graphics card: https://github.com/sidlikesgrapess/CursorMotionBlur/issues

Install:     ./install.sh       (copies to ~/.local and starts it; asks for your password once, not on X11 or
                                    GNOME; on GNOME log out and in afterwards)
Remove:      ./uninstall.sh

The password installs one small program, cursormotionblur-cursor, into /usr/local/lib/cursormotionblur with the right
CAP_SYS_ADMIN, which it needs to read and hide the cursor's picture. Without it there is no blur.

Toggle shortcut: Ctrl+Alt+B on X11 and GNOME. Elsewhere bind "cursormotionblur --toggle" in your desktop. For Hyprland:
    bind = CTRL ALT, B, exec, cursormotionblur --toggle
or, with a Lua config:
    hl.bind("CTRL + ALT + B", hl.dsp.exec_cmd("cursormotionblur --toggle"))

From source:  cd linux && make && sudo make install       (needs a C compiler, gtk4, libdrm, wayland, wayland-protocols,
              libx11, libxi, libxfixes, libxrandr, libxcomposite, libxext, libxcb,
              libsystemd, libxkbcommon and libcap)

Settings live in ~/.config/CursorMotionBlur/settings.ini, the same file format as on Windows.
