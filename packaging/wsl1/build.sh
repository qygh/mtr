#!/bin/bash
# Build an x86-64 Linux frontend with a Debian 11 sysroot on a newer host.
set -euo pipefail
umask 022
if [[ $# -lt 1 || $# -gt 2 || ${2:-} != '' && ${2:-} != --test-image ]]; then
    echo "Usage: $0 OUTPUT_DIR [--test-image]" >&2
    exit 2
fi
src=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$1"
out=$(realpath "$1")
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
debs=${MTR_RELEASE_CACHE:-$work}/debian
sys=$work/sysroot
libdir=$sys/usr/lib/x86_64-linux-gnu
sh "$src/packaging/release/fetch-debs.sh" debian "$debs"
while read -r hash path; do
    dpkg-deb -x "$debs/${path##*/}" "$sys"
done < "$src/packaging/release/debian.sha256"

# Absolute linker symlinks in a sysroot would resolve against the build host.
for link in "$libdir"/*.so "$sys"/lib64/ld-linux-x86-64.so.2; do
    if [[ -L $link ]]; then
        dest=$(readlink "$link")
        if [[ $dest = /* && -f $sys$dest ]]; then
            ln -srf "$sys$dest" "$link"
        fi
    fi
done
if [[ ! -x $src/configure ]]; then
    (cd "$src" && ./bootstrap.sh)
fi
mkdir "$work/build"
cd "$work/build"
export CC="gcc --sysroot=$sys -B$libdir/"
export CPPFLAGS='' CFLAGS="-O2 -g0 -Wall -ffile-prefix-map=$src=."
export LDFLAGS="-L$libdir -L$sys/lib/x86_64-linux-gnu -Wl,-rpath-link,$sys/lib/x86_64-linux-gnu -Wl,-rpath-link,$libdir"
export PKG_CONFIG_LIBDIR="$libdir/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$sys"
"$src/configure" --without-gtk --with-ipinfo --without-jansson
make -j2 mtr
strip mtr
"$sys/lib/x86_64-linux-gnu/ld-2.31.so" --library-path "$sys/lib/x86_64-linux-gnu:$libdir" ./mtr -vv | tee features
for feature in ipv6 curses cursesw ipinfo; do
    grep -Eq "^ +$feature +yes$" features
done
install -m 0755 mtr "$src/packaging/wsl1/mtr-wsl1" "$out/"

if [[ ${2:-} == --test-image ]]; then
    # Only for the disposable WSL1 integration test. Never ship this rootfs.
    root=$work/root
    mkdir -p "$root"/{bin,dev,etc,lib,lib64,mnt/c,mnt/d,proc,run,sys,tmp,root,home/tester,tests,usr/bin}
    cp -a "$sys"/lib/x86_64-linux-gnu "$root/lib/"
    cp -a "$sys"/lib64/ld-linux-x86-64.so.2 "$root/lib64/"
    cp "$sys/bin/busybox" "$root/bin/"
    for command in sh id grep cat awk readlink dirname uname mount; do
        ln -s busybox "$root/bin/$command"
    done
    printf 'root:x:0:0:root:/root:/bin/sh\ntester:x:1000:1000:tester:/home/tester:/bin/sh\n' > "$root/etc/passwd"
    printf 'root:x:0:\ntester:x:1000:\n' > "$root/etc/group"
    printf 'hosts: files dns\npasswd: files\ngroup: files\n' > "$root/etc/nsswitch.conf"
    printf '[automount]\nenabled=true\n[interop]\nenabled=true\n' > "$root/etc/wsl.conf"
    touch "$root/etc/fstab"
    chmod 1777 "$root/tmp"
    cp "$src"/test/{wsl1,ipinfo}.sh "$root/tests/"
    $CC -fPIC -shared "$src/test/ipinfo-resolver.c" -o "$root/tests/resolver.so"
    tar --numeric-owner --owner=0 --group=0 -cf "$out/test-rootfs.tar" -C "$root" .
fi
