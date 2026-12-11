# Native Windows packet helper for WSL1

## Goal and release scope

Run the Linux MTR frontend in WSL1 under an ordinary user account with
Windows interop enabled. It must display real hop addresses, destination
arrival, RTT, and loss in its terminal and report modes.

On the tested WSL1 host, the Unix UDP socket accepted `IP_RECVERR` but
`recvmsg(MSG_ERRQUEUE)` returned `EINVAL`. Windows `tracert.exe` reached
the same destination. Use the Windows IP Helper API to probe from Windows
while the Linux frontend handles the UI and statistics.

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

      MTR_PACKET="/mnt/c/Tools/MTR/mtr-packet-win32.exe" ./mtr -4 -n -r -c 3 1.1.1.1
      MTR_PACKET="/mnt/c/Tools/MTR/mtr-packet-win32.exe" ./mtr -6 -n -r -c 3 2606:4700:4700::1111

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
  Compare the routed results with `tracert.exe -4 -d` and
  `tracert.exe -6 -d`. Verify visible RTT and loss, a silent probe,
  and cleanup after quitting the terminal UI.
  [WSL interop](https://learn.microsoft.com/en-us/windows/wsl/filesystems#run-windows-tools-from-linux)
