# Rootless Termux specification

## Install from the release

Open a regular session in the standard Termux app. Run `dpkg --print-architecture` to identify your package. Use `mtr-rootless-aarch64.deb` for ARM64 or `mtr-rootless-x86_64.deb` for x86-64. [GitHub release downloads](https://github.com/qygh/mtr/releases/tag/v0.96-rootless.1)

Run the following commands in Termux. If `curl` is missing, install it with `pkg install curl` first.

```sh
mkdir -p "$HOME/mtr-release"
cd "$HOME/mtr-release"
release=https://github.com/qygh/mtr/releases/download/v0.96-rootless.1
package="mtr-rootless-$(dpkg --print-architecture).deb"

curl -fLO "$release/$package" &&
curl -fLO "$release/SHA256SUMS" &&
sha256sum --check --ignore-missing SHA256SUMS &&
apt install "./$package"
```

`apt` installs the ncurses dependency. If the package manager reports a conflict with Termux's standard `mtr` package, remove it with `apt remove mtr` and repeat the installation. Both packages install the same commands.

Check that the installed frontend runs and can reach both loopback addresses with UDP probes:

```sh
mtr --version
mtr -4 -n -u -r -c 3 127.0.0.1
mtr -6 -n -u -r -c 3 ::1
```

To try ICMP, repeat the commands without `-u`. ICMP requires a usable ping socket for the selected address family.

## Scope and socket behavior

Build the terminal frontend and the shared Unix `mtr-packet` helper for the standard `com.termux` app on `aarch64` and `x86_64`. The supported probe modes are IPv4 and IPv6 ICMP and UDP. A supported mode must show real hop addresses and RTT, identify destination arrival, and report a timeout when a probe gets no response. Use ordinary executable permissions. Running MTR must require no root, setuid, or Linux capabilities.

- Negotiate protocol and address family independently. When raw sockets are unavailable, try datagram sockets with `IP_RECVERR` or `IPV6_RECVERR`. Check that `recvmsg(MSG_ERRQUEUE)` works before advertising a datagram mode. An empty queue should return `EAGAIN` or `EWOULDBLOCK`.
- For ICMP datagrams, match echo replies using the identifier the kernel assigns to the ping socket. Read hop errors from the socket's error queue.
- For UDP, associate queued ICMP errors with the original probe. Use the ICMP sender for the displayed hop. TTL or hop-limit expiry indicates an intermediate hop. A port-unreachable reply from the destination indicates arrival. Ordinary UDP payloads do not count as hop replies.
- Keep socket handling in the Unix helper and use runtime capability checks for kernel differences. Termux's prefix and ncurses linkage belong in the build and packaging steps. The packaged build disables GTK, ASN/IP information, and JSON output.

## Build in the app

To build from the checkout in Termux instead, run:

```sh
pkg install clang make autoconf automake pkg-config ncurses
sh packaging/termux/build.sh -j2
```

The script installs `mtr` and `mtr-packet` into `$PREFIX/bin` with mode `0755`. It explicitly sets a runpath to `$PREFIX/lib` for ncurses.

## Cross-build the package on Linux

The validated builds used Android NDK r27d targeting API 24 and the official Termux `ncurses` and `ncurses-ui-libs` packages for the target architecture. Both Termux dependencies were version `6.6.20260307+really6.5.20250830`. API 24 is the compile target. Runtime coverage is listed in the [validation record](portability.md#validation-record). [Android NDK downloads](https://developer.android.com/ndk/downloads) · [Termux ncurses packages](https://packages.termux.dev/apt/termux-main/pool/main/n/ncurses/)

Install the Linux build prerequisites from the [regression commands](portability.md#linux-regression-commands) and `dpkg-deb`. From a clean source checkout on x86-64 Linux, set `ANDROID_NDK_HOME` to the unpacked NDK directory. Set `NCURSES_DEB` and `NCURSES_UI_LIBS_DEB` to the absolute paths of the matching Termux packages. The example builds `aarch64`. For x86-64 use `arch=x86_64` and the x86-64 dependencies.

```sh
set -eu
arch=aarch64
src=$PWD
work=$(mktemp -d)
build="$work/build"
deps="$work/termux-deps"
prefix=/data/data/com.termux/files/usr
tools="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin"
triple="$arch-linux-android"
libs="$deps$prefix/lib"

mkdir -p "$build" "$deps"
dpkg-deb -x "$NCURSES_DEB" "$deps"
dpkg-deb -x "$NCURSES_UI_LIBS_DEB" "$deps"
./bootstrap.sh
(
    cd "$build"
    CC="$tools/${triple}24-clang" AR="$tools/llvm-ar" RANLIB="$tools/llvm-ranlib" \
    CPPFLAGS="-I$deps$prefix/include" \
    LDFLAGS="-L$libs -Wl,-rpath,$prefix/lib -Wl,-z,max-page-size=16384" \
    PKG_CONFIG_LIBDIR="$libs/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$deps" \
    "$src/configure" --build=x86_64-pc-linux-gnu --host="$triple" \
        --prefix="$prefix" --without-gtk --without-ipinfo --without-jansson
    make -j2 mtr mtr-packet
)
sh packaging/termux/package.sh "$build" "$arch" "mtr-rootless-$arch.deb"
```

Check the package contents with `dpkg-deb -c`. Debian's host `dpkg-deb` can warn about the underscore in `x86_64`. Keep the Termux spelling because it needs to match the app's `dpkg --print-architecture`. Use the NDK's `llvm-readelf -l -d` on both executables to check the Android interpreter, dependency names, runpath, and load segment alignment. The link flag requests 16 KiB segment alignment. Validate on a 16 KiB guest or device before claiming runtime support for that page size.

## Acceptance in an emulator or on a device

For emulator coverage, use an Android SDK system image that matches the package. The validated default images were `system-images;android-29;default;arm64-v8a` (revision 8) and `system-images;android-30;default;x86_64` (revision 10). The APK was Termux 0.118.3 from the official release, with ABI `arm64-v8a` or `x86_64` as appropriate. [Termux release](https://github.com/termux/termux-app/releases/tag/v0.118.3)

Install the matching `.deb` from inside the app. Keep SELinux enforcing. Run the test in an ordinary Termux terminal so it exercises Android's app sandbox. The smoke script checks for a non-root app user and zero effective capabilities, confirms IPv4 and IPv6 UDP destination replies, and exercises ICMP loopback when the helper advertises support. For an acceptance run, verify that both ICMP tests report replies.

```sh
sh test/termux-smoke.sh
```

Use a dual-stack two-hop fixture with a forwarding router and a destination. The emulator tests used two Linux network namespaces in the Android guest. One virtual Ethernet pair joined the guest to the router namespace and another joined the router to the destination namespace. Give each link its own subnet from the documentation address ranges. Enable IPv4 and IPv6 forwarding in the router namespace and set the peer's default routes through the router. After Android's network service starts, add destination-specific routing rules in the guest for both test addresses, using a dedicated table with a link route to the router and a host route via it. Keep the fixture isolated from the public network and the emulator's privileged setup outside the Termux test session.

Set `target4` and `target6` to the fixture's destination addresses and run:

```sh
mtr -4 -n -r -c 3 "$target4"
mtr -4 -n -u -r -c 3 "$target4"
mtr -6 -n -r -c 3 "$target6"
mtr -6 -n -u -r -c 3 "$target6"
mtr -4 -n "$target4"
```

All four reports should show the router at hop one and the destination at hop two. The interactive display should update and exit with `q`. The smoke script also accepts the two destinations as positional arguments to check the first UDP hop. Record the architecture, Android and Termux versions, tested package revision, and pass or fail outcomes in the validation record. Keep raw output and any user-supplied addresses out of Git.
