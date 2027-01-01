#!/usr/bin/env bash
# Prepares the PS5 payload SDK in third_party/ (not in this repository). Run once, then plain `make` works.
#
# The newest SDK release (v0.50) knows firmware up to 14.22. On anything newer its startup code (crt1.o)
# finds no kernel offsets and the payload exits before main(), without a log line. 14.23, 14.40 and 14.42
# are only in the SDK's development tree, so crt1.o is built from the pinned commit below.
# With an SDK release that has them, raise SDK_TAG and drop the crt part.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p third_party && cd third_party

SDK_TAG=v0.50
SDK_SHA=2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2
CRT_COMMIT=dfcd88c5
CRT_SHA=def53538f7355ecf47cc5857e7b9c0a308952ec35f1ffdb59fa4b5867c750a1f
NEED_FW=0x14420000

SDK="$PWD/ps5-payload-sdk"
LLVM="$PWD/ps5-llvm"

fetch() { # <file> <url> <sha256>
    [ -f "$1" ] || curl -sSL -f -o "$1" "$2"
    echo "$3  $1" | sha256sum -c - > /dev/null || { echo "bad checksum: $1"; exit 1; }
}
fetch "ps5-payload-sdk-$SDK_TAG.zip" "https://github.com/ps5-payload-dev/sdk/releases/download/$SDK_TAG/ps5-payload-sdk.zip" $SDK_SHA
fetch "ps5-sdk-$CRT_COMMIT.tar.gz" "https://codeload.github.com/ps5-payload-dev/sdk/tar.gz/$CRT_COMMIT" $CRT_SHA

[ -d "$SDK" ] || unzip -q "ps5-payload-sdk-$SDK_TAG.zip"
rm -rf ps5-sdk-crt && mkdir ps5-sdk-crt
tar -xzf "ps5-sdk-$CRT_COMMIT.tar.gz" -C ps5-sdk-crt --strip-components=1
grep -q "case $NEED_FW:" ps5-sdk-crt/crt/kernel.c || { echo "crt source has no $NEED_FW"; exit 1; }

# The SDK asks llvm-config where the tools are. Not every system ships ld.lld: Rust's copy is the same linker.
mkdir -p "$LLVM"
REAL_BIN="$(llvm-config --bindir)"
ln -sf "$REAL_BIN/clang" "$LLVM/llvm-clang"
ln -sf "$REAL_BIN/clang++" "$LLVM/llvm-clang++"
for t in ar nm objcopy ranlib strip; do ln -sf "$REAL_BIN/llvm-$t" "$LLVM/llvm-$t"; done
if command -v ld.lld > /dev/null; then
    ln -sf "$(command -v ld.lld)" "$LLVM/ld.lld"
else
    R="$(rustc --print sysroot)"
    RL="$(find "$R/lib/rustlib" -name rust-lld | head -1)"
    [ -n "$RL" ] || { echo "no ld.lld and no rust-lld: install lld"; exit 1; }
    rm -f "$LLVM/ld.lld"
    printf '#!/bin/sh\nLD_LIBRARY_PATH="%s" exec "%s" -flavor gnu "$@"\n' "$R/lib" "$RL" > "$LLVM/ld.lld"
    chmod +x "$LLVM/ld.lld"
fi
printf '#!/bin/sh\nif [ "$1" = "--bindir" ]; then echo "%s"; else exec "%s" "$@"; fi\n' "$LLVM" "$(command -v llvm-config)" > "$LLVM/llvm-config"
chmod +x "$LLVM/llvm-config"

make -s -C ps5-sdk-crt/crt crt1.o CC=clang LD="$LLVM/ld.lld"
cp ps5-sdk-crt/crt/crt1.o "$SDK/target/lib/crt1.o"
echo "the SDK is ready: $SDK_TAG, startup code $CRT_COMMIT"
