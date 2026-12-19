#!/system/bin/sh
# Create an isolated two-hop route in a disposable Android or ARM64 test guest.
# Only the lab setup runs as root. The app uses its own UID.
set -eu
if [ "$(id -u)" != 0 ]; then
    echo 'Network setup must run as the guest setup UID' >&2
    exit 1
fi
if ! grep -qw 'mtr_test_guest=1' /proc/cmdline &&
   ! { command -v getprop >/dev/null && [ "$(getprop ro.kernel.qemu)" = 1 ]; }; then
    echo 'Expected a disposable emulator' >&2
    exit 1
fi
if ip link show mtrtest0 >/dev/null 2>&1 || ip rule | grep -q 'lookup 1900'; then
    echo 'Start with a fresh emulator' >&2
    exit 1
fi
ip netns add mtrrouter
ip netns add mtrpeer
ip link add mtrtest0 type veth peer name mtrroute0
ip link set mtrroute0 netns mtrrouter
ip link add mtrroute1 type veth peer name mtrpeer0
ip link set mtrroute1 netns mtrrouter
ip link set mtrpeer0 netns mtrpeer
ip addr add 192.0.2.2/30 dev mtrtest0
ip -6 addr add 2001:db8:1::2/64 dev mtrtest0 nodad
ip link set mtrtest0 up
ip -n mtrrouter link set lo up
ip -n mtrrouter link set mtrroute0 up
ip -n mtrrouter link set mtrroute1 up
ip -n mtrrouter addr add 192.0.2.1/30 dev mtrroute0
ip -n mtrrouter addr add 198.51.100.1/30 dev mtrroute1
ip -n mtrrouter -6 addr add 2001:db8:1::1/64 dev mtrroute0 nodad
ip -n mtrrouter -6 addr add 2001:db8:2::1/64 dev mtrroute1 nodad
ip -n mtrpeer link set lo up
ip -n mtrpeer link set mtrpeer0 up
ip -n mtrpeer addr add 198.51.100.2/30 dev mtrpeer0
ip -n mtrpeer -6 addr add 2001:db8:2::2/64 dev mtrpeer0 nodad
ip -n mtrpeer route add default via 198.51.100.1
ip -n mtrpeer -6 route add default via 2001:db8:2::1
ip netns exec mtrrouter sh -c 'echo 1 > /proc/sys/net/ipv4/ip_forward; echo 1 > /proc/sys/net/ipv6/conf/all/forwarding'
ip route add 192.0.2.0/30 dev mtrtest0 table 1900
ip route add 198.51.100.2/32 via 192.0.2.1 dev mtrtest0 table 1900
ip rule add pref 9000 to 198.51.100.2/32 lookup 1900
ip -6 route add 2001:db8:1::/64 dev mtrtest0 table 1900
ip -6 route add 2001:db8:2::2/128 via 2001:db8:1::1 dev mtrtest0 table 1900
ip -6 rule add pref 9000 to 2001:db8:2::2/128 lookup 1900

ip route get 198.51.100.2 | grep mtrtest0
ip -6 route get 2001:db8:2::2 | grep mtrtest0
