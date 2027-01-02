#!/bin/sh
# Installs CursorMotionBlur for the current user under ~/.local (or $PREFIX) and starts it. Asks for the password once
# (not in an X11 session, where nothing needs a special right). On GNOME, where a normal program can't draw over the others, it
# installs the GNOME Shell extension instead.
set -e
echo "CursorMotionBlur for Linux is a work in progress (WIP) and barely tested."
here=$(cd "$(dirname "$0")" && pwd)
dest="${PREFIX:-$HOME/.local}"
mkdir -p "$dest/bin"
dest=$(cd "$dest" && pwd)
lib=/usr/local/lib/cursormotionblur   # the helper: with its right, it must be where only root can change it

# the same choice as the tray makes for its engine
helper=yes
if [ -z "$WAYLAND_DISPLAY" ] && [ -n "$DISPLAY" ] && [ "$XDG_SESSION_TYPE" != wayland ]; then helper=no; fi

case ":$XDG_CURRENT_DESKTOP:" in *:GNOME:*) gnome=$helper ;; *) gnome=no ;; esac
if [ $gnome = yes ]; then
    uuid=cursormotionblur@sidlikesgrapess.github.io
    ext="${XDG_DATA_HOME:-$HOME/.local/share}/gnome-shell/extensions"
    mkdir -p "$ext"
    rm -rf "$ext/$uuid.new"
    cp -r "$here/gnome/$uuid" "$ext/$uuid.new"
    rm -rf "${ext:?}/$uuid"
    mv "$ext/$uuid.new" "$ext/$uuid"
    # switched on for the next log in; `gnome-extensions enable` doesn't know an extension the running shell hasn't seen
    list=$(gsettings get org.gnome.shell enabled-extensions 2>/dev/null || true)
    case "$list" in
        *"'$uuid'"*) ;;
        "["*"'"*"]") gsettings set org.gnome.shell enabled-extensions "${list%]}, '$uuid']" || true ;;
        "@as []" | "[]") gsettings set org.gnome.shell enabled-extensions "['$uuid']" || true ;;
    esac
    # `gnome-extensions disable`, and so uninstall.sh, leaves it in a second list that wins over the first
    list=$(gsettings get org.gnome.shell disabled-extensions 2>/dev/null || true)
    case "$list" in
        *"'$uuid'"*)
            list=$(printf '%s' "$list" | sed "s/'$uuid', //; s/, '$uuid'//; s/'$uuid'//")
            gsettings set org.gnome.shell disabled-extensions "$list" || true ;;
    esac
    echo "Installed as a GNOME Shell extension. Log out and in again: then the blur works, with its icon in the top bar."
    echo "If it isn't there, switch CursorMotionBlur on in the Extensions app."
    exit 0
fi

# on a nosuid file system the right given below would be ignored
if [ $helper = yes ] && command -v findmnt >/dev/null 2>&1; then
    case ",$(findmnt -no OPTIONS -T /usr/local/lib)," in
        *,nosuid,*)
            echo "/usr/local/lib is on a file system mounted nosuid, where the blur can't work." >&2
            exit 1 ;;
    esac
fi

# stop a running copy first
pid=$(pidof cursormotionblur || true)
if [ -n "$pid" ]; then
    kill $pid 2>/dev/null || true
    sleep 1
fi

for p in cursormotionblur cursormotionblur-engine cursormotionblur-engine-x11 cursormotionblur-settings; do
    install -Dm755 "$here/bin/$p" "$dest/bin/$p"
done
rm -rf "$dest/lib/cursormotionblur"   # the plugin of older versions
app="$dest/share/applications/io.github.sidlikesgrapess.CursorMotionBlur.desktop"
install -Dm644 "$here/share/applications/io.github.sidlikesgrapess.CursorMotionBlur.desktop" "$app"
# the launcher entry runs the installed program even when ~/.local/bin isn't on PATH
sed -i "s|^Exec=.*|Exec=$dest/bin/cursormotionblur|" "$app"
# KDE before 6.8 tells only programs with such an entry about fullscreen windows; it has to name the program by its full path
sed "s|^Exec=.*|Exec=$dest/bin/cursormotionblur-engine|" "$here/share/applications/cursormotionblur-engine.desktop" > "$dest/share/applications/cursormotionblur-engine.desktop"
for png in "$here"/share/icons/hicolor/*/apps/cursormotionblur.png; do
    rel=${png#"$here/"}
    install -Dm644 "$png" "$dest/$rel"
done

rm -f "$dest/bin/cursormotionblur-cursor"

if [ $helper = no ]; then
    echo "This is an X11 session, so no password is needed. If you use a Wayland session later, run ./install.sh there once more."
else
if command -v pkexec >/dev/null 2>&1; then as_root=pkexec; else as_root=sudo; fi
echo "Your password is needed once: it installs the small program that reads and hides the cursor's picture, into $lib."
if ! "$as_root" /bin/sh -c 'set -e; PATH=/usr/sbin:/usr/bin:/sbin:/bin; umask 022
    install -d -o root -g root -m 755 "$2"
    install -o root -g root -m 755 "$1" "$2/cursormotionblur-cursor"
    setcap cap_sys_admin+ep "$2/cursormotionblur-cursor"' sh "$here/bin/cursormotionblur-cursor" "$lib"; then
    echo "That didn't happen, so the blur can't work and CursorMotionBlur was not started. Run ./install.sh again for another try." >&2
    exit 1
fi
fi

echo "Installed to $dest. Starting it..."
setsid "$dest/bin/cursormotionblur" >/dev/null 2>&1 < /dev/null &
