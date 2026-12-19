#!/bin/bash
# Run the Android binaries with Bionic on an isolated ARM64 Linux kernel.
# This tests the kernel and ABI. Use termux-emulator.sh to test the app.
set -euo pipefail
if [[ $# != 5 ]]; then
    echo "Usage: $0 SYSROOT KERNEL_RELEASE BIONIC_DIR NCURSES_LIB PACKAGES" >&2
    exit 2
fi
sysroot=$(realpath "$1")
kernel=$2
bionic=$(realpath "$3")
curses=$(realpath "$4")
packages=$(realpath "$5")
src=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
umask 022
root=$work/root
libs=$sysroot/usr/lib/aarch64-linux-gnu
mkdir -p "$root"/{bin,sbin,dev,proc,sys,run,tmp,etc,var,lib/aarch64-linux-gnu,system/bin,system/lib64}
ln -s /run "$root/var/run"
ln -s busybox "$root/bin/sh"
install -m 0755 "$sysroot/usr/bin/"{busybox,dash} "$root/bin/"
install -m 0755 "$sysroot/usr/bin/"{ip,setpriv} "$root/sbin/"
install -m 0755 "$libs/ld-linux-aarch64.so.1" "$root/lib/"
install -m 0755 "$libs"/{libc.so.6,libbpf.so.1,libelf.so.1,libmnl.so.0,libz.so.1,libzstd.so.1} \
    "$libs"/{libcap.so.2,libcap-ng.so.0,libselinux.so.1,libpcre2-8.so.0} "$root/lib/aarch64-linux-gnu/"
xzcat "$sysroot/usr/lib/modules/$kernel/kernel/drivers/net/veth.ko.xz" > "$root/veth.ko"
install -m 0755 "$bionic/linker64" "$root/system/bin/"
install -m 0755 "$bionic"/{libc,libdl,libm}.so "$root/system/lib64/"
dpkg-deb -x "$packages/mtr-rootless-aarch64.deb" "$root"
install -Dm 0755 "$curses" "$root/data/data/com.termux/files/usr/lib/libncursesw.so.6"
install -m 0755 "$packages/resolver-aarch64.so" "$root/resolver.so"
install -m 0644 "$src"/{android-route,termux-routes,ipinfo}.sh "$root/"
cat > "$root/init" <<'INIT'
#!/bin/sh
set -eu
test "$$" = 1
export PATH=/sbin:/bin
/bin/busybox --install -s /bin
mount -t devtmpfs devtmpfs /dev
mount -t sysfs sysfs /sys
mount -t proc proc /proc
mount -t tmpfs tmpfs /run
chmod 1777 /tmp
exec >/dev/console 2>&1
trap 'echo "guest-status=$?"; poweroff -f' EXIT
uname -mr
grep -m 1 KernelPageSize /proc/self/smaps
/sbin/ip link set lo up
echo '0 65535' > /proc/sys/net/ipv4/ping_group_range
insmod /veth.ko
# BusyBox ash can prefer its built-in ip over iproute2 even with /sbin first.
/bin/dash /android-route.sh
/sbin/setpriv --reuid 10101 --regid 10101 --clear-groups \
    --bounding-set=-all --inh-caps=-all --ambient-caps=-all /bin/sh /app.sh
INIT
cat > "$root/app.sh" <<'APP'
#!/bin/sh
set -eu
export PREFIX=/data/data/com.termux/files/usr HOME=/tmp
export PATH=$PREFIX/bin:/bin MTR_PACKET=$PREFIX/bin/mtr-packet
cd "$HOME"
id
grep '^CapEff:' /proc/self/status
sha256sum "$PREFIX/bin/mtr" "$MTR_PACKET"
mtr -vv
sh /termux-routes.sh
MTR_TEST_BINARY="$PREFIX/bin/mtr" sh /ipinfo.sh /resolver.so
APP
chmod 0755 "$root/init"
chmod 0644 "$root/app.sh"
(cd "$root" && find . -print0 | cpio --quiet -0 -o --owner=0:0 --format=newc | gzip -1 > "$work/initrd.gz")
timeout 240 qemu-system-aarch64 -M virt -cpu max -smp 2 -accel tcg -m 512 \
    -nic none -no-reboot -display none -nodefaults -serial stdio -monitor none \
    -kernel "$sysroot/boot/vmlinuz-$kernel" -initrd "$work/initrd.gz" \
    -append 'console=ttyAMA0 quiet panic=1 loglevel=3 mtr_test_guest=1' 2>&1 |
    tr -d '\r' | tee "$work/console"
grep -qx 'IP information checks passed' "$work/console"
grep -qx 'guest-status=0' "$work/console"
