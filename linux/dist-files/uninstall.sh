#!/bin/sh
# Removes what install.sh put under ~/.local (or $PREFIX), or the GNOME extension, after stopping CursorMotionBlur. Settings are kept.
dest="${PREFIX:-$HOME/.local}"
pid=$(pidof cursormotionblur)
if [ -n "$pid" ]; then
    kill $pid 2>/dev/null
    sleep 1
fi
uuid=cursormotionblur@sidlikesgrapess.github.io
ext="${XDG_DATA_HOME:-$HOME/.local/share}/gnome-shell/extensions/$uuid"
if [ -d "$ext" ]; then
    gnome-extensions disable "$uuid" 2>/dev/null
    rm -rf "$ext"
fi
for p in cursormotionblur cursormotionblur-engine cursormotionblur-engine-x11 cursormotionblur-cursor cursormotionblur-settings; do
    rm -f "$dest/bin/$p"
done
rm -rf "$dest/lib/cursormotionblur"
rm -f "$dest/share/applications/io.github.sidlikesgrapess.CursorMotionBlur.desktop" "$dest/share/applications/cursormotionblur-engine.desktop"
rm -f "$dest"/share/icons/hicolor/*/apps/cursormotionblur.png
rm -f "${XDG_CONFIG_HOME:-$HOME/.config}/autostart/cursormotionblur.desktop"
if [ -e /usr/local/lib/cursormotionblur/cursormotionblur-cursor ]; then
    if command -v pkexec >/dev/null 2>&1; then as_root=pkexec; else as_root=sudo; fi
    echo "Your password is needed to remove the helper program from /usr/local/lib/cursormotionblur. (Other users of this computer who installed CursorMotionBlur share it: then cancel.)"
    "$as_root" /bin/rm -r /usr/local/lib/cursormotionblur || echo "It is still there: sudo rm -r /usr/local/lib/cursormotionblur" >&2
fi
echo "Removed. Your settings stay in ${XDG_CONFIG_HOME:-$HOME/.config}/CursorMotionBlur (delete that folder too if you like)."
