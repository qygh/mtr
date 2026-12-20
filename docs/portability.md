# MTR portability project

Start on [qygh/mtr, branch `wsl1-termux`](https://github.com/qygh/mtr/tree/wsl1-termux).
The [v0.96-rootless.2 release](https://github.com/qygh/mtr/releases/tag/v0.96-rootless.2) provides a complete x64 WSL1 bundle and two Termux packages. Both builds include IP information and IPv4 and IPv6 ICMP, UDP and TCP probes.

- [Install, build or test on WSL1](wsl1-native-helper.md)
- [Install, build or test in Termux](termux-rootless.md)
- [Repeat the ARM64 Android and Linux tests](arm64-validation.md)
- [Release notes](releases/v0.96-rootless.2.md) and [release engineering](release.md)

## Continue development

```sh
git clone --branch wsl1-termux https://github.com/qygh/mtr.git
cd mtr
git remote -v
git status --short --branch
```

In an existing checkout, check where each remote points before pulling or pushing. Use `git pull --ff-only https://github.com/qygh/mtr.git wsl1-termux` on the project branch. Read [AGENTS.md](../AGENTS.md). Keep user logs, addresses, credentials and device details out of Git, issue reports and CI output. Use loopback or documentation networks for fixtures. Push only to the fork. Open an upstream pull request only on explicit instruction from the owner.

## Support matrix

The comparison uses [upstream Linux 0.97 at `237bae4`](https://github.com/traviscross/mtr/tree/237bae4071316626f54d19a211a0de2043a238a0) with a raw-socket helper. This fork is based on [0.96 at `8f325d6`](https://github.com/traviscross/mtr/tree/8f325d6). The upstream Cygwin backend provides ICMP. The fork has no Cygwin dependency on WSL1.

| Feature | WSL1 native helper | Unrooted Termux | Upstream Linux with raw sockets |
| --- | --- | --- | --- |
| IPv4 and IPv6 ICMP | Windows IP Helper | Ping sockets where permitted | Yes |
| IPv4 and IPv6 UDP, `-u` | Winsock reset indications | Datagram error queues, independent of ping sockets | Yes |
| IPv4 and IPv6 TCP, `-T` | Winsock connection and ICMP metadata | Connection and TCP error queue. Some kernels report only the destination | Yes |
| Destination and local ports, `-P` and `-L` | UDP serializes selected source ports. TCP increments from the selected port | Fixed UDP destination ports require a quote including the first two payload bytes. TCP increments from the selected source port | Yes |
| Source selection, `-a` and `-I` | Windows source address. Linux interface selection works only via a usable address | Unix source selection. Device binding depends on permissions | OS-dependent |
| TTL, timeout, size, pattern, traffic class | Yes, subject to Windows policy | Yes, subject to kernel policy | Yes, subject to kernel policy |
| RTT | Milliseconds for ICMP, microsecond units for TCP and UDP | Microsecond units | Microsecond units |
| MPLS labels, routing marks, SCTP | Unavailable | Outside the unprivileged support scope | Where built, permitted and supported |
| `--ipinfo`, `--aslookup` | Enabled | Enabled | Build option |
| Curses, charts, reports, raw events, split, CSV, XML, DNS, statistics | Shared frontend | Shared frontend | Yes with curses |
| GTK and JSON | Omitted | Omitted | Optional with GTK and Jansson |

ICMP and UDP packet sizes include kernel-supplied headers and have protocol-specific minimums. The kernel controls TCP SYN contents. IPv6 destination zone IDs cannot be transported through the current helper protocol. Routers can rate-limit or suppress replies. A missing hop is not evidence of end-to-end loss.

### What changed

In [the previous release](https://github.com/qygh/mtr/releases/tag/v0.96-rootless.1), the WSL1 helper was ICMP-only and the release shipped just the Windows half. Termux provided ICMP and UDP, with TCP destination detection only and no IP information in the package. This release adds the two socket transports on Windows, reads TCP hop errors in the shared Unix helper, corrects packet sizing and ships matching frontends with IP information.

Upstream has a datagram fallback. In the isolated baseline comparison it could show ICMP hops, but failed to identify the UDP hops and showed only the TCP destination when raw sockets were denied. The fork negotiates each family and transport independently. It keeps the raw path when available. Upstream changes since the fork, including [raw UDP reply matching](https://github.com/traviscross/mtr/commit/f111ce12bd872a0f844c2ede703617db99610468), have not been merged wholesale. Evaluate them separately if rebasing.

## IP information

Use `mtr-wsl1` on WSL1 or `mtr` in Termux. Check `-vv` for `ipinfo yes`. For example, with `target` set to a destination you control and `tool` set to the installed command, run

```sh
"$tool" -4 -r -w -c 2 --ipinfo 0,1,2,3,4 "$target"
"$tool" -4 -r -w -c 2 -T -P 443 --aslookup "$target"
```

Use `-6` with an IPv6 destination. `--ipinfo` (`-y`) accepts comma-separated fields in display order. Field 0 is the origin AS number, 1 the route prefix, 2 the country, 3 the registry and 4 the allocation date. `--aslookup` (`-z`) selects field 0. Missing fields display as `???`. Private, local and unannounced routes may have no entry.

Lookups are off by default. Explicit lookups send hop information via the system DNS resolver, even in numeric display mode (`-n`). The default TXT query names contain reversed IPv4 octets under `origin.asn.cymru.com` or reversed nibbles of the top 64 IPv6 bits under `origin6.asn.cymru.com`. Well-known NAT64 addresses use the embedded IPv4 address. Override the suffixes with `--ipinfo_provider4` and `--ipinfo_provider6` for a compatible DNS service. For private diagnostics leave the options off or use a trusted internal provider.

## Code map

- `ui/cmdpipe.c` selects the helper, negotiates capabilities and passes explicit source constraints. `ui/asn.c` handles DNS TXT parsing and a bounded process-local cache. The UI, reports and command parser are shared.
- `packet/packet_win32.c` contains the native Win32 probe code. `packaging/wsl1/mtr-wsl1` selects the matching helper with `MTR_PACKET`. Keep Win32 probing out of the Linux frontend.
- `packet/probe_unix.c` opens sockets by capability and consumes error queues before `SO_ERROR`. `packet/construct_unix.c` constructs packets and connection sockets. `packet/deconstruct_unix.c` matches incoming datagrams. Keep Android build choices in `packaging/termux/`.
- A socket option succeeding does not prove that the kernel reports intermediate hops. Use the routed tests and keep the selected transport throughout the measurement. Leave unidentified hops unknown.

## Validation record

The [platform run](https://github.com/qygh/mtr/actions/runs/50554136899) and [Linux run](https://github.com/qygh/mtr/actions/runs/50554136908) passed on the annotated tag [`v0.96-rootless.2` at `d9e62b2`](https://github.com/qygh/mtr/tree/d9e62b27c6a4228e0924bc43fc5d64bec6ae00a4). All six public downloads matched the tested workflow output. The branch also carries the [ARM64 retest procedure](arm64-validation.md) and test-only changes for 16 KiB guests.

| Environment | Passed | Limits |
| --- | --- | --- |
| WSL1 on Windows Server 2022 x64, tag tests | Verified WSL version 1 and ran the launcher as Linux UID 1000. Both families passed ICMP, UDP and TCP loopback reports and IP information tests | Loopback tests on an administrative CI host |
| WSL1 on Windows Server 2022 x64, [published bundle retest](https://github.com/qygh/mtr/actions/runs/50560037459/job/156008343448) | A standard Windows account and Linux UID 1000 saw two routers and the destination in all ten IPv4 and IPv6 reports. All 72 TCP and UDP probes matched replies in independent packet captures. Both ICMP controls passed | Isolated virtual network. The hosted firewall needed [ICMP errors allowed](wsl1-native-helper.md#missing-hops-on-windows) on the test link |
| Windows Server 2022 and 2025 x64 | MSVC build and DLL imports, protocol tests, overlapping probes, timeout, UDP size and pattern, closed and listening TCP ports, loopback UDP TTL errors, SDK-format TCP error parsing | The UDP fixture synthesizes ICMP locally. The TCP metadata test substitutes the option read. Neither proves end-to-end Windows router behavior |
| Termux 0.118.3, Android 14 x86-64 emulator, kernel 6.1 | App terminal with SELinux enforcing, seccomp and zero effective capabilities. Both hops for ICMP, UDP and TCP over both families, including selected ports. IP information and curses passed | Emulator, no physical phone |
| Termux 0.118.3, Android 10 ARM64 emulator, kernel 4.14 | Installed and upgraded the package under the app UID via `run-as` with SELinux enforcing and zero effective capabilities. Both families passed ICMP and UDP routes, TCP destination checks, IP information and curses | TCP transit hop unknown on this kernel. The `run-as` context differs from an interactive app session |
| ARM64 Linux 6.12.117 with Android runtime libraries | The same released ARM64 binaries passed all ten routed checks and IP information with zero effective capabilities on both 4 KiB and 16 KiB kernels. Used Android 10 libraries on 4 KiB and Android 16 libraries on 16 KiB | Supplemental kernel and ABI check. A full 16 KiB Android app session remains untested |
| Linux | Ten dual-stack route reports with all capabilities dropped, plus nine `make check` suites including raw probes, denied-socket cases, IP information and distribution checks | Private test network with a router, destination and silent route |

The DNS tests use synthetic TXT responses from `test/ipinfo-resolver.c`, including multiple strings, missing fields, control characters and malformed data. They do not depend on public DNS or validate provider availability. Test fixtures that configure routes or send synthetic ICMP use privileges only in disposable environments. No such privilege is required by the released WSL1 and Termux helpers.

## Linux regression commands

On a recent Linux host, install a C compiler, GNU make, Autoconf, Automake, pkg-config, ncurses headers, Python 3, iproute2, util-linux and procps. For example, on Debian or Ubuntu run

```sh
sudo apt install build-essential autoconf automake pkg-config libncurses-dev python3 iproute2 util-linux procps
test -x ./configure || ./bootstrap.sh
./configure --without-gtk --without-jansson --with-ipinfo
make -j2
./mtr -vv
unshare --user --map-root-user --net python3 test/rootless-route.py --check
```

The harness requires a new network namespace. On a disposable worker that restricts user namespaces, use `sudo unshare --net python3 test/rootless-route.py --check` with trusted source. Omit `--check` for just the ten unprivileged route checks. The harness replaces external hosts in the legacy tests with local fixtures. Bare `make check` uses the legacy defaults. For a focused denial test run `python3 test/unprivileged-udp.py`.

## Remaining validation

1. For Windows client editions or other network policies, compare the [WSL1 checks](wsl1-native-helper.md#other-networks) with the [controlled Server 2022 results](wsl1-native-helper.md#hosted-routed-test).
2. Run [Termux acceptance](termux-rootless.md#acceptance) on a current ARM64 kernel in an interactive app, including a 16 KiB page-size system and a physical device if available.
3. When changing discovery or DNS code, repeat the cross-platform tests. For live DNS validation use authorized targets and a trusted resolver. Record only the versions, outcome and limitations.
