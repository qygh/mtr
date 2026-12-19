#!/bin/sh
# Run only inside the isolated guest configured by android-route.sh.
set -eu
test "$(id -u)" != 0
grep -Eq '^CapEff:[[:space:]]+0+$' /proc/self/status
legacy=no
if [ "$#" = 1 ] && [ "$1" = --legacy-tcp ]; then
    legacy=yes
elif [ "$#" != 0 ]; then
    echo 'Usage: termux-routes.sh [--legacy-tcp]' >&2
    exit 2
fi
for family in 4 6; do
    if [ "$family" = 4 ]; then
        router=192.0.2.1
        peer=198.51.100.2
    else
        router=2001:db8:1::1
        peer=2001:db8:2::2
    fi
    for mode in icmp udp tcp udp-fixed tcp-fixed; do
        case "$mode" in
            icmp) set -- ;;
            udp) set -- -u ;;
            tcp) set -- -T ;;
            udp-fixed) set -- -u -P 56111 -L 48111 ;;
            tcp-fixed) set -- -T -P 56110 -L 38000 ;;
        esac
        echo "IPv$family $mode"
        report=$(timeout 100 mtr "-$family" -n -r -c 2 -m 2 -G 2 -Z 2 "$@" "$peer")
        printf '%s\n' "$report"
        printf '%s\n' "$report" | awk -v addr="$peer" \
            '$1=="2.|--" && $2==addr && $3=="0.00%" && $4==2 {ok=1} END {exit !ok}'
        case "$mode-$legacy" in
            tcp*-yes)
                echo 'Checking only the TCP destination on this older kernel.'
                continue ;;
        esac
        printf '%s\n' "$report" | awk -v addr="$router" \
            '$1=="1.|--" && $2==addr && $3=="0.00%" && $4==2 {ok=1} END {exit !ok}'
    done
done
