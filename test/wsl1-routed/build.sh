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
# Old kernels leave the rolling mirror. The snapshot ID locates the same
# file in Debian's archive. Verify SHA-256 regardless of where it came from.
while read -r checksum path snapshot; do
    file=$cache/${path##*/}
    if [[ ! -f "$file" ]] || ! echo "$checksum  $file" | sha256sum -c --status; then
        for url in "https://deb.debian.org/debian/$path" "https://snapshot.debian.org/file/$snapshot"; do
            if curl -fsSL --retry 2 --max-time 180 "$url" -o "$work/download" &&
                echo "$checksum  $work/download" | sha256sum -c --status; then
                mv "$work/download" "$file"
                break
            fi
        done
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
