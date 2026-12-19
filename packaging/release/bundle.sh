#!/bin/bash
# Assemble tested outputs from one Git commit. Only the five named files
# and the checksum manifest go to GitHub Releases.
set -euo pipefail
if [[ $# != 4 ]]; then
    echo "Usage: $0 FRONTEND_DIR WIN32_EXE PACKAGES_DIR OUTPUT_DIR" >&2
    exit 2
fi
umask 022
frontend=$(realpath "$1")
win=$(realpath "$2")
packages=$(realpath "$3")
mkdir -p "$4"
out=$(realpath "$4")
src=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$src"
revision=$(git rev-parse HEAD)
export SOURCE_DATE_EPOCH=$(git show -s --format=%ct "$revision")
mkdir "$work/src" "$work/mtr-wsl1-x64"
git archive "$revision" | tar -xf - -C "$work/src"
cd "$work/src"
version=$(cat .tarball-version)
if [[ -n ${GITHUB_REF_TYPE:-} && $GITHUB_REF_TYPE == tag ]]; then
    test "$GITHUB_REF_NAME" = "v$version"
fi
./bootstrap.sh
./configure --without-gtk --without-jansson --with-ipinfo
make dist-gzip
source_tar="mtr-$version.tar.gz"
install -m 0644 "$source_tar" "$out/"
cp mtr.8 "$work/mtr-wsl1-x64/"
install -m 0644 COPYING BSDCOPYING README.md AGENTS.md "$work/mtr-wsl1-x64/"
mkdir -p "$work/mtr-wsl1-x64/docs/releases"
install -m 0644 docs/*.md "$work/mtr-wsl1-x64/docs/"
install -m 0644 docs/releases/*.md "$work/mtr-wsl1-x64/docs/releases/"
cd "$work/mtr-wsl1-x64"
printf '%s\n' "$revision" > REVISION
install -m 0755 "$win" mtr-packet-win32.exe
install -m 0755 "$frontend"/{mtr,mtr-wsl1} .
test "$(./mtr --version)" = "mtr $version"
./mtr -vv | grep -Eq 'ipinfo +yes'
zip -X -q "$work/mtr-packet-win32-x64.zip" mtr-packet-win32.exe COPYING BSDCOPYING REVISION
install -m 0644 "$work/mtr-packet-win32-x64.zip" "$out/"
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$SOURCE_DATE_EPOCH" \
    -czf "$out/mtr-wsl1-x64.tar.gz" -C "$work" mtr-wsl1-x64
cd "$out"
for arch in aarch64 x86_64; do
    file="mtr-rootless-$arch.deb"
    test "$(dpkg-deb -f "$packages/$file" Package)" = mtr-rootless
    test "$(dpkg-deb -f "$packages/$file" Architecture)" = "$arch"
    test "$(dpkg-deb -f "$packages/$file" Version)" = "${version/-rootless./+rootless.}"
    install -m 0644 "$packages/$file" .
done
sha256sum "$source_tar" mtr-wsl1-x64.tar.gz mtr-packet-win32-x64.zip \
    mtr-rootless-aarch64.deb mtr-rootless-x86_64.deb > SHA256SUMS
sha256sum --check SHA256SUMS
