#!/bin/sh
# Run from a regular Termux session after installing mtr-rootless.
set -eu

: "${PREFIX:?Run this in the Termux app}"
if [ "$(id -u)" -eq 0 ]; then
    echo "Run this test as the ordinary Termux app user." >&2
    exit 2
fi

mtr="$PREFIX/bin/mtr"
packet="$PREFIX/bin/mtr-packet"
unset MTR_PACKET

printf 'Android %s, ABI %s\n' "$(/system/bin/getprop ro.build.version.release)" \
    "$(/system/bin/getprop ro.product.cpu.abi)"
id
cat /proc/self/attr/current
printf '\n'
grep -E '^(CapEff|Seccomp):' /proc/self/status
grep -Eq '^CapEff:[[:space:]]+0+$' /proc/self/status
"$mtr" -vv
"$mtr" -vv | grep -Eq 'ipinfo +yes'
"$mtr" --ipinfo 0,1 --help | grep -q -- --ipinfo

run_report() {
    family=$1
    target=$2
    shift 2
    "$mtr" "-$family" -n -r -c 2 -m 1 -G 1 "$@" -- "$target"
}

check_loopback() {
    printf '\nIPv%s UDP loopback to %s\n' "$1" "$3"
    reply=$(printf '1 check-support feature udp ip-version %s\n2 send-probe %s %s protocol udp port 65534 timeout 2\n' \
        "$1" "$2" "$3" | "$packet")
    printf '%s\n' "$reply"
    printf '%s\n' "$reply" | grep -Fxq '1 feature-support support ok'
    printf '%s\n' "$reply" | grep -Fq "2 reply $2 $3 round-trip-time "
    report=$(run_report "$1" "$3" -u)
    printf '%s\n' "$report"
    printf '%s\n' "$report" | awk -v target="$3" '$2 == target {found=1} END {exit !found}'
}

check_icmp() {
    printf '\nIPv%s ICMP loopback to %s\n' "$1" "$3"
    reply=$(printf '1 check-support feature icmp ip-version %s\n' "$1" | "$packet")
    printf '%s\n' "$reply"
    if [ "$reply" = '1 feature-support support no' ]; then
        return
    fi
    test "$reply" = '1 feature-support support ok'
    reply=$(printf '2 send-probe %s %s protocol icmp timeout 2\n' "$2" "$3" | "$packet")
    printf '%s\n' "$reply"
    printf '%s\n' "$reply" | grep -Fq "2 reply $2 $3 round-trip-time "
    report=$(run_report "$1" "$3")
    printf '%s\n' "$report"
    printf '%s\n' "$report" | awk -v target="$3" '$2 == target {found=1} END {exit !found}'
}

check_tcp() {
    printf '\nIPv%s TCP loopback to %s\n' "$1" "$3"
    reply=$(printf '1 check-support feature tcp ip-version %s\n2 send-probe %s %s protocol tcp port 65534 timeout 2\n' \
        "$1" "$2" "$3" | "$packet")
    printf '%s\n' "$reply"
    printf '%s\n' "$reply" | grep -Fxq '1 feature-support support ok'
    printf '%s\n' "$reply" | grep -Fq "2 reply $2 $3 round-trip-time "
}

check_first_hop() {
    printf '\nIPv%s %s first hop toward %s\n' "$1" "$3" "$2"
    report=$(run_report "$1" "$2" "$3")
    printf '%s\n' "$report"
    printf '%s\n' "$report" | awk '$1 == "1.|--" && $2 ~ /[.:]/ {found=1} END {exit !found}'
}

check_loopback 4 ip-4 127.0.0.1
check_loopback 6 ip-6 ::1
check_icmp 4 ip-4 127.0.0.1
check_icmp 6 ip-6 ::1
check_tcp 4 ip-4 127.0.0.1
check_tcp 6 ip-6 ::1
if [ -n "${1:-}" ]; then
    check_first_hop 4 "$1" -u
    check_first_hop 4 "$1" -T
fi
if [ -n "${2:-}" ]; then
    check_first_hop 6 "$2" -u
    check_first_hop 6 "$2" -T
fi
printf '\nTermux smoke checks passed.\n'
