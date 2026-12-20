#!/bin/bash
# Build a diskless Linux image for isolated, independently booted routers.
set -euo pipefail
umask 022
src=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$1"
out=$(realpath "$1")
cache=${MTR_RELEASE_CACHE:-$work}/debian
mkdir -p "$cache" "$work/linux" "$work/initrd"/{bin,dev,proc,sys,tmp}
while read -r checksum path; do
    file=$cache/${path##*/}
    if ! echo "$checksum  $file" | sha256sum -c --status; then
        curl -fsSL --retry 3 --max-time 180 "https://deb.debian.org/debian/$path" -o "$file"
    fi
    echo "$checksum  $file" | sha256sum -c -
    dpkg-deb -x "$file" "$work/linux"
done < "$src/router.sha256"
install -m 0644 "$work"/linux/boot/vmlinuz-* "$out/kernel"
cd "$work/initrd"
install -m 0755 "$work/linux/usr/bin/busybox" bin/busybox
ln -s busybox bin/sh
install -m 0755 "$src/init" init
for module in failover net_failover virtio_net; do
    xzcat "$(find "$work/linux/usr/lib/modules" -name "$module.ko.xz")" > "$module.ko"
done
find . -print0 | cpio --quiet -0 -o --owner=0:0 --format=newc | gzip -1 > "$out/initrd.gz"
