WHAT IS MTR?
===

mtr combines the functionality of the 'traceroute' and 'ping' programs
in a single network diagnostic tool.

As mtr starts, it investigates the network connection between the host
mtr runs on and a user-specified destination host.  It sends probes to
the destination with successively larger time-to-live values, and uses
the responses from intervening routers to discover and measure the path.
As it does this, it prints running statistics for each hop.

Intermediate routers may be configured to never send these ICMP
responses, or may rate-limit them, so apparent loss at an intermediate
hop does not always mean that forwarded traffic is being lost at that
point.

mtr is distributed under the GNU General Public License version 2.
See the COPYING file for details.

## WSL1 and Termux release

The [v0.96-rootless.2 release](https://github.com/qygh/mtr/releases/tag/v0.96-rootless.2)
of this fork supports IPv4 and IPv6 ICMP, UDP (`-u`) and TCP (`-T`) probes.
Both terminal builds include `--ipinfo` and `--aslookup`.

| Environment | Download | Setup |
| --- | --- | --- |
| WSL1 on x64 Windows | `mtr-wsl1-x64.tar.gz` | [Use the bundled Linux frontend and native Windows helper](docs/wsl1-native-helper.md#install-from-the-release) |
| Termux on ARM64 | `mtr-rootless-aarch64.deb` | [Install as the app user](docs/termux-rootless.md#install-from-the-release) |
| Termux on x86-64 | `mtr-rootless-x86_64.deb` | [Install as the app user](docs/termux-rootless.md#install-from-the-release) |

Download `SHA256SUMS` with your file. The platform guides show how to verify
it, install and run MTR without compilation. On WSL1, check the
[Windows firewall guidance](docs/wsl1-native-helper.md#missing-hops-on-windows)
if ICMP works but TCP or UDP hops are missing. Some older Android kernels show
the TCP destination but omit intermediate routers. Use UDP or ICMP in that
case. See the [support matrix and test results](docs/portability.md) for
platform limits, IP information privacy and the development handoff.

INSTALLING
===

These general instructions cover a standard Unix build. For WSL1 and
unrooted Termux use the platform guides above.

If you're building this from a tarball, compiling mtr is as
simple as:

	./configure && make

Please note that this refers to the tarballs from
 https://www.bitwizard.nl/mtr/files/
and not the tarballs that github can produce.

(in the past, there was a Makefile in the distribution that did
the `./configure` for you and then ran make again with the generated
Makefile, but this has suffered some bitrot. It didn't work well
with git.)

If you're building from the git repository, you'll need to run:

	./bootstrap.sh && ./configure && make

When it looks as if the compilation was successful, you can
test mtr with

	sudo ./mtr <host>

(fill in a hostname or IP address where it says ``<host>``) or
immediately continue on to installing:

	make install

Raw socket probing requires privileges for mtr-packet. Systems that
provide datagram sockets with an ICMP error queue can also trace without
elevation. See SECURITY for details on raw socket privileges.

Older versions used to require a non-existent path to GTK for a
correct build of a non-gtk version while GTK was installed. This is
no longer necessary. `./configure --without-gtk` should now work.
If it doesn't, try `make WITHOUT_X11=YES` as the make step.

On Solaris, you'll need to use GNU make to build.
(Use `gmake` rather than `make`.)

On Solaris (and possibly other systems) the "gtk" library may be
installed in a directory where the dynamic linker refuses to look when
a binary is setuid. Roman Shterenzon reports that adding
        -Wl,-rpath=/usr/lib
to the commandline will work if you are using gnu LD. He tells me that
you're out of luck when you use the sun LD. That's not quite true, as
you can move the gtk libraries to `/usr/lib` instead of leaving them in
`/usr/local/lib`.  (when the ld tells you that `/usr/local/lib` is untrusted
and `/usr/lib` is trusted, and you trust the gtk libs enough to want them
in a setuid program, then there is something to say for moving them
to the "trusted" directory.)

Building on MacOS should not require any special steps.

USING MTR ON WINDOWS
===

For WSL2, install MTR through your Linux distribution. On Ubuntu, run
`sudo apt-get install mtr`.

On WSL1, run `mtr-wsl1` from the extracted bundle on a Windows drive.
It selects the matching Windows executable through `MTR_PACKET`. Windows
interop must be enabled. No Cygwin installation is required.
[WSL1 release setup](docs/wsl1-native-helper.md#install-from-the-release) ·
[Build both parts](docs/wsl1-native-helper.md#build-and-run)

USING MTR ON TERMUX
===

Install the released `mtr-rootless` package for `aarch64` or `x86_64`
from the standard Termux app. The package includes both executables and
installs without root or a compiler. [Termux release installation](docs/termux-rootless.md#install-from-the-release)

BUILDING FOR WINDOWS (TRADITIONAL METHOD)
===

Install the build dependencies with the [Cygwin installer](https://cygwin.com/install.html).

    setup-x86_64.exe --packages autoconf,automake,pkg-config,make,gcc-core,libncurses-devel,libjansson-devel,zip

In the Cygwin shell, build from the checkout.

    ./bootstrap.sh
    ./configure --without-gtk
    make

Run `make dist-windows-bin` to package the Cygwin build with its runtime
DLLs.

WHERE CAN I GET THE LATEST VERSION OR MORE INFORMATION?
===

The WSL1 and Termux work is on the `wsl1-termux` branch of
[qygh/mtr](https://github.com/qygh/mtr/tree/wsl1-termux). See the
[fork's contribution instructions](docs/portability.md) before proposing
changes.

For upstream MTR, see the [upstream repository](https://github.com/traviscross/mtr)
and the [MTR website](http://www.BitWizard.nl/mtr/).
