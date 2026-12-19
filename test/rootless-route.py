#!/usr/bin/env python3
"""Run with unshare --user --map-root-user --net python3 test/rootless-route.py."""

from contextlib import contextmanager
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import time


def executable(name):
    path = shutil.which(name)
    if path is None:
        raise RuntimeError(f'Missing test prerequisite: {name}')
    return path


def run(program, *args):
    return subprocess.check_output([executable(program), *args], text=True, timeout=15)


@contextmanager
def node():
    # Keep the namespace alive until the parent closes the pipe.
    with subprocess.Popen(
        [executable('unshare'), '--net', sys.executable, '-c',
         'import sys; print("ready", flush=True); sys.stdin.read()'],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
    ) as process:
        try:
            if process.stdout.readline().strip() != 'ready':
                raise RuntimeError('Cannot create a network namespace')
            yield str(process.pid)
        finally:
            process.stdin.close()


def network(router, peer):
    def via(*command):
        return run('nsenter', '-t', router, '-n', *command)

    def dest(*command):
        return run('nsenter', '-t', peer, '-n', *command)

    run('ip', 'link', 'set', 'lo', 'up')
    run('ip', 'link', 'add', 'mtr0', 'type', 'veth', 'peer', 'name', 'left', 'netns', router)
    via('ip', 'link', 'add', 'right', 'type', 'veth', 'peer', 'name', 'eth0', 'netns', peer)
    for command, iface, ip4, ip6 in [
        (run, 'mtr0', '192.0.2.2/30', '2001:db8:1::2/64'),
        (via, 'left', '192.0.2.1/30', '2001:db8:1::1/64'),
        (via, 'right', '198.51.100.1/30', '2001:db8:2::1/64'),
        (dest, 'eth0', '198.51.100.2/30', '2001:db8:2::2/64'),
    ]:
        command('ip', 'addr', 'add', ip4, 'dev', iface)
        command('ip', '-6', 'addr', 'add', ip6, 'dev', iface, 'nodad')
        command('ip', 'link', 'set', iface, 'up')
    run('ip', 'route', 'add', '198.51.100.0/30', 'via', '192.0.2.1')
    run('ip', '-6', 'route', 'add', '2001:db8:2::/64', 'via', '2001:db8:1::1')
    run('ip', 'route', 'add', '203.0.113.1/32', 'via', '192.0.2.1')
    via('ip', 'route', 'add', 'blackhole', '203.0.113.1/32')
    dest('ip', 'route', 'add', '192.0.2.0/30', 'via', '198.51.100.1')
    dest('ip', '-6', 'route', 'add', '2001:db8:1::/64', 'via', '2001:db8:2::1')
    via('sysctl', '-qw', 'net.ipv4.ip_forward=1', 'net.ipv6.conf.all.forwarding=1')
    run('sysctl', '-qw', 'net.ipv4.ping_group_range=0 0')


def delayed_echo():
    # Keep loopback faster than our synthetic peer, even on kernels that
    # lack the netem module. Only answer our test client's IPv4 echo requests.
    with socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_ICMP) as sock:
        sock.bind(('198.51.100.2', 0))
        print('ready', flush=True)
        while True:
            packet, (address, _) = sock.recvfrom(65535)
            request = packet[(packet[0] & 15) * 4:]
            if address != '192.0.2.2' or len(request) < 8 or request[:2] != b'\x08\x00':
                continue
            # Replace echo request type 8 by type 0 and update the checksum.
            checksum = int.from_bytes(request[2:4], 'big') + 0x0800
            checksum = (checksum & 65535) + (checksum >> 16)
            time.sleep(0.01)
            sock.sendto(struct.pack('!HH', 0, checksum) + request[4:], (address, 0))


def full_suite(peer):
    prefix = ['nsenter', '-t', peer, '-n']
    run(*prefix, 'sysctl', '-qw', 'net.ipv4.icmp_echo_ignore_all=1')
    os.environ.update(MTR_TEST_REMOTE4='198.51.100.2', MTR_TEST_REMOTE6='2001:db8:2::2',
                      MTR_TEST_SILENT='203.0.113.1')
    with subprocess.Popen([*prefix, sys.executable, __file__, '--echo'],
                          stdout=subprocess.PIPE, text=True) as responder:
        try:
            if responder.stdout.readline().strip() != 'ready':
                raise RuntimeError('Cannot start the isolated test responder')
            subprocess.run([executable('make'), 'check'], check=True)
        finally:
            responder.terminate()


def check_reports():
    os.environ.pop('MTR_OPTIONS', None)
    os.environ['MTR_PACKET'] = str(Path('./mtr-packet').resolve())
    drop = ['setpriv', '--bounding-set=-all', '--inh-caps=-all', '--ambient-caps=-all']
    for family, hop, target in [
        ('-4', '192.0.2.1', '198.51.100.2'),
        ('-6', '2001:db8:1::1', '2001:db8:2::2'),
    ]:
        for options in [[], ['-u'], ['-u', '-P', '45610', '-L', '42300'],
                        ['-T'], ['-T', '-P', '45611', '-L', '42400']]:
            report = run(*drop, './mtr', family, '-n', '-r', '-c', '2', '-m', '2',
                         '-Z', '2', '-G', '2', *options, target)
            for number, address in [(1, hop), (2, target)]:
                if not re.search(rf' {number}\.\|--\s+{re.escape(address)}\s+0\.0+%\s+2\s', report):
                    raise RuntimeError(f'{family} {options}: incomplete two-hop trace\n{report}')
            print(family, *options, 'both hops passed', flush=True)


if __name__ == '__main__':
    if sys.argv[1:] == ['--echo']:
        delayed_echo()
    if socket.if_nameindex() != [(1, 'lo')] or run('ip', 'route', 'show').strip():
        sys.exit('Run in a new isolated network namespace, as described above.')
    with node() as router, node() as peer:
        network(router, peer)
        check_reports()
        if '--check' in sys.argv:
            full_suite(peer)
