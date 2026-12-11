# Native Windows packet helper for WSL1

## Goal and release scope

Run the Linux MTR frontend in WSL1 under an ordinary user account with
Windows interop enabled. It must display real hop addresses, destination
arrival, RTT, and loss in its terminal and report modes.

On the tested WSL1 host, the Unix UDP socket accepted `IP_RECVERR` but
`recvmsg(MSG_ERRQUEUE)` returned `EINVAL`. Windows `tracert.exe` reached
the same destination. Use the Windows IP Helper API to probe from Windows
while the Linux frontend handles the UI and statistics.

The first release targets x64 Windows 11 with WSL1 and supports IPv4 ICMP.
The helper advertises that capability explicitly. IPv6 and additional
protocols require their own implementation and target verification.

## Architecture and protocol

- Build a native Windows `mtr-packet-win32.exe` using MSVC and the Windows
  SDK. Link `Iphlpapi.lib` and `Ws2_32.lib` with the static C runtime
  (`/MT`). Publish the executable and license files in a Windows x64
  archive built from the same revision as the Linux frontend. The
  executable's runtime dependencies are Windows system DLLs.
- Run the executable from a Windows-visible path using the existing
  `MTR_PACKET` override. Use the same `mtr` binary and handler for packet
  results. Keep Win32 build and probe code confined to the helper.

      MTR_PACKET="/mnt/c/Tools/MTR/mtr-packet-win32.exe" ./mtr -4 -n -r -c 3 1.1.1.1

- Reuse `packet/cmdparse.c` and its protocol constants. Continue to accept
  tokenized `check-support` and `send-probe` commands. Return `ok` for
  `send-probe`, `ip-4`, and IPv4 ICMP, and return the build version for
  `version`. Return `no` for other capability queries, including IPv6
  ICMP. Emit one flushed, LF-terminated result line per accepted probe
  with its original token. Send diagnostics to stderr.

## Probe handling

- Open IPv4 ICMP with `IcmpCreateFile`. Use event-based
  `IcmpSendEcho2Ex` and a Windows thread-pool wait per pending request so
  the input loop remains available throughout a trace. Keep the request
  data, reply buffer, and completion handles alive until Windows completes
  the probe. Handle immediate and pending completions exactly once.
  Use the existing MTR capacity limit and return `probes-exhausted` when
  the helper reaches it.
- Honor `ip-4`, `local-ip-4`, `ttl`, `tos`, `size`, `bit-pattern`,
  and `timeout`. Use `IcmpSendEcho2` with Windows source selection when
  the local address is absent or unspecified. Match the existing ICMP
  defaults and packet size limit.
  Convert the total probe size to ICMP payload length by subtracting the
  IPv4 and ICMP headers, with a minimum payload of zero bytes. Validate
  addresses and numeric ranges before converting to Win32 types. Return
  `invalid-argument` for unsupported probe options such as socket marks,
  interface names, or ports.
- Parse asynchronous results with `IcmpParseReplies` and the SDK's x64
  reply layout. Map a successful echo to `reply`, TTL expiry in transit
  to `ttl-expired` with the actual router address, and a timeout to
  `no-reply`. A TTL expiry without a router address yields `no-reply`.
  Map unreachable replies and other Windows errors to the existing
  packet protocol error names. Convert Windows RTT from milliseconds
  to the wire format's microseconds. [Windows IP Helper API](https://learn.microsoft.com/en-us/windows/win32/api/icmpapi/nf-icmpapi-icmpsendecho2ex) · [x64 reply layout](https://learn.microsoft.com/en-us/windows/win32/api/ipexport/ns-ipexport-icmp_echo_reply32)
- Drain outstanding probes on stdin EOF and release the Windows handles
  after completion. Serialize and flush output lines across completions.
  A closed output pipe ends the session, with a bounded cleanup period
  based on the remaining probe timeouts.

## Acceptance

- Build the x64 executable on Windows CI and inspect its DLL imports
  against the Windows-system-only runtime requirement. Exercise the
  protocol over redirected pipes, including startup, malformed input,
  unsupported features, overlapping probes, and EOF with probes in flight.
  Run the existing Linux regression tests before releasing the package.
- On a Windows 11 host confirmed as WSL1 using `wsl.exe --list --verbose`,
  run as a standard user on a system without Cygwin installed. Verify
  IPv4 loopback and an IPv4 multi-hop trace from the Linux frontend.
  Compare the route and destination with `tracert.exe -d`. Verify visible
  RTT and loss, a silent probe, and cleanup after quitting the terminal UI.
  [WSL interop](https://learn.microsoft.com/en-us/windows/wsl/filesystems#run-windows-tools-from-linux)
