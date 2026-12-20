"""Check QEMU Ethernet captures independently of mtr's reports."""

from collections import Counter
from ipaddress import ip_address
from pathlib import Path
from struct import unpack_from
import sys

# Index is the original TTL or hop limit for a probe expiring at this node.
PATHS = {
    4: ('192.0.2.2', '192.0.2.1', '198.51.100.2', '203.0.113.2'),
    6: ('2001:db8:1::2', '2001:db8:1::1', '2001:db8:2::2', '2001:db8:3::2'),
}
LINKS = ('first', 'second', 'destination')
TCP, UDP = 6, 17


def frames(path):
    """Read QEMU's little-endian classic pcap, link type Ethernet."""
    data = path.read_bytes()
    if data[:4] != b'\xd4\xc3\xb2\xa1' or unpack_from('<I', data, 20)[0] != 1:
        raise ValueError(f'Unexpected capture header in {path.name}')
    pos = 24
    while pos < len(data):
        size, original = unpack_from('<II', data, pos + 8)
        pos += 16
        if size < 14 or size != original or pos + size > len(data):
            raise ValueError(f'Truncated frame in {path.name}')
        if data[pos + 12:pos + 14] in (b'\x08\x00', b'\x86\xdd'):
            yield data[pos + 14:pos + size]
        pos += size


def decode(ip):
    # Also used for quoted headers. The lab probes have no IPv6 extensions.
    if ip[0] >> 4 == 4:
        return (4, str(ip_address(ip[12:16])), str(ip_address(ip[16:20])),
                ip[8], ip[9], ip[(ip[0] & 15) * 4:])
    if ip[0] >> 4 == 6:
        return (6, str(ip_address(ip[8:24])), str(ip_address(ip[24:40])),
                ip[7], ip[6], ip[40:])
    raise ValueError('Unknown IP version')


def mode(proto, sport, dport):
    if proto == TCP:
        if dport == 80:
            return 'tcp'
        if dport == 8080 and 38000 <= sport <= 38008:
            return 'tcp-open'
    if proto == UDP:
        if dport == 56111 and sport == 48111:
            return 'udp-fixed'
        if 33434 <= dport <= 33442:
            return 'udp'


def observations(folder):
    outgoing = [Counter() for _ in LINKS]
    replies = Counter()
    for index, link in enumerate(LINKS):
        for packet in frames(folder / f'{link}.pcap'):
            family, src, dst, ttl, proto, body = decode(packet)
            route = PATHS[family]
            if (src, dst) == (route[0], route[3]):
                # Only a UDP datagram or the initial SYN, never an ACK or RST.
                if proto == UDP or (proto == TCP and body[13] & 0x12 == 0x02):
                    ports = unpack_from('!HH', body)
                    outgoing[index][family, index + ttl, proto, *ports] += 1
                continue
            if index or dst != route[0] or src not in route[1:]:
                continue
            hop = route.index(src)
            if proto == TCP and hop == 3:
                dport, sport = unpack_from('!HH', body)
                if (dport == 80 and body[13] & 4) or (dport == 8080 and body[13] & 0x12 == 0x12):
                    replies[family, hop, TCP, sport, dport] += 1
            elif proto == (1 if family == 4 else 58):
                # Require Time Exceeded from each router, Port Unreachable
                # from the destination, and a matching quoted transport.
                expired, refused = ((11, 0), (3, 3)) if family == 4 else ((3, 0), (1, 4))
                if tuple(body[:2]) != (expired if hop < 3 else refused):
                    continue
                version, client, target, _, inner, payload = decode(body[8:])
                if (version, client, target) != (family, route[0], route[3]):
                    continue
                if inner == UDP or (inner == TCP and hop < 3):
                    replies[family, hop, inner, *unpack_from('!HH', payload)] += 1
    return outgoing, replies


def check_packets(folder):
    outgoing, replies = observations(folder)
    # A hop-N probe must cross exactly N links with its TTL decreasing by
    # one each time. Count only replies matching the same protocol and ports.
    counts = Counter()
    for key, count in outgoing[0].items():
        family, hop, proto, sport, dport = key
        test = mode(proto, sport, dport)
        if test and 1 <= hop <= 3:
            matched = min(replies[key], *(link[key] for link in outgoing[:hop]))
            # Do not count TCP retransmissions more than once.
            counts[family, test, hop] += min(matched, 1 if proto == TCP else count)
    passed = True
    for family in PATHS:
        for test in ('udp', 'tcp', 'udp-fixed', 'tcp-open'):
            result = [counts[family, test, hop] for hop in (1, 2, 3)]
            print(f'IPv{family} {test} matched probe/reply pairs by hop: {result}')
            passed &= result == [3, 3, 3]
    return passed


if __name__ == '__main__':
    sys.exit(0 if check_packets(Path(sys.argv[1])) else 1)
