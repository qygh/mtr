#!/usr/bin/env python3

"""Check UDP tracing with raw and datagram ICMP sockets denied."""

import os
from pathlib import Path
import shlex
import socket
import subprocess
import sys
import tempfile
import unittest


class TestUnprivilegedUdp(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        library = Path(directory.name) / 'unprivileged-udp.so'
        source = Path(__file__).with_suffix('.c')
        compiler = shlex.split(os.environ.get('CC', 'cc'))
        subprocess.run(
            compiler + ['-fPIC', '-shared', '-o', str(library), str(source),
                        '-ldl'],
            check=True,
        )
        cls.env = {**os.environ, 'LD_PRELOAD': str(library)}

    def run_helper(self, *commands):
        process = subprocess.run(
            ['./mtr-packet'], input='\n'.join(commands) + '\n',
            capture_output=True, text=True, timeout=10, env=self.env,
        )
        self.assertEqual(process.returncode, 0, process.stderr)
        return process.stdout.splitlines()

    def closed_port(self, family, address):
        with socket.socket(family, socket.SOCK_DGRAM) as listener:
            listener.bind((address, 0))
            return listener.getsockname()[1]

    def test_capabilities_without_icmp(self):
        self.assertEqual(self.run_helper(
            '1 check-support feature ip-4',
            '2 check-support feature icmp ip-version 4',
            '3 check-support feature udp ip-version 4',
            '4 send-probe ip-4 127.0.0.1 protocol icmp timeout 1',
        ), [
            '1 feature-support support ok',
            '2 feature-support support no',
            '3 feature-support support ok',
            '4 invalid-argument reason protocol-not-supported',
        ])

    def test_error_queue_must_be_readable(self):
        result = subprocess.run(
            ['./mtr-packet'],
            input='1 check-support feature udp ip-version 4\n',
            capture_output=True, text=True, timeout=10,
            env={**self.env, 'MTR_TEST_REJECT_ERRQUEUE': '1'},
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(result.stdout, '')
        self.assertIn('Failure to open IPv4 sockets', result.stderr)

    def test_tcp_without_icmp(self):
        for version, family, address in [(4, socket.AF_INET, '127.0.0.1'),
                                          (6, socket.AF_INET6, '::1')]:
            with self.subTest(version=version):
                self.assertEqual(self.run_helper(
                    f'1 check-support feature tcp ip-version {version}',
                ), ['1 feature-support support ok'])
                with socket.socket(family, socket.SOCK_STREAM) as listener:
                    listener.bind((address, 0))
                    listener.listen(1)
                    listener.settimeout(2)
                    port = listener.getsockname()[1]
                    cmd = f'1 send-probe ip-{version} {address} protocol tcp port {port} timeout 2'
                    expected = rf'^1 reply ip-{version} {address} round-trip-time \d+$'
                    self.assertRegex(self.run_helper(cmd)[0], expected)
                    listener.accept()[0].close()
                # Refused connections count too.
                self.assertRegex(self.run_helper(cmd)[0], expected)

    def test_datagram_size_includes_headers(self):
        for version, family, address, size in [(4, socket.AF_INET, '127.0.0.1', 52),
                                                (6, socket.AF_INET6, '::1', 32)]:
            with self.subTest(version=version), socket.socket(family, socket.SOCK_DGRAM) as listener:
                listener.bind((address, 0))
                listener.settimeout(2)
                port = listener.getsockname()[1]
                cmd = f'1 send-probe ip-{version} {address} protocol udp port {port} timeout 1'
                self.assertEqual(self.run_helper(cmd + ' size 80 bit-pattern 42'), ['1 no-reply'])
                data = listener.recv(512)
                self.assertEqual(len(data), size)
                # MTR reserves the first two bytes for the probe sequence.
                self.assertEqual(data[2:], b'*' * (size - 2))

    def test_hop_and_destination(self):
        port = self.closed_port(socket.AF_INET, '127.0.0.1')
        command = f'1 send-probe ip-4 127.0.0.1 protocol udp port {port}'
        hop, = self.run_helper(command + ' ttl 1 timeout 1')
        self.assertRegex(hop, r'^1 ttl-expired ip-4 192\.0\.2\.1 round-trip-time \d+$')
        destination, = self.run_helper(command + ' ttl 3 timeout 1')
        self.assertRegex(
            destination, r'^1 reply ip-4 127\.0\.0\.1 round-trip-time \d+$',
        )
        self.assertEqual(self.run_helper(command + ' ttl 2 timeout 1'),
                         ['1 no-reply'])

    def test_silent_destination(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as listener:
            listener.bind(('127.0.0.1', 0))
            port = listener.getsockname()[1]
            self.assertEqual(self.run_helper(
                f'1 send-probe ip-4 127.0.0.1 protocol udp port {port} timeout 1',
            ), ['1 no-reply'])

    def test_multiple_probes_to_one_port(self):
        port = self.closed_port(socket.AF_INET, '127.0.0.1')
        reply = self.run_helper(*[
            f'{i} send-probe ip-4 127.0.0.1 protocol udp port {port} timeout 1'
            for i in range(1, 5)
        ])
        self.assertCountEqual([line.split()[:4] for line in reply], [
            [str(i), 'reply', 'ip-4', '127.0.0.1'] for i in range(1, 5)
        ])

    def test_ipv6_destination(self):
        try:
            port = self.closed_port(socket.AF_INET6, '::1')
        except OSError:
            self.skipTest('IPv6 loopback unavailable')
        self.assertEqual(self.run_helper('1 check-support feature icmp ip-version 6'),
                         ['1 feature-support support no'])
        reply, = self.run_helper(
            f'1 send-probe ip-6 ::1 protocol udp port {port} timeout 1',
        )
        self.assertRegex(reply, r'^1 reply ip-6 ::1 round-trip-time \d+$')


if __name__ == '__main__':
    if sys.platform != 'linux':
        sys.exit(77)
    unittest.main()
