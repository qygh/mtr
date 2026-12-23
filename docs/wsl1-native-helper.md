# Native Windows packet helper for WSL1

## Install from the release

Use an x64 Windows host with Windows interop enabled and an x86-64 Linux distribution. Confirm that `wsl.exe --list --verbose` shows version **1** for your distribution. The [v0.96-rootless.2 release](https://github.com/qygh/mtr/releases/tag/v0.96-rootless.2) includes a Linux frontend, a native Windows helper and a launcher in **`mtr-wsl1-x64.tar.gz`**. The bundle needs glibc, ncursesw 6 and tinfo 6 in Linux. It was built against glibc 2.31. It requires no compiler, Cygwin, administrator session, setuid bit or file capabilities.

In WSL1, install missing utilities and runtime libraries. These package names are for Debian and Ubuntu.

```sh
sudo apt update
sudo apt install ca-certificates curl libncursesw6 libtinfo6
```

Run the following in WSL1. Change `WINDOWS_USER` to your Windows account directory or use another private, writable folder on a Windows drive. Keep the three executable files together. The launcher uses the bundled helper even if a distribution copy of MTR is installed.

```sh
release=https://github.com/qygh/mtr/releases/download/v0.96-rootless.2
dest='/mnt/c/Users/WINDOWS_USER/Tools'
mkdir -p "$HOME/mtr-release-2" "$dest" "$HOME/.local/bin"
cd "$HOME/mtr-release-2"
curl -fLO "$release/mtr-wsl1-x64.tar.gz" &&
curl -fLO "$release/SHA256SUMS" &&
grep '  mtr-wsl1-x64.tar.gz$' SHA256SUMS | sha256sum --check - &&
tar -xzf mtr-wsl1-x64.tar.gz -C "$dest" &&
ln -s "$dest/mtr-wsl1-x64/mtr-wsl1" "$HOME/.local/bin/mtr-wsl1"
```

The symlink command leaves an existing launcher alone. If `$HOME/.local/bin` is on your `PATH` you can use `mtr-wsl1`. Use the full path otherwise. An offline copy of this guide is in `mtr-wsl1-x64/docs/wsl1-native-helper.md`.

```sh
tool="$HOME/.local/bin/mtr-wsl1"
"$tool" -vv
"$tool" -4 -n -r -c 2 127.0.0.1
"$tool" -6 -n -r -c 2 -u ::1
"$tool" -4 -n -r -c 2 -T -P 56110 127.0.0.1
"$tool" -6 -n -r -c 2 -T -P 56110 ::1
```

`-vv` should include `ipinfo yes` and the reports should show the loopback destination. See [IP information](portability.md#ip-information) for `--ipinfo` and `--aslookup`. Loopback addresses normally have no public AS number.

### Missing hops on Windows

If ICMP shows a route but TCP shows only the destination and UDP shows no hops, check whether Windows receives and permits the ICMP errors for those probes. An echo reply and a TCP connection can still reach MTR when these errors are filtered. Routers can also rate-limit or suppress replies.

| Expected message | IPv4 type / code | IPv6 type / code |
| --- | --- | --- |
| Time Exceeded from a forwarding router | 11 / 0 | 3 / 0 |
| Port Unreachable from a closed UDP port at the destination | 3 / 3 | 1 / 4 |

Compare [traces to the same destination](#other-networks) before and after the change. Use a target beyond a router and a closed UDP port when checking the final hop. If you can capture packets on the Windows adapter, check whether the missing replies reach it.

If Windows Firewall filters these messages, choose **one** method below. Changing firewall rules requires Windows administrator rights. Running MTR does not. Keep the firewall enabled. MTR never changes the rules.

Both methods allow the listed inbound ICMP errors from any address unless you restrict the sources. Intermediate replies come from routers along the path, so allowing only the destination will miss those hops. These rules do not open TCP or UDP ports or allow incoming echo requests.

#### PowerShell

Open **PowerShell as Administrator** on Windows. Identify the adapter carrying the traffic and its network profile.

```powershell
Get-NetConnectionProfile | Select-Object InterfaceAlias, NetworkCategory
```

Replace `Wi-Fi` and `Private` below with the adapter and profile you want. Use `Domain` for `DomainAuthenticated`. Use `Any` only if the rules should apply to every profile on that adapter, including `Public`. The rules persist until removed.

```powershell
$scope = @{
    InterfaceAlias = 'Wi-Fi'
    Profile = 'Private'
    Direction = 'Inbound'
    Action = 'Allow'
}

New-NetFirewallRule @scope -Name 'MTR-WSL1-ICMPv4' `
    -DisplayName 'MTR WSL1 IPv4 Traceroute' `
    -Protocol ICMPv4 -IcmpType '11:0','3:3'

New-NetFirewallRule @scope -Name 'MTR-WSL1-ICMPv6' `
    -DisplayName 'MTR WSL1 IPv6 Traceroute' `
    -Protocol ICMPv6 -IcmpType '3:0','1:4'
```

**Verify** the protocols and type/code pairs, then retry the traces in WSL1.

```powershell
Get-NetFirewallRule -Name 'MTR-WSL1-ICMPv4','MTR-WSL1-ICMPv6' |
    Get-NetFirewallPortFilter |
    Select-Object Protocol, IcmpType
```

**Remove** both PowerShell rules by their internal names.

```powershell
Remove-NetFirewallRule -Name 'MTR-WSL1-ICMPv4','MTR-WSL1-ICMPv6'
```

#### Windows Firewall graphical interface

Press **Win + R**, enter `wf.msc` and press **Enter**. In **Windows Defender Firewall with Advanced Security**, create one inbound rule per row.

| Protocol | Type and code pairs | Rule name |
| --- | --- | --- |
| ICMPv4 | `11:0` and `3:3` | MTR WSL1 IPv4 Traceroute |
| ICMPv6 | `3:0` and `1:4` | MTR WSL1 IPv6 Traceroute |

1. Select **Inbound Rules → New Rule… → Custom**, then **All programs**.
2. On **Protocol and Ports**, choose the row's **Protocol type**. Select **Customize… → Specific ICMP types**.
3. Expand the entries and select both pairs for that row. For example, `11:0` means **Type** 11 and **Code** 0. If a pair is missing, choose its **Type** and **Code**, click **Add** and select the new entry. If the wizard only offers entire types, use [PowerShell](#powershell) to restrict the codes. Click **OK**, then **Next**.
4. On **Scope**, leave **Any IP address** for unknown routes or restrict remote addresses to the trusted routers and destination. Select **Allow the connection** and choose only the network profiles you need.
5. Enter the rule name from the table and click **Finish**. Repeat for the other protocol.

To restrict a rule to wired or wireless connections, open **Properties → Advanced → Interface types → Customize**. Use PowerShell if you need to limit the rule to one named adapter. Retry the traces in WSL1.

**Remove** the rules in `wf.msc` under **Inbound Rules**. Find both names in the table, right-click each rule and select **Delete**, then confirm. Choose **Disable Rule** instead to turn it off temporarily. Rules created in the wizard have different internal names from those in the PowerShell example.

### Using only the helper

`mtr-packet-win32-x64.zip` contains `mtr-packet-win32.exe`, licenses and `REVISION`. Use it when you already have a compatible Linux frontend. Extract it into a Windows directory. In the WSL shell set the helper path and check communication.

```sh
export MTR_PACKET='/mnt/c/Users/WINDOWS_USER/Tools/mtr-packet-win32.exe'
printf '1 check-support feature version\n2 check-support feature tcp ip-version 6\n' | "$MTR_PACKET"
mtr -6 -T -n -r -c 2 ::1
```

Distribution frontends vary in command syntax, support for `MTR_PACKET`, source selection and compiled features. The paired frontend in the tarball is the tested configuration. If the helper cannot start, check Windows interop, the executable path, drive mount options and the execute bit. Run as an ordinary user. The frontend ignores overrides in certain privileged contexts.

## Goal and release scope

The Linux frontend handles the UI, DNS, reports and statistics. WSL1 can accept `IP_RECVERR` and still reject `recvmsg(MSG_ERRQUEUE)`. The Windows helper uses native IP Helper and Winsock APIs to get the actual responder. All Win32 code lives in `packet/packet_win32.c` and its build scripts. The launcher sets `MTR_PACKET` for its child only. Normal Unix installations keep their own helper.

Both families support ICMP, UDP and TCP when Windows provides the corresponding APIs. Windows chooses the source unless a source was selected. `-a` must name a local Windows address. `-I` can work when the Linux frontend resolves the interface to an address usable by Windows. It does not bind a Windows adapter by its Linux name. The packet protocol cannot carry the scope ID needed for IPv6 link-local destinations. A link-local router address can still be displayed. The helper does not provide SCTP, routing marks or MPLS extensions.

## Architecture and protocol

- Build a native x64 executable with MSVC, the Windows SDK, `Iphlpapi.lib`, `Ws2_32.lib` and the static C runtime (`/MT`). CI checks that it imports only Windows system DLLs.
- Reuse `packet/cmdparse.c` and the common capacity and packet limits. Probe capabilities separately for each address family and transport. `check-support` accepts an optional `ip-version 4` or `ip-version 6`. A query without that argument succeeds when either family supports the transport.
- Keep the token, addresses, socket or echo handle, buffers, event and thread-pool wait alive until each completion. Separate immediate completion from pending work. Serialize LF-terminated responses, report the original token once and drain outstanding work on EOF. Send diagnostics to stderr.
- TTL and hop limit, timeout, IP family and explicit sources apply to all three modes. The helper passes nonzero traffic class requests to Windows, whose policy controls whether they are accepted or applied. Size and pattern apply to echo and UDP payloads. The requested total includes the IP and transport headers. TCP uses operating-system SYN packets.

## Probe handling

**ICMP** uses separate `IcmpCreateFile` and `Icmp6CreateFile` handles. Use `IcmpSendEcho2` for an automatic IPv4 source, `IcmpSendEcho2Ex` for a selected one and `Icmp6SendEcho2` for IPv6. Retain space for quoted IPv6 headers. Interpret the SDK's packed IPv6 reply address and handle errors with a zero reply count that still include a router. Convert integer milliseconds to protocol microseconds.

**UDP** uses one connected datagram socket per probe, with `SIO_UDP_NETRESET` and `SIO_UDP_CONNRESET` enabled. Winsock returns the router address with `WSAENETRESET` on TTL expiry. Port unreachable produces `WSAECONNRESET` and identifies the destination. Ignore ordinary UDP data. Use increasing destination ports starting at 33434 unless `-P` selects one. The OS normally assigns a source port. With `-L` the helper serializes explicit UDP source-port binds per family within each probe's deadline, so two sockets cannot compete for the same error. A slow or silent probe can leave less time for queued probes.

**TCP** uses a nonblocking connect with `TCP_FAIL_CONNECT_ON_ICMP_ERROR`. Read `TCP_ICMP_ERROR_INFO` after `WSAEHOSTUNREACH` and check the family, protocol, type, code and sender. Only a real expiry message with a valid sender identifies a transit hop. Both successful and refused connects identify the destination. Request a single SYN with `SIO_TCP_INITIAL_RTO` to avoid inflating reset timings. Providers may retain their own retry policy. The destination defaults to port 80. `-P` selects a different port and `-L` seeds an increasing source-port sequence. Winsock probes use a performance counter for microsecond timings.

[Winsock controls](https://learn.microsoft.com/en-us/windows/win32/winsock/winsock-ioctls) · [TCP socket options](https://learn.microsoft.com/en-us/windows/win32/winsock/ipproto-tcp-socket-options) · [IPv4 echo](https://learn.microsoft.com/en-us/windows/win32/api/icmpapi/nf-icmpapi-icmpsendecho2ex) · [IPv6 echo](https://learn.microsoft.com/en-us/windows/win32/api/icmpapi/nf-icmpapi-icmp6sendecho2)

## Build and run

Use the same revision for both parts. In the WSL distribution install the [Linux build prerequisites](portability.md#linux-regression-commands). Run the following from a clean checkout. The prepared source release `mtr-0.96-rootless.2.tar.gz` extracts into `mtr-0.96-rootless.2` and already includes `configure`.

```sh
test -x ./configure || ./bootstrap.sh
./configure --without-gtk --without-jansson --with-ipinfo
make -j2 mtr
./mtr -vv
./build-aux/git-version-gen .tarball-version
```

On Windows, open an x64 Native Tools Command Prompt for Visual Studio with the Windows SDK installed. In the matching source directory replace `VERSION` with the version printed above.

```bat
packaging\win32\build.cmd VERSION build-win32
python test\win32-packet.py build-win32\mtr-packet-win32.exe
```

Put `build-win32\mtr-packet-win32.exe` on a drive visible to WSL. In the Linux build directory run the frontend with that exact path.

```sh
export MTR_PACKET=/mnt/c/Tools/MTR/mtr-packet-win32.exe
./mtr -4 -n -u -r -c 2 127.0.0.1
./mtr -6 -n -T -r -c 2 ::1
```

For the portable release build, see [release engineering](release.md).

## Acceptance

The [build workflow](https://github.com/qygh/mtr/actions/workflows/win32-packet.yml) runs redirected-pipe tests on Windows Server 2022 and 2025. Only the local synthetic ICMP test sender needs raw-socket permission. The WSL1 job imports a disposable Linux filesystem with `--version 1`, checks the version and runs `test/wsl1.sh` as a non-root Linux user. This tests both executable files, all six loopback combinations and DNS fixtures. To repeat the loopback portion from a checkout on WSL1, run `sh test/wsl1.sh /mnt/c/Tools/mtr-wsl1-x64`.

### Hosted routed test

The [routed workflow](https://github.com/qygh/mtr/blob/wsl1-termux/.github/workflows/wsl1-routed.yml) tests the **published archive**. It checks the SHA-256 digest and `REVISION` before running the bundled launcher, Linux frontend and Windows helper. The Linux build job supplies only a disposable WSL1 filesystem and a diskless guest image.

On Windows Server 2022 a dedicated virtual Ethernet adapter connects the host to two Linux routers in series and a Linux destination. Each guest boots its own kernel in QEMU. Windows has a host route for each test destination. The routers forward packets and generate real Time Exceeded errors. The destination returns TCP resets, accepts TCP connections on port 8080 and returns Port Unreachable for the closed UDP ports. The guests have no path to the internet.

The [original run](https://github.com/qygh/mtr/actions/runs/50558891910) showed both routers for ICMP, only the destination for TCP and no hops for UDP. A [controlled comparison](https://github.com/qygh/mtr/actions/runs/50559183895) found the replies on the virtual link and reproduced the difference in the Windows helper by changing only the lab firewall rules. The [full WSL1 run](https://github.com/qygh/mtr/actions/runs/50559426091) passed with the expected errors allowed. These rules apply only to the test adapter, addresses and message types. The job removes them afterwards.

The [standard-account run](https://github.com/qygh/mtr/actions/runs/50560037459/job/156008343448) used a temporary local user without administrator rights and Linux UID 1000. The probe script checked the Windows identity and group membership from inside WSL1 using `whoami.exe`. Only lab setup and teardown need elevation. The adapter, QEMU and guest images are test dependencies. The released program uses Windows networking directly.

The [probe script](https://github.com/qygh/mtr/blob/wsl1-termux/test/wsl1-routed/probe.sh) checks both families with ICMP, UDP, fixed-port UDP, closed-port TCP and listening-port TCP. Each report must show three replies at each of the two routers and the destination. The [packet checker](https://github.com/qygh/mtr/blob/wsl1-termux/test/wsl1-routed/packets.py) independently matches TCP SYNs and UDP datagrams across all traversed links, including the falling TTL or hop limit, transport ports, quoted packets and replies. Captures stay on the disposable runner.

To repeat the test, re-run **all jobs** in a recent routed workflow run so the short-lived guest images are rebuilt. Changes to the workflow, `test/wsl1.ps1` or `test/wsl1-routed/` on the fork's `wsl1-termux` branch also trigger it. To check another published bundle, update the URL, archive checksum and revision in [run.ps1](https://github.com/qygh/mtr/blob/wsl1-termux/test/wsl1-routed/run.ps1). A source-only change does not change the release under test.

### Other networks

For routed acceptance set `target4` and `target6` to controlled, reachable destinations beyond a router. Run the following through the installed launcher.

```sh
for mode in '' -u -T; do
    mtr-wsl1 -4 -n -r -c 3 $mode "$target4"
    mtr-wsl1 -6 -n -r -c 3 $mode "$target6"
done
```

Check for a real first hop, destination, RTT and loss, and verify interactive exit with `q`. Windows `tracert.exe -d` can help compare ICMP routing. Different protocols can take different paths. Record only the environment and result in Git. Keep private targets and logs out of the repository.
