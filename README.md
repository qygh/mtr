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

INSTALLING
===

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

WSL1 can run the Linux frontend with the native Windows IPv4 and IPv6 ICMP helper
through Windows interop. Extract the x64 helper to a Windows directory
and point `MTR_PACKET` at its WSL path.

    MTR_PACKET="/mnt/c/Tools/MTR/mtr-packet-win32.exe" ./mtr -4 -n -r -c 3 1.1.1.1
    MTR_PACKET="/mnt/c/Tools/MTR/mtr-packet-win32.exe" ./mtr -6 -n -r -c 3 2606:4700:4700::1111

To build the helper from source, open an x64 Native Tools Command Prompt
for Visual Studio with the Windows SDK installed and run
`packaging\win32\build.cmd VERSION build-win32`. Use the same MTR version
as the Linux frontend. The [WSL1 spec](docs/wsl1-native-helper.md) describes
the protocol, supported probes, and target tests.

USING MTR ON TERMUX
===

Install the `mtr-rootless` package matching `dpkg --print-architecture`
in the standard Termux app. Packages are available for `aarch64` and
`x86_64`. This example uses the `aarch64` package.

    apt install ./mtr-rootless-aarch64.deb
    mtr -4 -n -u -r -c 3 example.com

The following commands install the native build dependencies, build MTR
from this checkout in Termux, and run a UDP trace.

    pkg install clang make autoconf automake pkg-config ncurses
    sh packaging/termux/build.sh -j2
    mtr -4 -n -u -r -c 3 example.com

The script builds the terminal tools and installs them under `$PREFIX/bin`
with ordinary executable permissions. It disables ASN/IP information
lookups to avoid the separate hash-table compatibility library.
Use the default ICMP mode if the device provides ping sockets with hop
replies. UDP mode uses Android's socket error queue to discover hops.
To test IPv6 on a network with IPv6 routing, repeat with `-6`. Each
protocol and address family depends on the device and its network.

Run `sh test/termux-smoke.sh` from a regular Termux session to check
unprivileged IPv4 and IPv6 UDP replies on loopback after installation.
The test also checks ICMP loopback replies when the helper reports ping
socket support. Pass an IPv4 destination and then an IPv6 destination to
check that each UDP trace reports a first hop.

To package an Android NDK build, configure for the Termux prefix
`/data/data/com.termux/files/usr`, link against its ncurses library, and
set the linker runpath with `-Wl,-rpath,/data/data/com.termux/files/usr/lib`.
Then run the packaging script with the build directory and Termux architecture.

    sh packaging/termux/package.sh BUILD_DIR aarch64 mtr-rootless-aarch64.deb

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

mtr is now hosted on github.
https://github.com/traviscross/mtr

See the mtr web page at http://www.BitWizard.nl/mtr/

Bug reports and feature requests should be submitted to the Github bug tracking system.

Patches can be submitted by cloning the Github repository and issuing
a pull request, or by email to me. Please use unified diffs. Usually
the diff is sort of messy, so please check that the diff is clean and
doesn't contain too much of your local stuff (for example, I don't
want/need the "configure" script that /your/ automake made for you).

(There used to be a mailinglist, but all it got was spam. So
when the server was upgraded, the mailing list died.)


REW
