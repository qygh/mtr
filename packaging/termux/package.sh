#!/bin/sh
# Package binaries built for the standard com.termux Android application.
set -eu

if [ "$#" -ne 3 ]; then
    echo "Usage: sh packaging/termux/package.sh BUILD_DIR ARCH OUTPUT.deb" >&2
    exit 2
fi

build_dir=$1
arch=$2
output=$3
case "$arch" in
    aarch64|x86_64) ;;
    *) echo "Expected aarch64 or x86_64, got $arch" >&2; exit 2 ;;
esac

source_dir=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
version=$(cd "$source_dir" && ./build-aux/git-version-gen .tarball-version)
# Keep the original 0.96+rootless packages on the upgrade path.
version=$(printf '%s\n' "$version" | sed 's/-rootless\./+rootless./')
tmpdir=$(mktemp -d)
trap 'rm -rf -- "$tmpdir"' EXIT
trap 'exit 1' HUP INT TERM

umask 022
stage="$tmpdir/package"
prefix="$stage/data/data/com.termux/files/usr"
docs="$prefix/share/doc/mtr-rootless"
mkdir -p "$stage/DEBIAN" "$prefix/bin" "$docs"
install -m 0755 "$build_dir/mtr" "$build_dir/mtr-packet" "$prefix/bin"
install -m 0644 "$source_dir/COPYING" "$source_dir/BSDCOPYING" "$docs"

cat > "$stage/DEBIAN/control" <<EOF
Package: mtr-rootless
Version: $version
Architecture: $arch
Maintainer: MTR contributors
Depends: ncurses
Conflicts: mtr
Section: net
Priority: optional
Description: MTR network diagnostics for unprivileged Termux sessions
 Traces IPv4 and IPv6 routes using ICMP, UDP or TCP sockets and
 kernel error queues. Includes DNS-based IP information and AS lookups.
EOF

dpkg-deb -Zxz --root-owner-group --build "$stage" "$output"
