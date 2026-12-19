# Rootless Termux specification

## Install from the release

Use a regular terminal in the standard `com.termux` app. The [v0.96-rootless.2 release](https://github.com/qygh/mtr/releases/tag/v0.96-rootless.2) provides `mtr-rootless-aarch64.deb` for ARM64 and `mtr-rootless-x86_64.deb` for x86-64. Both packages install the frontend and the Unix helper. No root, setuid bit or file capabilities are needed.

Run these commands in Termux. Install `curl` with `pkg install curl` first if necessary.

```sh
dpkg --print-architecture
mkdir -p "$HOME/mtr-release-2"
cd "$HOME/mtr-release-2"
release=https://github.com/qygh/mtr/releases/download/v0.96-rootless.2
package="mtr-rootless-$(dpkg --print-architecture).deb"
curl -fLO "$release/$package" &&
curl -fLO "$release/SHA256SUMS" &&
grep -F "  $package" SHA256SUMS | sha256sum --check - &&
apt install "./$package"
```

`apt` installs ncurses and upgrades the earlier `mtr-rootless` package to `0.96+rootless.2`. If you already have Termux's standard `mtr` installed, review the conflict before replacing it. Both packages supply the same command names. To return to the distribution build, remove `mtr-rootless` and install `mtr`.

```sh
mtr -vv
mtr -4 -n -r -c 2 127.0.0.1
mtr -6 -n -r -c 2 -u ::1
mtr -4 -n -r -c 2 -T -P 56110 127.0.0.1
mtr -6 -n -r -c 2 -T -P 56110 ::1
```

Check for `ipinfo yes` and a destination in each report. If ping sockets are denied, use `-u` or `-T`. A closed UDP port normally produces a reply. An open UDP service may be silent. A permitted TCP connection or a refusal identifies the destination. For IP and AS lookups see [IP information](portability.md#ip-information).

## Scope and socket behavior

Termux uses the same terminal UI and Unix helper as Linux. Packaging supplies the standard app prefix, Android toolchain and library paths. There is no Android-specific probe implementation. Negotiate the protocol independently for each family.

- Keep the Unix raw-socket path on hosts that permit it. Otherwise check for a usable per-socket error queue with `IP_RECVERR` or `IPV6_RECVERR` and `recvmsg(MSG_ERRQUEUE)`. A nonblocking read of an empty queue normally returns `EAGAIN` or `EWOULDBLOCK`. An unsupported facility disables that transport.
- For ICMP, use a permitted ping socket. Match echo replies with the kernel-assigned identifier. TTL or hop-limit errors arrive in the error queue.
- For UDP, use datagrams. Increasing destination ports normally identify probes. With a fixed `-P`, the router must quote the two-byte sequence at the start of the UDP payload. `-L` selects the local port. Count port unreachable from the original destination as arrival. Ignore ordinary UDP payloads.
- For TCP, give each nonblocking connection a socket and a unique source port. `-P` selects the destination port and `-L` seeds the sequence of source ports. Check queued ICMP errors before reading `SO_ERROR`. Validate the original address and quoted TCP ports and use the ICMP sender as the hop. Report timeouts and errors without a usable sender as missing replies.
- Older kernels can accept the TCP socket option yet omit ICMP metadata. On the tested Android 10 ARM64 kernel (4.14), TCP identified the destination but left the router unknown. On Android 14 x86-64 (6.1), TCP identified both hops. The kernel determines whether MTR receives this information. Switch to UDP or ICMP for intermediate hops if the TCP path shows `???`. MTR does not substitute a different protocol's route.
- The requested ICMP or UDP size includes headers supplied by the kernel. UDP reserves two bytes for matching. TCP SYN sizes and data are kernel-controlled. `-a` requests a source address. Binding to a named device can be restricted by Android. Ordinary app sessions do not provide privileged marks, raw ICMP extensions or reliable SCTP support.

## Build in the app

This route writes `mtr` and `mtr-packet` into `$PREFIX/bin` with mode `0755`. Avoid overwriting files managed by an installed package. From a fresh Termux shell, install the build tools and build from Git.

```sh
pkg install git clang make autoconf automake pkg-config ncurses
git clone --branch wsl1-termux https://github.com/qygh/mtr.git
cd mtr
sh packaging/termux/build.sh -j2
mtr -vv
sh test/termux-smoke.sh
```

With the prepared `mtr-0.96-rootless.2.tar.gz` release, install `clang make pkg-config ncurses`, extract the tarball and run the last three commands from `mtr-0.96-rootless.2/`. The tarball already includes `configure`.

The script enables IP information and sets the ncurses runpath to `$PREFIX/lib`. The terminal builds omit GTK and Jansson.

## Cross-build the package on Linux

Install the [Linux prerequisites](portability.md#linux-regression-commands), `curl`, `dpkg-deb` and [Android NDK r27d](https://developer.android.com/ndk/downloads) on an x86-64 host. Start from an unconfigured source checkout or the prepared release tarball. Set the NDK path and run the release builder.

```sh
export ANDROID_NDK_HOME=/absolute/path/to/android-ndk-r27d
bash packaging/termux/build-packages.sh "$PWD/packages"
```

The script downloads the target architecture's `ncurses` and `ncurses-ui-libs` packages from the Termux repository and verifies the pinned hashes in `packaging/release/termux.sha256`. It builds for Android API 24, checks features, runpaths and 16 KiB ELF alignment, and writes both `.deb` files plus two test-only resolver libraries. The resolver libraries stay out of releases. Debian's host tools can warn about the underscore in `x86_64`. The package must match the app's `dpkg --print-architecture`.

For a single package, point `ncurses_deb` and `ui_deb` to the matching Termux packages and run the following from the same clean source.

```sh
arch=aarch64
sh packaging/termux/cross-build.sh "$arch" "$ncurses_deb" "$ui_deb" "$PWD/mtr-rootless-$arch.deb"
dpkg-deb -c "./mtr-rootless-$arch.deb"
```

API 24 is the compilation target. Runtime coverage is listed in the [validation record](portability.md#validation-record). The released ARM64 binaries also passed on an isolated 16 KiB Linux kernel with Android 16 libraries. A complete Android app test on a 16 KiB device remains open.

## Acceptance

Run `sh test/termux-smoke.sh` inside a regular app session. It checks the process identity and capabilities, IP information build options and both address families. With two controlled routed destinations as arguments it also checks the first UDP and TCP hop.

For the automated x86-64 test, provide KVM, `ANDROID_HOME`, the Android SDK command-line tools, platform tools, emulator and `system-images;android-34;default;x86_64`. Run `bash test/termux-emulator.sh "$PWD/packages"` from the checkout. The script creates and removes a disposable virtual device, verifies the official [Termux 0.118.3 APK](https://github.com/termux/termux-app/releases/tag/v0.118.3), and launches the test from the app's interactive shell. It checks SELinux enforcement from the host and the app domain and zero capabilities from inside Termux.

The privileged lab script `test/android-route.sh` runs only inside a fresh userdebug emulator. It builds two isolated namespaces, a router and a peer, joined by virtual Ethernet. Only the documentation destinations use the test routing table. Termux itself runs unprivileged. The app test `test/termux-acceptance.sh` installs the package, tests IP information using the local resolver fixture, checks both hops for ICMP, UDP and TCP with both default and selected ports, and exercises curses.

For an older ARM64 emulator, use an ARM64 system image, the official ARM64 APK and the matching package and resolver. The app-side test accepts `--legacy-tcp` to require only destination arrival for TCP on a known older kernel. It still requires both hops for ICMP and UDP. See [ARM64 validation](arm64-validation.md) for the app and the separate 4 KiB and 16 KiB Linux guest checks. Record the kernel, ABI, app version and coverage without storing device logs or user-supplied addresses.
