#!/bin/sh
# Build a package on Linux from an unpacked source release or clean checkout.
set -eu

if [ "$#" -ne 4 ]; then
    echo "Usage: sh packaging/termux/cross-build.sh ARCH NCURSES.deb NCURSES-UI-LIBS.deb OUTPUT.deb" >&2
    exit 2
fi

: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME to an absolute path}"
arch=$1
case "$arch" in
    aarch64|x86_64) ;;
    *) echo "Expected aarch64 or x86_64" >&2; exit 2 ;;
esac
src=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
trap 'exit 1' HUP INT TERM
prefix=/data/data/com.termux/files/usr
tools="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin"
triple="$arch-linux-android"
libs="$work/deps$prefix/lib"
mkdir "$work/build" "$work/deps"
for deb in "$2" "$3"; do
    if [ "$(dpkg-deb -f "$deb" Architecture)" != "$arch" ]; then
        echo "Expected $arch dependencies, check $deb" >&2
        exit 2
    fi
    dpkg-deb -x "$deb" "$work/deps"
done
if [ ! -x "$src/configure" ]; then
    (cd "$src" && ./bootstrap.sh)
fi
(
    cd "$work/build"
    CC="$tools/${triple}24-clang" AR="$tools/llvm-ar" RANLIB="$tools/llvm-ranlib" \
    CFLAGS="-O2 -g0 -Wall -ffile-prefix-map=$src=." \
    CPPFLAGS="-I$work/deps$prefix/include" \
    LDFLAGS="-L$libs -Wl,-rpath,$prefix/lib -Wl,-z,max-page-size=16384" \
    PKG_CONFIG_LIBDIR="$libs/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$work/deps" \
    "$src/configure" --build=x86_64-pc-linux-gnu --host="$triple" \
        --prefix="$prefix" --without-gtk --with-ipinfo --without-jansson
    make -j2 mtr mtr-packet
    grep -q '^#define HAVE_IPINFO 1' config.h
    grep -q '^#define HAVE_CURSES 1' config.h
    grep -q '^#define ENABLE_IPV6 1' config.h
    "$tools/llvm-strip" --strip-unneeded mtr mtr-packet
    for program in mtr mtr-packet; do
        "$tools/llvm-readelf" -lW "$program" |
            awk '/^  LOAD / {n++; if ($NF != "0x4000") bad=1} END {exit !n || bad}'
        "$tools/llvm-readelf" -d "$program" | grep -F "$prefix/lib"
    done
)
sh "$src/packaging/termux/package.sh" "$work/build" "$arch" "$4"
