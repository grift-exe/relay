#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
image=$(realpath "${1:-$(ls -t dist/Relay-*.AppImage | head -n 1)}")
test -x "$image" || { echo 'Pass the path to an executable Relay AppImage.' >&2; exit 1; }
root="${XDG_DATA_HOME:-$HOME/.local/share}"
mkdir -p "$root/relay-games" "$root/applications"
stage=$(mktemp -d "$root/relay-games/release-XXXXXXXX")
cd "$stage"
"$image" --appimage-extract > /dev/null
test -x squashfs-root/relay-games
test -f squashfs-root/relay-games.png
cat > relay-launch.sh <<LAUNCH
#!/bin/sh
if command -v secret-tool >/dev/null 2>&1 && command -v gnome-keyring-daemon >/dev/null 2>&1; then
 exec "$stage/squashfs-root/relay-games" --password-store=gnome-libsecret "\$@"
fi
exec "$stage/squashfs-root/relay-games" "\$@"
LAUNCH
chmod 755 relay-launch.sh
cat > relay-games.desktop <<DESKTOP
[Desktop Entry]
Type=Application
Name=Relay
Comment=Browse your game library and manage transfers
Exec="$stage/relay-launch.sh"
Icon=$stage/squashfs-root/relay-games.png
Terminal=false
StartupWMClass=relay-games
Categories=Game;
DESKTOP
if command -v desktop-file-validate >/dev/null; then desktop-file-validate relay-games.desktop; fi
install -m644 relay-games.desktop "$root/applications/relay-games.desktop"
echo "Installed Relay in $stage"
