# Native Windows packet helper for WSL1

## Install from the release

Use an x64 Windows host with Windows interop enabled. Check that your
Linux distribution shows `VERSION` **1** in `wsl.exe --list --verbose`.
The release ships a prebuilt Windows packet helper. The Linux `mtr`
frontend still needs to be built from the prepared source tarball, which
includes `configure`. [GitHub release downloads](https://github.com/qygh/mtr/releases/tag/v0.96-rootless.1)

In WSL1, install the Linux build tools and download the three release files.
The package names below are for Ubuntu and Debian.

```sh
sudo apt update
sudo apt install build-essential pkg-config libncurses-dev curl unzip

mkdir -p "$HOME/mtr-release"
cd "$HOME/mtr-release"
release=https://github.com/qygh/mtr/releases/download/v0.96-rootless.1
curl -fLO "$release/mtr-packet-win32-x64.zip" &&
curl -fLO "$release/mtr-0.96-rootless.1.tar.gz" &&
curl -fLO "$release/SHA256SUMS" &&
sha256sum --check --ignore-missing SHA256SUMS
```

After both checksums pass, extract the helper to a folder on the Windows
filesystem. Replace `WINDOWS_USER` with your actual Windows username, or
set `helper_dir` to another Windows folder you can write to.

```sh
helper_dir='/mnt/c/Users/WINDOWS_USER/mtr-rootless'
mkdir -p "$helper_dir"
unzip mtr-packet-win32-x64.zip -d "$helper_dir"

tar -xzf mtr-0.96-rootless.1.tar.gz
cd mtr-0.96
./configure --without-gtk --without-jansson && make -j2 mtr
```

The Linux executable is `./mtr`. From the same WSL shell, point it at the
helper and run both checks as an ordinary user:

```sh
export MTR_PACKET="$helper_dir/mtr-packet-win32.exe"
./mtr -4 -n -r -c 3 127.0.0.1
./mtr -6 -n -r -c 3 ::1
```

Each report should show the loopback destination. Set `MTR_PACKET` in each
new WSL shell or add an `export MTR_PACKET=...` line with the helper's
full path to your shell's startup file. Use ICMP mode, the default for MTR.

To run MTR from outside the build directory, install the frontend in your
user account:

```sh
install -D -m 0755 ./mtr "$HOME/.local/bin/mtr"
```

Run `"$HOME/.local/bin/mtr"` with `MTR_PACKET` set. If `$HOME/.local/bin`
is on your `PATH`, you can use `mtr` directly.

## Goal and release scope

Run the Linux MTR frontend in WSL1 under an ordinary user account with
Windows interop enabled. It must display real hop addresses, destination
arrival, RTT, and loss in its terminal and report modes.

WSL1 can accept `IP_RECVERR` while rejecting `recvmsg(MSG_ERRQUEUE)`, so
an accepted socket option alone does not establish that Linux can receive
hop replies. Use the Windows IP Helper API to probe from Windows while
the Linux frontend handles the UI and statistics. The helper needs only
Windows system libraries and runs without Cygwin.

The helper targets x64 Windows 11 with WSL1 and supports ICMP tracing over
IPv4 and IPv6. IPv6 traces cover loopback and routed destinations. Link-local
destinations require a scope ID that the Linux frontend's packet commands
currently omit. Reply addresses from link-local routers appear in hop results.

## Architecture and protocol

- Build a native Windows `mtr-packet-win32.exe` using MSVC and the Windows
  SDK. Link `Iphlpapi.lib` and `Ws2_32.lib` with the static C runtime
  (`/MT`). Publish the executable and license files in a Windows x64
  archive built from the same revision as the Linux frontend. The
  executable's runtime dependencies are Windows system DLLs.
- Run the executable from a Windows-visible path using the existing
  `MTR_PACKET` override. Use the same `mtr` binary and handler for packet
  results. Keep Win32 build and probe code confined to the helper.

- Reuse `packet/cmdparse.c` and its protocol constants. Continue to accept
  tokenized `check-support` and `send-probe` commands. Advertise each
  family and its ICMP capability only when its Windows handle opens.
  Unqualified ICMP support requires at least one open handle. Return
  `ok` for `send-probe` and the build version for `version`. Return `no`
  for other protocols. Emit one flushed, LF-terminated result line per
  accepted probe with its original token. Send diagnostics to stderr.

## Probe handling

- Open IPv4 and IPv6 handles independently with `IcmpCreateFile` and
  `Icmp6CreateFile`. Send event-based probes with `IcmpSendEcho2Ex` or
  `Icmp6SendEcho2`. A Windows thread-pool wait per pending request keeps
  the input loop available throughout a trace. Keep the request addresses,
  payload, reply buffer, and completion handles alive until Windows completes
  the probe. Allow room for the original IPv6 and echo headers quoted in
  ICMPv6 errors. Handle immediate and pending completions exactly once.
  Use the existing shared capacity limit and return `probes-exhausted`
  when the helper reaches it.
- Honor `ip-4` and `local-ip-4` or `ip-6` and `local-ip-6` as a pair.
  Use `IcmpSendEcho2` for IPv4 source selection when the local address
  is absent or unspecified. Pass an unspecified IPv6 source to Windows
  for the same behavior with `Icmp6SendEcho2`. Apply `ttl` as TTL or
  hop limit. Pass `tos` through the Windows request options. Honor
  `size`, `bit-pattern`, and `timeout` using the existing defaults and packet
  size limit. Subtract the applicable IP header and the ICMP header
  from the total packet size, with a minimum payload of zero bytes.
  Return `invalid-argument` for mismatched families, scoped destinations
  unsupported by the frontend, or unsupported options such as marks or ports.
- Parse asynchronous results with `IcmpParseReplies` for IPv4 and
  `Icmp6ParseReplies` for IPv6. Read IPv6 addresses using the Windows SDK's
  packed reply layout. Emit the actual responder address using
  the matching `ip-4` or `ip-6` reply field. Map echo replies to `reply`,
  expiry in transit to `ttl-expired`, and timeouts or expiry without a
  router address to `no-reply`. Map unreachable replies and other
  Windows errors to the existing protocol error names. Convert Windows RTT
  from milliseconds to the wire format's microseconds.
  [IPv4 IP Helper API](https://learn.microsoft.com/en-us/windows/win32/api/icmpapi/nf-icmpapi-icmpsendecho2ex) · [IPv6 IP Helper API](https://learn.microsoft.com/en-us/windows/win32/api/icmpapi/nf-icmpapi-icmp6sendecho2)
- Drain outstanding probes on stdin EOF and release the Windows handles
  after completion. Serialize and flush output lines across completions.
  A closed output pipe ends the session, with a bounded cleanup period
  based on the remaining probe timeouts.

## Build and run

Check that the Linux distribution is using version `1` in the output of
`wsl.exe --list --verbose`. Use the same source revision for the Linux
frontend and the Windows helper.

In WSL, install the Linux build prerequisites listed in the
[portability guide](portability.md#linux-regression-commands). Build the
frontend from the root of the checkout and print its version for the helper
build:

```sh
./bootstrap.sh
./configure --without-gtk --without-jansson
make -j2 mtr
./build-aux/git-version-gen .tarball-version
```

The Linux executable is `./mtr` in the build directory. On Windows, open
an x64 Native Tools Command Prompt for Visual Studio with the Windows SDK
installed, enter the Windows checkout, and run the following command with
`VERSION` replaced by the printed version:

```bat
packaging\win32\build.cmd VERSION build-win32
```

The output is `build-win32\mtr-packet-win32.exe`. The native helper workflow
also uploads the executable and license files as `mtr-packet-win32-x64`
for its revision. Build the Linux frontend in WSL.
[Windows helper workflow](https://github.com/qygh/mtr/actions/workflows/win32-packet.yml)

Enable WSL interoperability and put the helper at a Windows-visible path.
From the WSL build directory, run the loopback checks as an ordinary user:

```sh
export MTR_PACKET=/mnt/c/Tools/MTR/mtr-packet-win32.exe
./mtr -4 -n -r -c 3 127.0.0.1
./mtr -6 -n -r -c 3 ::1
```

## Acceptance

- Build the x64 executable on Windows CI and inspect its DLL imports
  against the Windows-system-only runtime requirement. Exercise the
  protocol over redirected pipes, including startup, malformed input,
  unsupported features, overlapping IPv4 and IPv6 probes, and EOF with
  probes in flight.
  Run the existing Linux regression tests before releasing the package.
- On a Windows 11 host confirmed as WSL1 using `wsl.exe --list --verbose`,
  run as a standard user on a system without Cygwin installed. Verify
  loopback and multi-hop tracing in both families from the Linux frontend.
  With `target4` and `target6` set to controlled routed destinations and
  `MTR_PACKET` exported as above, compare the reports with Windows traceroute:

  ```sh
  ./mtr -4 -n -r -c 3 "$target4"
  ./mtr -6 -n -r -c 3 "$target6"
  tracert.exe -4 -d "$target4"
  tracert.exe -6 -d "$target6"
  ```

  Verify visible RTT and loss, a silent probe, and cleanup after quitting the
  terminal UI. Record test outcomes without copying private addresses or logs.
  [WSL interop](https://learn.microsoft.com/en-us/windows/wsl/filesystems#run-windows-tools-from-linux)
