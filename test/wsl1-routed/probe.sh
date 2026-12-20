#!/bin/sh
# Run the installed launcher inside WSL1. Keep all targets on the private lab.
set -eu
export PATH=/bin:/usr/bin
unset MTR_OPTIONS MTR_PACKET
test "$(id -u)" = 1000
# Check the Windows identity across the same interop boundary as the helper.
# Do not print account names or SIDs into the workflow logs.
whoami=/mnt/c/Windows/System32/whoami.exe
account=$("$whoami" /user /fo csv /nh)
groups=$("$whoami" /groups /fo csv /nh)
printf '%s\n' "$account" | grep -Fq "\"$2\""
printf '%s\n' "$groups" | grep -Fq '"S-1-5-32-545"'
if printf '%s\n' "$groups" | grep -Fq '"S-1-5-32-544"'; then
    echo 'Windows interop unexpectedly has Administrators membership'
    exit 1
fi
echo 'WSL1 interop matches the standard Windows account without Administrators membership'
cd "$1"
echo "Kernel $(uname -r), uid $(id -u)"
./mtr-wsl1 --version
failed=0
for family in 4 6; do
    if [ "$family" = 4 ]; then
        first=192.0.2.1
        second=198.51.100.2
        dest=203.0.113.2
    else
        first=2001:db8:1::1
        second=2001:db8:2::2
        dest=2001:db8:3::2
    fi
    for mode in icmp udp tcp udp-fixed tcp-open; do
        case "$mode" in
            icmp) set -- ;;
            udp) set -- -u ;;
            tcp) set -- -T ;;
            udp-fixed) set -- -u -P 56111 -L 48111 ;;
            tcp-open) set -- -T -P 8080 -L 38000 ;;
        esac
        echo "IPv$family $mode"
        if ! report=$(./mtr-wsl1 "-$family" -n -r -c 3 -m 3 -G 2 -Z 3 "$@" "$dest"); then
            echo "Probe command failed"
            failed=1
        fi
        printf '%s\n' "$report"
        if ! printf '%s\n' "$report" | awk -v a="$first" -v b="$second" -v c="$dest" '
            $1=="1.|--" && $2==a && $3=="0.00%" && $4==3 {one=1}
            $1=="2.|--" && $2==b && $3=="0.00%" && $4==3 {two=1}
            $1=="3.|--" && $2==c && $3=="0.00%" && $4==3 {three=1}
            END {exit !(one && two && three)}'; then
            echo "Incomplete IPv$family $mode trace"
            failed=1
        fi
    done
done
exit "$failed"
