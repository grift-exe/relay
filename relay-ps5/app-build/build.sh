#!/bin/bash
# Builds the native Relay app (../app) into $PS5_REACT/dist/PPSA98135, in a container: PS5 React wants LLVM 18.
# PS5 React is a checkout of https://github.com/JVK3R/ps5-react, last built at 70ef563.
# Build Relay PS5 first (make): the app carries it. Copy the result to /data/homebrew/PPSA98135 and leave it: ShadowMount+ puts it on the home screen in about a minute.
set -e
here=$(cd "$(dirname "$0")" && pwd); app=$(dirname "$here")/app; react=${PS5_REACT:-$HOME/Work/ps5-react}
# The desktop app decides which package suits a PS5; this app runs the same file.
cp "$here/../../desktop/recommend.js" "$app/recommend.js"
# The app carries Relay PS5, to start it or bring it up to date.
cp "$here/../dist/Relay-PS5.elf" "$app/relay-ps5.elf"
echo "export const BUILD = $(cat "$here/../dist/Relay-PS5.build");" > "$app/payload.js"
# The sign-up link as a picture to scan. Drawn again only when the link changes, by qrencode.
url=$(sed -n 's/.*"torboxReferralUrl": *"\([^"]*\)".*/\1/p' "$here/../../desktop/project-config.json")
if [ "$(cat "$app/assets/signup.txt" 2>/dev/null)" != "$url" ]; then
  qrencode -t PNG32 -o "$app/assets/signup.png" -s 8 -m 4 -l M --foreground=0c0a09 --background=f5f3ec "$url"
  printf %s "$url" > "$app/assets/signup.txt"
fi
# The compiler writes source paths into the app, and with them the name of whoever built it: they become /ps5-react.
paths="# +-ffile-prefix-map=$react=/ps5-react"
if [ -n "$NO_CONTAINER" ]; then   # the release workflow's machine is an Ubuntu with the same tools
  (cd "$react" && CCC_OVERRIDE_OPTIONS="$paths" python3 tools/cli.py build --app-dir "$app")
else
  podman build -q -t relay-ps5-app-build "$here"
  podman run --rm -v "$react:$react" -v "$app:$app:ro" -w "$react" -e HOME=/tmp \
    -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0='*' -e CCC_OVERRIDE_OPTIONS="$paths" \
    relay-ps5-app-build python3 tools/cli.py build --app-dir "$app"
fi
# The home folder of a build machine on GitHub names nobody.
if [ -z "$CI" ] && grep -rlaF "$HOME/" "$react/dist/PPSA98135"; then echo "These files name your home folder" >&2; exit 1; fi
