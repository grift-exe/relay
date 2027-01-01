#!/bin/sh
cd "$(dirname "$0")/.." || exit 1
app=$(ls -t ./dist/Relay-*.AppImage | head -n 1)
if command -v secret-tool >/dev/null 2>&1 && command -v gnome-keyring-daemon >/dev/null 2>&1; then
 exec "$app" --appimage-extract-and-run --password-store=gnome-libsecret "$@"
fi
exec "$app" --appimage-extract-and-run "$@"
