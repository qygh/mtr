#!/bin/sh
# The optional argument is a precompiled resolver for tests inside Termux.
set -eu
mtr=${MTR_TEST_BINARY:-./mtr}
if ! "$mtr" --help | grep -q -- --ipinfo; then
    exit 77
fi
if [ "$#" -eq 1 ]; then
    resolver=$1
else
    [ "$(uname -s)" = Linux ] || exit 77
    work=$(mktemp -d)
    trap 'rm -rf -- "$work"' EXIT
    resolver="$work/ipinfo-resolver.so"
    ${CC:-cc} -fPIC -shared -o "$resolver" "$(dirname "$0")/ipinfo-resolver.c"
fi
test -r "$resolver"

lookup() {
    LD_PRELOAD="$resolver" "$mtr" -n -r -w -m 1 -c 1 -G 1 "$@"
}

result=$(lookup -4 --ipinfo 0,1,2,3,4 --ipinfo_provider4 mtr.test 127.0.0.1)
echo "$result" | grep -Eq 'AS64512 +192.0.2.0/24 +ZZ +example +2020-01-01'
result=$(lookup -4 --aslookup --ipinfo_provider4 invalid.test 127.0.0.1)
echo "$result" | grep -Fq 'AS???'
result=$(lookup -4 --aslookup --ipinfo_provider4 control.test 127.0.0.1)
echo "$result" | grep -Fq 'AS???'
result=$(lookup -4 -y 0,2 --ipinfo_provider4 partial.test 127.0.0.1)
echo "$result" | grep -Eq 'AS64516 +[?][?][?]'
if "$mtr" -vv | grep -Eq 'ipv6 +yes'; then
    result=$(lookup -6 --ipinfo 0,1 --ipinfo_provider6 mtr.test ::1)
    echo "$result" | grep -Eq 'AS64513 +2001:db8::/32'
fi
echo 'IP information checks passed'
