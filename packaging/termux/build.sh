#!/bin/sh
# Build and install the terminal MTR tools from a Termux checkout.
set -eu

: "${PREFIX:?Run this script inside the Termux shell}"
cd "$(dirname "$0")/../.."

./bootstrap.sh
LDFLAGS="${LDFLAGS:+$LDFLAGS }-Wl,-rpath,$PREFIX/lib" \
    ./configure --prefix="$PREFIX" --without-gtk --with-ipinfo --without-jansson
make "$@" mtr mtr-packet
install -m 0755 mtr mtr-packet "$PREFIX/bin"
