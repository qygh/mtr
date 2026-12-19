# Repeating ARM64 validation

The release package is `mtr-rootless-aarch64.deb`. Two complementary tests exercise it. A Termux app UID in the Android emulator tests the installed package under Android permissions. A Linux VM with Android's Bionic libraries tests the same executables on a recent ARM64 kernel and different page sizes. Neither environment requires a personal phone.

Use the **`wsl1-termux` branch** for these test tools. The additional ARM64 guest runner and 16 KiB test resolver were added after the `v0.96-rootless.2` product tag. They leave the shipped executables unchanged. See [release engineering](release.md) for build prerequisites.

## Inputs

From a clean checkout on x86-64 Linux, build the packages and test resolvers. For release validation replace the locally built ARM64 package with the verified download after comparing its contents. The resolver stays separate from the installed product.

```sh
export MTR_RELEASE_CACHE="$HOME/.cache/mtr-release"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/27.3.13750724"
bash packaging/termux/build-packages.sh packages
```

For a quick rebuild of just the test library alongside an existing package use

```sh
"$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang" \
    -fPIC -shared -Wl,-z,max-page-size=16384 test/ipinfo-resolver.c \
    -o packages/resolver-aarch64.so
```

## Android emulator

Use a fresh Android userdebug ARM64 AVD and the matching official [Termux 0.118.3 GitHub APK](https://github.com/termux/termux-app/releases/tag/v0.118.3). Launch the app and let it complete bootstrap. The release check used API 29, kernel 4.14.175 and SELinux enforcing. Set `serial` to the disposable emulator's serial from `adb devices`. Use a new emulator if the test network already exists. The setup script checks for an emulator and uses guest root only to create the test network.

```sh
set -eu
test "$(adb -s "$serial" shell getprop ro.kernel.qemu)" = 1
test "$(adb -s "$serial" shell getprop ro.product.cpu.abi)" = arm64-v8a
test "$(adb -s "$serial" shell getenforce)" = Enforcing
adb -s "$serial" shell -T 'su 0 sh -s' < test/android-route.sh
stage=$(mktemp -d)
cp packages/mtr-rootless-aarch64.deb "$stage/mtr-rootless.deb"
cp packages/resolver-aarch64.so "$stage/resolver.so"
cp test/termux-acceptance.sh test/termux-routes.sh test/termux-smoke.sh test/ipinfo.sh "$stage/"
tar -cf - -C "$stage" . | adb -s "$serial" shell -T \
    "run-as com.termux sh -c 'mkdir -p files/home/mtr-check && cd files/home/mtr-check && tar -xof -'"
```

From the Termux terminal run `cd ~/mtr-check && bash termux-acceptance.sh --legacy-tcp`. Alternatively, the following host command executes as the Termux app UID with Android's `run-as` domain. This was the method used on ARM64. The interactive app domain has additional restrictions. The x86-64 CI job exercises those restrictions in the terminal.

```sh
adb -s "$serial" shell -T "run-as com.termux sh -c '
    export HOME=/data/data/com.termux/files/home PREFIX=/data/data/com.termux/files/usr TERM=xterm-256color
    export PATH=\$PREFIX/bin:/system/bin
    cd files/home/mtr-check && exec \$PREFIX/bin/bash termux-acceptance.sh --legacy-tcp'"
```

Omit `--legacy-tcp` on a current kernel. That option relaxes only the TCP first-hop assertion for kernels known to omit the ICMP sender. The destination and both ICMP and UDP hops must still pass. The script also verifies zero effective capabilities, package installation, both loopback families, IP information and an interactive curses session. Check the executable digests against the extracted package. Discard the AVD when finished.

## ARM64 Linux with the Android runtime

This is a separate kernel and ABI check. The guest has no external network adapter, Android framework, app sandbox or generated Android linker configuration. The Android 16 linker can warn about the missing `/linkerconfig/ld.config.txt` and use its default library paths. A pass establishes that the released ELF files load and the expected socket errors reach the unprivileged helper on that kernel.

1. Install `qemu-system-aarch64`, GNU cpio, gzip, xz-utils and dpkg-deb on the host. QEMU runs with TCG. Hardware acceleration is unnecessary.
2. Extract matching Debian 13 **arm64** packages into an empty `sysroot` with `dpkg-deb -x`. Use a verified Debian repository. Include `busybox-static`, `dash`, `iproute2`, `util-linux`, `libc6`, `libbpf1`, `libelf1t64`, `libmnl0`, `libcap2`, `libcap-ng0`, `libselinux1`, `libpcre2-8-0`, `libzstd1` and `zlib1g`. Extract the actual kernel packages and matching modules. The tested kernel releases were `6.12.117+deb13-cloud-arm64` (4 KiB) and `6.12.117+deb13-arm64-16k` (16 KiB). Set the second argument below to the suffix of the matching `boot/vmlinuz-*` file. The script expects the Debian `veth.ko.xz` module.
3. Supply `linker64`, `libc.so`, `libm.so` and `libdl.so` from the corresponding Android ARM64 runtime in a flat directory. The 4 KiB run used the Android 10 AVD's `/apex/com.android.runtime/bin/linker64` and `/apex/com.android.runtime/lib64/bionic/`. The 16 KiB run used the same files from the Android 16 AOSP Automated Test Device image (`system-images;android-36;aosp_atd;arm64-v8a`, revision 1). They are available as `bin/linker64` and `lib64/bionic/*.so` in the runtime APEX payload. Use `readelf -lW` to check for `0x4000` alignment on every LOAD segment for 16 KiB. Keep these external runtime files out of the repository.
4. Extract the matching Termux library from the verified dependency cache. Run both guests with the same package. Substitute actual kernel release strings as needed.

```sh
for deb in "$MTR_RELEASE_CACHE"/termux/*_aarch64.deb; do
    dpkg-deb -x "$deb" termux-libs
done
lib=termux-libs/data/data/com.termux/files/usr/lib/libncursesw.so.6
bash test/arm64-bionic.sh sysroot 6.12.117+deb13-cloud-arm64 bionic4 "$lib" packages
bash test/arm64-bionic.sh sysroot 6.12.117+deb13-arm64-16k bionic16 "$lib" packages
```

The guest creates temporary router and peer namespaces, then drops to UID 10101 and clears all capabilities. Check `KernelPageSize` and the hashes of both executables. The shared route checks require two replies per hop for IPv4 and IPv6 ICMP, UDP, TCP and the selected-port UDP and TCP cases. The local DNS fixture and guest must exit successfully. The host removes the temporary boot files. Record results and versions without retaining private traces or full logs.
