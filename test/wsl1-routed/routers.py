"""Start three independent Linux network stacks on private virtual links."""

from contextlib import ExitStack, contextmanager
from pathlib import Path
from shutil import which
import subprocess
import sys
import time

from packets import check_packets


def link(local, remote):
    return f'socket,udp=127.0.0.1:{remote},localaddr=127.0.0.1:{local}'


def guest_arguments(role, ports):
    args = [
        '-nodefaults', '-no-reboot', '-display', 'none', '-monitor', 'none',
        '-machine', 'pc', '-cpu', 'max', '-accel', 'tcg', '-m', '256',
        '-kernel', 'kernel', '-initrd', 'initrd.gz', '-serial', f'file:{role}.boot',
        '-append', f'console=ttyS0 quiet loglevel=3 panic=1 role={role}',
    ]
    for idx, (mac, backend) in enumerate(ports):
        args += [
            '-netdev', f'{backend},id=net{idx}',
            '-device', f'virtio-net-pci,netdev=net{idx},mac=52:54:00:00:00:{mac},romfile=,addr={3 + idx}',
        ]
    args += ['-object', f'filter-dump,id=trace,netdev=net0,file={role}.pcap']
    return args


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


@contextmanager
def network(qemu, directory, uplink):
    # No NAT, default guest adapter or external network. Inter-router
    # Ethernet frames travel between two local QEMU sockets per link.
    topology = {
        'first': [('11', uplink), ('12', link(58121, 58122))],
        'second': [('21', link(58122, 58121)), ('22', link(58123, 58124))],
        'destination': [('31', link(58124, 58123))],
    }
    with ExitStack() as stack:
        pending = {}
        firmware = Path(qemu).parent / 'share'
        binary = [qemu, '-L', str(firmware)] if (firmware / 'bios-256k.bin').exists() else [qemu]
        for role, ports in topology.items():
            (directory / f'{role}.boot').unlink(missing_ok=True)
            proc = subprocess.Popen([*binary, *guest_arguments(role, ports)], cwd=directory,
                                    stdin=subprocess.DEVNULL)
            stack.callback(stop, proc)
            pending[role] = proc
        deadline = time.monotonic() + 90
        while pending:
            for role, proc in list(pending.items()):
                console = directory / f'{role}.boot'
                output = console.read_text(errors='replace') if console.exists() else ''
                if proc.poll() is not None or time.monotonic() >= deadline:
                    raise RuntimeError(f'{role} failed to boot: {output[-1000:]}')
                if f'MTR ready {role} ' in output:
                    print(output.strip(), flush=True)
                    del pending[role]
            time.sleep(0.25)
        yield


if __name__ == '__main__':
    folder = Path('network')
    with network(sys.argv[1], folder, 'tap,ifname=' + sys.argv[2]):
        run = subprocess.run([which('pwsh.exe'), '-NoProfile', '-File', 'test/wsl1-routed/trace.ps1',
                              sys.argv[2]], timeout=240)
    verified = check_packets(folder)
    sys.exit(run.returncode or int(not verified))
