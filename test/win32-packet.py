#!/usr/bin/env python3

"""Exercise the native Windows helper over redirected streams."""

import subprocess
import sys
import unittest


class TestWin32Packet(unittest.TestCase):
    def run_helper(self, *commands):
        result = subprocess.run(
            HELPER, input=('\n'.join(commands) + '\n').encode('ascii'),
            capture_output=True, timeout=30,
        )
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertEqual(result.stderr, b'')
        self.assertNotIn(b'\r', result.stdout)
        return result.stdout.decode('ascii').splitlines()

    def test_capabilities(self):
        answers = self.run_helper(
            '1 check-support feature send-probe',
            '2 check-support feature ip-4',
            '3 check-support feature icmp ip-version 4',
            '4 check-support feature icmp ip-version 6',
            '5 check-support feature udp ip-version 4',
            '6 check-support feature version',
            '7 check-support feature ip-6',
            '8 check-support feature icmp',
            '9 check-support feature udp ip-version 6',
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
            '2 send-probe ip-4 127.0.0.1 protocol udp',
            '3 send-probe ip-4 127.0.0.1 timeout 4294967295',
            '4 send-probe ip-4 127.0.0.1 mark 1',
            '5 send-probe ip-4 127.0.0.1 extra ' + 'x' * 4096,
            '6 check-support ip-version 4',
            '7 check-support feature send-probe',
            '8 send-probe ip-6 ::1 local-ip-4 127.0.0.1',
            '9 send-probe ip-4 127.0.0.1 ip-6 ::1',
            '10 send-probe ip-6 invalid',
            '11 send-probe ip-6 fe80::1',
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
        ])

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


if __name__ == '__main__':
    HELPER = sys.argv[1:]
    if not HELPER:
        sys.exit('Usage: python test/win32-packet.py [runner ...] mtr-packet-win32.exe')
    unittest.main(argv=[sys.argv[0]])
