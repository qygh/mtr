#!/data/data/com.termux/files/usr/bin/bash
# Execute from the test directory in a fresh Termux terminal.
set -euo pipefail
export LC_ALL=C.UTF-8
unset MTR_PACKET MTR_OPTIONS
test "$(id -u)" != 0
grep -Eq '^CapEff:[[:space:]]+0+$' /proc/self/status
# The host checks getenforce. Android denies this query to the app.
uname -r
dpkg -i ./mtr-rootless.deb
dpkg-query -W mtr-rootless
sha256sum "$PREFIX/bin/mtr" "$PREFIX/bin/mtr-packet"
bash ./termux-smoke.sh
MTR_TEST_BINARY="$PREFIX/bin/mtr" bash ./ipinfo.sh "$PWD/resolver.so"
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
            icmp) args=() ;;
            udp) args=(-u) ;;
            tcp) args=(-T) ;;
            udp-fixed) args=(-u -P 56111 -L 48111) ;;
            tcp-fixed) args=(-T -P 56110 -L 38000) ;;
        esac
        echo "IPv$family $mode"
        timeout 100 mtr "-$family" -n -r -c 2 -m 2 -G 2 -Z 2 "${args[@]}" "$peer" | tee report
        awk -v addr="$peer" '$1=="2.|--" && $2==addr && $3=="0.00%" && $4==2 {ok=1} END {exit !ok}' report
        if [[ $mode == tcp* && ${1:-} == --legacy-tcp ]]; then
            echo 'Checking only the TCP destination on this older kernel.'
            continue
        fi
        awk -v addr="$router" '$1=="1.|--" && $2==addr && $3=="0.00%" && $4==2 {ok=1} END {exit !ok}' report
    done
done
echo 'Checking an interactive curses session'
# Give the pseudo-terminal a defined size even during the app's first
# launch, and keep the test independent of the user's login shell.
export SHELL="$PREFIX/bin/bash" TERM=xterm-256color
timeout 60 script -q -e -c 'stty rows 30 cols 120 && exec mtr -4 -u -n -t -c 2 -m 1 -G 1 127.0.0.1' \
    curses.out </dev/null >/dev/null || {
        status=$?
        echo "Interactive check failed with status $status"
        if [ -e curses.out ]; then
            wc -c curses.out
            head -c 400 curses.out | cat -v
        fi
        exit "$status"
    }
grep -aq 127.0.0.1 curses.out
echo 'Termux acceptance passed'
