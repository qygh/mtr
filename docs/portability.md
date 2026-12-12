# MTR portability project

This fork supports route tracing as an ordinary user on WSL1 and in the standard Termux app. The release provides a prebuilt Windows packet helper for WSL1 and complete Termux packages. [WSL1 release setup](wsl1-native-helper.md#install-from-the-release) · [Termux release installation](termux-rootless.md#install-from-the-release)

For development, start a new checkout on the `wsl1-termux` branch of `qygh/mtr`.

```sh
git clone --branch wsl1-termux https://github.com/qygh/mtr.git
cd mtr
```

The upstream is `traviscross/mtr`. Keep project work on the fork. Open an upstream pull request only on explicit instruction from the project owner. Keep user-supplied traces, logs, and addresses outside Git. The examples and test fixtures use loopback or synthetic destinations.

## Support and design

| Target | IPv4 and IPv6 scope | Installation and design |
| --- | --- | --- |
| WSL1 on x64 Windows | ICMP via Windows interop. Scoped IPv6 destinations, UDP, TCP, and SCTP are outside the native helper's scope. | Build the Linux `mtr` frontend and pair it with `mtr-packet-win32.exe` from the same revision using `MTR_PACKET`. Windows system libraries supply the ICMP API. [WSL1 specification](wsl1-native-helper.md) |
| Unrooted Termux on `aarch64` and `x86_64` | ICMP and UDP where the Android kernel exposes the corresponding datagram sockets and error queues. | Install `mtr-rootless` for the app's architecture or build inside Termux. The package uses the shared Unix helper. [Termux specification and build instructions](termux-rootless.md) |
| WSL2 and regular Linux | Standard Unix helper and its existing raw socket path, with a datagram fallback on kernels that provide the required facilities. | Use the distribution package for ordinary WSL2 use. Build this branch to test fork changes. |

The frontend, reports, and helper command protocol are shared. `ui/cmdpipe.c` starts the helper and negotiates support per address family. `packet/packet_win32.c` contains the native Windows probe implementation. `packet/probe_unix.c`, `packet/construct_unix.c`, and `packet/deconstruct_unix.c` implement the shared Unix socket and reply paths. The Unix helper checks socket capabilities at runtime.

## Validation record

| Coverage | Result |
| --- | --- |
| Actual x64 WSL1 | The project owner confirmed the native IPv6-enabled build worked on WSL1. The tested bundle was built from `d7b92fa`. The [WSL1 acceptance checklist](wsl1-native-helper.md#acceptance) describes the checks to rerun for a new build. |
| Windows CI | The [native helper workflow](https://github.com/qygh/mtr/actions/workflows/win32-packet.yml) passed on `01c1866`. It builds the executable, checks its DLL imports, runs the redirected-pipe protocol tests, and uploads the helper with the licenses. It runs on Windows without a WSL1 guest. |
| Unrooted Termux | Packages built from `01c1866` passed on the official Termux 0.118.3 app in ARM64 Android 10 (API 29) and x86-64 Android 11 (API 30) emulators. Ordinary app users with zero effective capabilities and SELinux enforcing installed and ran the packages. IPv4 and IPv6 ICMP and UDP passed on loopback and on controlled two-hop routes. The interactive curses display worked on both emulators. |
| Linux | The [compilation workflow](https://github.com/qygh/mtr/actions/workflows/test.yaml) passed on `01c1866`. In a separate restricted Linux environment, the unprivileged UDP regression suite passed. The full `make check` run had the same three failing suites on the branch and its comparison tree (`cmdparse.py`, `param.py`, and `probe.py`). Use a host that permits raw sockets for a full regression run. |

The project has emulator coverage for Termux. Physical Android devices and 16 KiB page-size runtime behavior remain unverified. The Android 11 ARM64 guest failed during startup under x86-64 software emulation, so the ARM64 result applies to Android 10. Rerun target tests after changing packet I/O, the Windows helper, or Termux packaging. See the platform specs for the commands and pass criteria.

## Linux regression commands

Install a C compiler, GNU make, Autoconf, Automake, pkg-config, ncurses development files, and Python 3. From the checkout run:

```sh
./bootstrap.sh
./configure --without-gtk --without-jansson
make -j2
python3 test/unprivileged-udp.py
make check
```

The focused test simulates denied raw and ping sockets. It checks protocol negotiation, a readable error queue, hop and destination reporting, silent probes, and concurrent UDP probes. For other test configurations see `Makefile.am`.
