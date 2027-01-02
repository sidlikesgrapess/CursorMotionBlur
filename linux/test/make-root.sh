#!/bin/bash
# Makes a private Arch root with the desktops the tests run on (GNOME, KDE, COSMIC, Cinnamon, Xfce's and MATE's window managers,
# picom). It needs no root rights and changes nothing outside its own folder, ~/.cache/cmb-test: pacman runs in a user namespace
# (so it can chroot for the packages' hooks) under fakeroot (which only notes file owners down), with a keyring and package cache of
# its own; signatures are checked as usual. Packages the system's own cache already has aren't downloaded again.
#
#   ./make-root.sh [largest download in MB, 800]
set -euo pipefail
[ "$(id -u)" != 0 ] || { echo "run this as a normal user" >&2; exit 1; }
for t in pacman pacman-key fakeroot unshare; do command -v $t >/dev/null || { echo "$t is needed" >&2; exit 1; }; done
limit=${1:-800}
base=${XDG_CACHE_HOME:-$HOME/.cache}/cmb-test
root=$base/root
work=$root.new   # it gets its name once it is complete
keys=$base/keys
conf=$base/pacman.conf
[ ! -e "$root" ] || { echo "$root is already there" >&2; exit 1; }
rm -rf "$work"
mkdir -p "$work"/{var/lib/pacman,etc/pacman.d/hooks,home/test,out,tests,run/dbus} "$base/pkg"
cat > "$conf" <<C
[options]
RootDir = $work/
DBPath = $work/var/lib/pacman/
HookDir = $work/etc/pacman.d/hooks/
LogFile = $base/pacman.log
CacheDir = $base/pkg/
CacheDir = /var/cache/pacman/pkg/
GPGDir = $keys/
Architecture = x86_64
SigLevel = Required DatabaseOptional
ParallelDownloads = 5
DisableSandbox
[core]
Include = /etc/pacman.d/mirrorlist
[extra]
Include = /etc/pacman.d/mirrorlist
C
as_root() { unshare -r env FAKEROOTDONTTRYCHOWN=1 fakeroot -- "$@"; }
if [ ! -e "$keys/ready" ]; then
    rm -rf "$keys"
    mkdir -m700 "$keys"
    as_root pacman-key --config "$conf" --gpgdir "$keys" --init
    as_root pacman-key --config "$conf" --gpgdir "$keys" --populate archlinux
    gpgconf --homedir "$keys" --kill all || true
    touch "$keys/ready"
fi
want=(base gnome-shell gjs kwin breeze cosmic-comp xfwm4 picom marco cinnamon mesa ttf-dejavu xorg-server-xvfb
      adwaita-cursors adwaita-fonts wayland dbus xorg-xwayland)
as_root pacman --config "$conf" -Sy
as_root pacman --config "$conf" -Sp --print-format '%s %l' "${want[@]}" > "$base/list"
mb=$(awk '$2 !~ /^file:/ {s += $1} END {printf "%d", s / 1048576}' "$base/list")
echo "$(wc -l < "$base/list") packages, $mb MB to download"
[ "$mb" -le "$limit" ] || { echo "more than $limit MB: not downloaded" >&2; exit 1; }
as_root pacman --config "$conf" --noconfirm -S "${want[@]}"
mv "$work" "$root"
rm -f "$conf" "$base/list"
echo "made $root"
