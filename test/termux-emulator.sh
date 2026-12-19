#!/bin/bash
# Host-side test on x86-64 Linux with KVM. Creates a private, disposable AVD.
set -euo pipefail
: "${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
test -r /dev/kvm && test -w /dev/kvm || { echo 'KVM access is required' >&2; exit 1; }
src=$(cd "$(dirname "$0")/.." && pwd)
packages=$(realpath "$1")
work=$(mktemp -d)
export ANDROID_AVD_HOME=$work/avd
export PATH=$ANDROID_HOME/platform-tools:$ANDROID_HOME/emulator:$ANDROID_HOME/cmdline-tools/latest/bin:$PATH
mkdir -p "$ANDROID_AVD_HOME" "$work/check"
cd "$work"
serial=emulator-5572
guest() { adb -s "$serial" "$@"; }
adb start-server
if adb devices | grep -q "^$serial[[:space:]]"; then
    echo "Emulator port 5572 is busy" >&2
    exit 1
fi
curl -fsSL --retry 3 -o termux.apk \
    'https://github.com/termux/termux-app/releases/download/v0.118.3/termux-app_v0.118.3%2Bgithub-debug_x86_64.apk'
echo '3550e61f4d9eb49b712fd1bd9519dc37085a4d8eb597c57a340f0a64859b7144  termux.apk' | sha256sum -c -
echo no | avdmanager create avd -n mtr-test -k 'system-images;android-34;default;x86_64'
emulator -avd mtr-test -port 5572 -accel on -gpu swiftshader -no-window -no-audio \
    -no-snapshot -no-boot-anim > emulator.log 2>&1 &
pid=$!
cleanup() {
    status=$?
    if (( status )); then tail -n 15 emulator.log; fi
    if kill -0 "$pid" 2>/dev/null; then
        guest emu kill >/dev/null 2>&1 || kill "$pid" || true
        wait "$pid" || true
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT
timeout 120 adb -s "$serial" wait-for-device
for n in {1..90}; do
    if [[ $(guest shell getprop sys.boot_completed) = 1 ]]; then break; fi
    sleep 2
done
test "$(guest shell getprop sys.boot_completed)" = 1
test "$(guest shell getprop ro.kernel.qemu)" = 1
test "$(guest shell getprop ro.product.cpu.abi)" = x86_64
test "$(guest shell getenforce)" = Enforcing
guest shell -T 'su 0 sh -s' < "$src/test/android-route.sh"
guest install -g termux.apk
cp "$packages/mtr-rootless-x86_64.deb" check/mtr-rootless.deb
cp "$packages/resolver-x86_64.so" check/resolver.so
cp "$src"/test/{termux-acceptance,termux-smoke,termux-routes,ipinfo}.sh check/
tar -cf - -C check . |
    guest shell -T "run-as com.termux sh -c 'mkdir -p files/home/check && cd files/home/check && tar -xof -'"
# Stage the script as the app UID. Let Termux bootstrap itself and run it
# from the actual interactive shell (and its Android sandbox).
guest shell -T "run-as com.termux sh -c 'set -C; cat > files/home/.bashrc'" <<'BOOT'
if [ -t 0 ] && [ ! -f "$HOME/check/started" ]; then
    cd "$HOME/check" || exit 1
    touch started
    bash termux-acceptance.sh > result 2>&1
    echo "$?" > status
fi
BOOT
guest shell wm dismiss-keyguard
guest shell am start -n com.termux/.app.TermuxActivity
for n in {1..120}; do
    if guest shell run-as com.termux test -s files/home/check/status; then break; fi
    sleep 2
done
guest shell run-as com.termux cat files/home/check/result | tr -d '\000' | tee result
grep -q 'u:r:untrusted_app' result
test "$(guest shell getenforce)" = Enforcing
test "$(guest shell run-as com.termux cat files/home/check/status)" = 0
