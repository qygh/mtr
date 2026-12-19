#!/bin/bash
# Build the two release packages and the resolver used by emulator tests.
set -euo pipefail
if [[ $# != 1 ]]; then
    echo "Usage: $0 OUTPUT_DIR" >&2
    exit 2
fi
umask 022
src=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$1"
out=$(realpath "$1")
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cache=${MTR_RELEASE_CACHE:-$work}
ndk=${ANDROID_NDK_HOME:-${ANDROID_HOME:-}/ndk/27.3.13750724}
if ! grep -qs 'Pkg.Revision = 27.3.13750724' "$ndk/source.properties"; then
    echo 'Set ANDROID_NDK_HOME to the unpacked Android NDK r27d' >&2
    exit 1
fi
export ANDROID_NDK_HOME=$ndk
sh "$src/packaging/release/fetch-debs.sh" termux "$cache/termux"
while read -r hash path; do
    name=${path##*/}
    cp "$cache/termux/$name" "$work/$name"
done < "$src/packaging/release/termux.sha256"
for arch in aarch64 x86_64; do
    sh "$src/packaging/termux/cross-build.sh" "$arch" \
        "$work"/ncurses_*_"$arch".deb "$work"/ncurses-ui-libs_*_"$arch".deb \
        "$out/mtr-rootless-$arch.deb"
    "$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/$arch-linux-android24-clang" \
        -fPIC -shared -Wl,-z,max-page-size=16384 \
        -o "$out/resolver-$arch.so" "$src/test/ipinfo-resolver.c"
done
