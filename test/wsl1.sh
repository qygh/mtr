#!/bin/sh
# Run in WSL1 as an ordinary user. Pass the extracted bundle directory.
set -eu
export PATH=/bin:/usr/bin
unset MTR_OPTIONS MTR_PACKET
test "$(id -u)" != 0
cd "$1"
uname -r
./mtr-wsl1 -vv
./mtr-wsl1 -vv | grep -Eq 'ipinfo +yes'
version=$(./mtr --version | awk 'NR == 1 { print $2 }')
result=$(printf '1 check-support feature version\n' | ./mtr-packet-win32.exe)
test "$result" = "1 feature-support support $version"
for family in 4 6; do
    if [ "$family" = 4 ]; then address=127.0.0.1; else address=::1; fi
    for transport in icmp udp tcp; do
        case $transport in
            icmp) set -- ;;
            udp) set -- -u -P 56111 -L 48111 ;;
            tcp) set -- -T -P 56110 -L 38000 ;;
        esac
        echo "IPv$family $transport"
        # Allow time for providers that enforce SYN retransmission.
        grace=2
        if [ "$transport" = tcp ]; then grace=5; fi
        report=$(./mtr-wsl1 "-$family" -n -r -c 2 -m 1 -G "$grace" -Z 5 "$@" "$address")
        printf '%s\n' "$report"
        printf '%s\n' "$report" | awk -v target="$address" \
            '$2==target && $3=="0.00%" && $4==2 {found=1} END {exit !found}'
    done
done
if [ -f /tests/resolver.so ]; then
    MTR_TEST_BINARY=./mtr-wsl1 sh /tests/ipinfo.sh /tests/resolver.so
fi
echo 'WSL1 checks passed'
