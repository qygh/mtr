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

For WSL1, check the distribution's version with `wsl.exe --list --verbose`.
Run the following commands from the checkout in WSL to build and test the
Linux frontend and helper.

    ./bootstrap.sh
    ./configure --without-gtk
    make
    MTR_PACKET="$PWD/mtr-packet" ./mtr -4 -n -r -c 3 example.com

Try the command with `-u` if the Unix helper reports that ICMP is
unavailable. Confirm that a trace to a known multi-hop destination shows
intermediate hops before using the Unix helper for diagnostics.

If the WSL1 Unix helper cannot report hops, build `mtr-packet.exe` from
the same checkout in Cygwin using the build steps below. Some WSL1 builds
accept the UDP error-queue socket option but reject reads from that queue,
so the Unix helper can fail to open usable probe sockets. With the Cygwin
runtime installed on Windows, copy the helper into the Cygwin installation's
`bin` directory next to `cygwin1.dll`. Set `MTR_PACKET` to its WSL path
when running the Linux frontend.

    MTR_PACKET=/mnt/c/cygwin64/bin/mtr-packet.exe ./mtr -4 -n -r -c 3 example.com

This helper uses Windows ICMP. Adjust the path to match your Cygwin
installation. If it fails to start, check the path and confirm that
Windows executables can run from the WSL shell.
[WSL interoperability](https://learn.microsoft.com/en-us/windows/wsl/filesystems#run-windows-tools-from-linux)

USING MTR ON TERMUX
===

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

BUILDING FOR WINDOWS (TRADITIONAL METHOD)
===

Install the build dependencies with the [Cygwin installer](https://cygwin.com/install.html).

    setup-x86_64.exe --packages autoconf,automake,pkg-config,make,gcc-core,libncurses-devel,libjansson-devel,zip

In the Cygwin shell, build from the checkout.

    ./bootstrap.sh
    ./configure --without-gtk
    make

The WSL1 setup uses `mtr-packet.exe`. To build the existing Windows
archive with the runtime DLLs, run `make dist-windows-bin`.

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
