#!/usr/bin/env python3

"""Exercise the native Windows helper over redirected streams."""

import socket
import struct
import subprocess
import sys
import unittest


def checksum(data):
    if len(data) % 2:
        data += b'\0'
    total = sum(struct.unpack('!%dH' % (len(data) // 2), data))
    while total >> 16:
        total = (total & 65535) + (total >> 16)
    return ~total & 65535


def loopback_expiry(version, source_port, port, payload):
    """Quote only our loopback listener's own datagram, as a router would."""
    udp_size = len(payload) + 8
    if version == 4:
        addresses = socket.inet_pton(socket.AF_INET, '127.0.0.1') * 2
        pseudo = addresses + struct.pack('!HH', socket.IPPROTO_UDP, udp_size)
        ip = struct.pack('!BBHHHBBH', 0x45, 0, udp_size + 20, 0, 0, 1, socket.IPPROTO_UDP, 0)
        ip = ip[:10] + struct.pack('!H', checksum(ip + addresses)) + addresses
    else:
        addresses = socket.inet_pton(socket.AF_INET6, '::1') * 2
        pseudo = addresses + struct.pack('!II', udp_size, socket.IPPROTO_UDP)
        ip = struct.pack('!IHBB', 6 << 28, udp_size, socket.IPPROTO_UDP, 1) + addresses
    udp = struct.pack('!HHH', source_port, port, udp_size)
    udp += struct.pack('!H', checksum(pseudo + udp + b'\0\0' + payload) or 65535)
    icmp = struct.pack('!BBHI', 11 if version == 4 else 3, 0, 0, 0) + ip + udp + payload
    pseudo = b'' if version == 4 else addresses + struct.pack('!II', len(icmp), socket.IPPROTO_ICMPV6)
    return icmp[:2] + struct.pack('!H', checksum(pseudo + icmp)) + icmp[4:]


class TestWin32Packet(unittest.TestCase):
    def run_helper(self, *commands):
        result = subprocess.run(
            HELPER, input=('\n'.join(commands) + '\n').encode('ascii'),
            capture_output=True, timeout=30,
        )
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertEqual(result.stderr, b'', result.stderr.decode(errors='replace'))
        self.assertNotIn(b'\r', result.stdout)
        return result.stdout.decode('ascii').splitlines()

    def test_capabilities(self):
        answers = self.run_helper(
            '1 check-support feature send-probe',
            '2 check-support feature ip-4',
            '3 check-support feature icmp ip-version 4',
            '4 check-support feature icmp ip-version 6',
            '5 check-support feature sctp ip-version 4',
            '6 check-support feature version',
            '7 check-support feature ip-6',
            '8 check-support feature icmp',
            '9 check-support feature sctp ip-version 6',
        )
        self.assertEqual(answers[:5], [
            '1 feature-support support ok',
            '2 feature-support support ok',
            '3 feature-support support ok',
            '4 feature-support support ok',
            '5 feature-support support no',
        ])
        self.assertRegex(answers[5], r'^6 feature-support support \S+$')
        self.assertEqual(answers[6:], [
            '7 feature-support support ok',
            '8 feature-support support ok',
            '9 feature-support support no',
        ])

    def test_invalid_commands(self):
        self.assertEqual(self.run_helper(
            'bad check-support feature ip-4',
            '1 send-probe ip-4 127.0.0.1 ttl 256',
            '2 send-probe ip-4 127.0.0.1 protocol sctp',
            '3 send-probe ip-4 127.0.0.1 timeout 4294967295',
            '4 send-probe ip-4 127.0.0.1 mark 1',
            '5 send-probe ip-4 127.0.0.1 extra ' + 'x' * 4096,
            '6 check-support ip-version 4',
            '7 check-support feature send-probe',
            '8 send-probe ip-6 ::1 local-ip-4 127.0.0.1',
            '9 send-probe ip-4 127.0.0.1 ip-6 ::1',
            '10 send-probe ip-6 invalid',
            '11 send-probe ip-6 fe80::1',
            '12 send-probe ip-4 127.0.0.1 protocol udp port 0',
            '13 send-probe ip-6 ::1 protocol tcp local-port 65536',
            '14 send-probe ip-6 ::1 protocol icmp port 42',
            '15 send-probe ip-4 127.0.0.1 local-device missing',
        ), [
            '0 invalid-argument',
            '1 invalid-argument',
            '2 invalid-argument',
            '3 invalid-argument',
            '4 invalid-argument',
            '5 invalid-argument',
            '6 invalid-argument',
            '7 feature-support support ok',
            '8 invalid-argument',
            '9 invalid-argument',
            '10 invalid-argument',
            '11 invalid-argument',
            '12 invalid-argument',
            '13 invalid-argument',
            '14 invalid-argument',
            '15 invalid-argument',
        ])

    def require_transport(self, protocol, version):
        answer, = self.run_helper(f'1 check-support feature {protocol} ip-version {version}')
        if sys.platform != 'win32' and answer == '1 feature-support support no':
            self.skipTest(f'Runner lacks the Windows IPv{version} {protocol} socket options')
        self.assertEqual(answer, '1 feature-support support ok')

    def test_tcp(self):
        for version, family, address in FAMILIES:
            with self.subTest(version=version):
                self.require_transport('tcp', version)
                with socket.socket(family, socket.SOCK_STREAM) as listener:
                    listener.bind((address, 0))
                    listener.listen(1)
                    listener.settimeout(3)
                    port = listener.getsockname()[1]
                    cmd = f'send-probe ip-{version} {address} protocol tcp port {port} ttl 1 timeout 4'
                    with socket.socket(family, socket.SOCK_STREAM) as temporary:
                        temporary.bind((address, 0))
                        source = temporary.getsockname()[1]
                    line, = self.run_helper(f'1 {cmd} local-port {source} local-ip-{version} {address}')
                    self.assertRegex(line, rf'^1 reply ip-{version} {address} round-trip-time \d+$')
                    connection, peer = listener.accept()
                    connection.close()
                    self.assertEqual(peer[1], source)

                # A refused connection also identifies the destination.
                line, = self.run_helper(f'2 {cmd}')
                self.assertRegex(line, rf'^2 reply ip-{version} {address} round-trip-time \d+$')

    def test_udp_closed_port(self):
        for version, family, address in FAMILIES:
            with self.subTest(version=version):
                self.require_transport('udp', version)
                with socket.socket(family, socket.SOCK_DGRAM) as temporary:
                    temporary.bind((address, 0))
                    port = temporary.getsockname()[1]
                cmd = f'send-probe ip-{version} {address} protocol udp port {port} ttl 2 timeout 2'
                lines = self.run_helper(*(f'{i} {cmd}' for i in range(1, 5)))
                self.assertCountEqual([line.split()[0] for line in lines], ['1', '2', '3', '4'])
                for line in lines:
                    self.assertRegex(line, rf'^\d+ reply ip-{version} {address} round-trip-time \d+$')

    def test_udp_shared_source_port(self):
        for version, family, address in FAMILIES:
            with self.subTest(version=version), socket.socket(family, socket.SOCK_DGRAM) as listener:
                self.require_transport('udp', version)
                listener.bind((address, 0))
                listener.settimeout(2)
                port = listener.getsockname()[1]
                with socket.socket(family, socket.SOCK_DGRAM) as temporary:
                    temporary.bind((address, 0))
                    source = temporary.getsockname()[1]
                    with socket.socket(family, socket.SOCK_DGRAM) as closed:
                        closed.bind((address, 0))
                        destination = closed.getsockname()[1]
                cmd = f'send-probe ip-{version} {address} protocol udp local-port {source}'
                # Keep the first socket bound until timeout. Then reuse the
                # same source port to reach a closed destination port.
                lines = self.run_helper(f'1 {cmd} port {port} timeout 1',
                                        f'2 {cmd} port {destination} timeout 3')
                self.assertEqual(listener.recvfrom(512)[1][1], source)
                self.assertEqual(lines[0], '1 no-reply')
                self.assertRegex(lines[1], rf'^2 reply ip-{version} {address} round-trip-time \d+$')

    def test_udp_payload_and_timeout(self):
        for version, family, address in FAMILIES:
            with self.subTest(version=version), socket.socket(family, socket.SOCK_DGRAM) as listener:
                self.require_transport('udp', version)
                listener.bind((address, 0))
                listener.settimeout(4)
                port = listener.getsockname()[1]
                with socket.socket(family, socket.SOCK_DGRAM) as temporary:
                    temporary.bind((address, 0))
                    source = temporary.getsockname()[1]
                cmd = (f'9 send-probe ip-{version} {address} protocol udp port {port} '
                       f'local-port {source} local-ip-{version} {address} '
                       'ttl 1 timeout 1 size 80 bit-pattern 42\n')
                with subprocess.Popen(HELPER, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.PIPE) as process:
                    try:
                        process.stdin.write(cmd.encode('ascii'))
                        process.stdin.flush()
                        data, peer = listener.recvfrom(512)
                        self.assertEqual(peer[1], source)
                        self.assertEqual(data, b'*' * (52 if version == 4 else 32))
                        listener.sendto(b'ordinary UDP data', peer)
                        output, errors = process.communicate(timeout=6)
                        self.assertEqual((output, errors, process.returncode), (b'9 no-reply\n', b'', 0))
                    finally:
                        if process.poll() is None:
                            process.kill()

    def test_udp_time_exceeded(self):
        # Only the CI test fixture needs permission to synthesize loopback
        # ICMP. The executable under test uses ordinary Winsock sockets.
        for version, family, address in FAMILIES:
            with self.subTest(version=version), socket.socket(family, socket.SOCK_DGRAM) as listener:
                self.require_transport('udp', version)
                protocol = socket.IPPROTO_ICMP if version == 4 else socket.IPPROTO_ICMPV6
                try:
                    router = socket.socket(family, socket.SOCK_RAW, protocol)
                except PermissionError:
                    self.skipTest('The test fixture needs a loopback ICMP sender')
                with router, subprocess.Popen(HELPER, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                              stderr=subprocess.PIPE) as process:
                    try:
                        listener.bind((address, 0))
                        listener.settimeout(4)
                        port = listener.getsockname()[1]
                        command = (f'10 send-probe ip-{version} {address} protocol udp '
                                   f'port {port} ttl 1 timeout 3\n')
                        process.stdin.write(command.encode('ascii'))
                        process.stdin.flush()
                        data, peer = listener.recvfrom(512)
                        message = loopback_expiry(version, peer[1], port, data)
                        hop = '127.0.0.2' if version == 4 else address
                        router.bind((hop, 0))
                        router.sendto(message, (address, 0))
                        output, errors = process.communicate(timeout=8)
                        if sys.platform == 'win32' and f'ttl-expired ip-{version} {hop} '.encode() not in output:
                            from winsock_errors import diagnose
                            diagnose(version, family, address, loopback_expiry)
                        self.assertEqual((errors, process.returncode), (b'', 0))
                        self.assertRegex(output.decode('ascii'),
                                         rf'^10 ttl-expired ip-{version} {hop} round-trip-time \d+\n$')
                    finally:
                        if process.poll() is None:
                            process.kill()

    def test_overlapping_probes_and_eof(self):
        destinations = {
            'ip-4': '127.0.0.1',
            'ip-6': '::1',
        }
        families = {str(i): 'ip-4' if i % 2 else 'ip-6' for i in range(1, 15)}
        answers = self.run_helper(
            '1 send-probe ip-4 127.0.0.1 ttl 1 size 28 timeout 2',
            '2 send-probe ip-6 ::1 local-ip-6 ::1 '
            'ttl 3 tos 16 size 48 bit-pattern -258 timeout 2',
            *[f'{token} send-probe {family} {destinations[family]} ttl 2 timeout 2'
              for token, family in families.items() if int(token) > 2],
        )
        self.assertCountEqual([line.split()[0] for line in answers], families.keys())
        for line in answers:
            fields = line.split()
            self.assertEqual(len(fields), 6, line)
            token, result, family, address, rtt_key, rtt = fields
            self.assertEqual((result, family, address, rtt_key),
                             ('reply', families[token], destinations[family],
                              'round-trip-time'))
            self.assertTrue(rtt.isdecimal())

    def test_broken_output(self):
        with subprocess.Popen(HELPER, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
            process.stdout.close()
            try:
                process.stdin.write(b'1 check-support feature send-probe\n')
                process.stdin.flush()
                self.assertEqual(process.wait(timeout=30), 0)
            finally:
                if process.poll() is None:
                    process.kill()


FAMILIES = [(4, socket.AF_INET, '127.0.0.1'), (6, socket.AF_INET6, '::1')]


if __name__ == '__main__':
    HELPER = sys.argv[1:]
    if not HELPER:
        sys.exit('Usage: python test/win32-packet.py [runner ...] mtr-packet-win32.exe')
    unittest.main(argv=[sys.argv[0]])
