#!/bin/sh
# Download the pinned build inputs into a private cache. Never run package scripts.
set -eu
case "$1" in
    debian) mirrors="https://deb.debian.org/debian https://archive.debian.org/debian" ;;
    termux) mirrors="https://packages.termux.dev/apt/termux-main https://packages-cf.termux.dev/apt/termux-main" ;;
    *) echo 'Expected debian or termux' >&2; exit 2 ;;
esac
manifest=$(dirname "$0")/$1.sha256
mkdir -p "$2"
while read -r hash path; do
    file="$2/${path##*/}"
    if [ -f "$file" ] && echo "$hash  $file" | sha256sum --check --status; then
        continue
    fi
    for base in $mirrors; do
        if curl -fsSL --retry 2 --connect-timeout 20 "$base/$path" -o "$file.tmp" &&
           echo "$hash  $file.tmp" | sha256sum --check; then
            mv "$file.tmp" "$file"
            break
        fi
    done
    echo "$hash  $file" | sha256sum --check
done < "$manifest"
