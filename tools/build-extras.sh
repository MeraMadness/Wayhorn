#!/bin/sh
# Build the third-party Vista-style Qt apps (cloned into third_party-src/) and place them next to the shell binaries in
# build/, where the session finds them: execbin (Run dialog, Win+R), linver (About Windows), devmgmt (Device Manager).
#   execbin, linver: AGPL-3   linux-devmgmt: GPL-3   (they run as separate programs; nothing is linked into the shell)
#   needs: Qt6 (qtbase), KF6WindowSystem, cmake, ninja
set -e
cd "$(dirname "$0")/.."
SRC=$PWD/third_party-src
B=$PWD/third_party-build
mkdir -p "$B/execbin" "$B/devmgmt" "$B/linver"
(cd "$B/devmgmt" && cmake -S "$SRC/linux-devmgmt" -B . -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null && ninja)
(cd "$B/execbin" && cmake -S "$SRC/execbin" -B . -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null && ninja)
(cd "$B/linver" && qmake6 "$SRC/linver/linver.pro" >/dev/null && make -j"$(nproc)")
cp "$B/devmgmt/devmgmt" "$B/execbin/execbin" "$B/linver/linver" build/
echo "installed execbin, linver, devmgmt into build/"
