"""Loopback diagnostic for Winsock's UDP ICMP error delivery."""
import ctypes as c
import select
import socket
import time
import uuid


class Buffer(c.Structure):
    _fields_ = [('length', c.c_ulong), ('data', c.c_void_p)]


class Message(c.Structure):
    _fields_ = [('name', c.c_void_p), ('namelen', c.c_int),
                ('buffers', c.POINTER(Buffer)), ('count', c.c_ulong),
                ('control', Buffer), ('flags', c.c_ulong)]


def inspect_socket(sock, flags):
    dll = c.windll.ws2_32
    descriptor = c.c_size_t(sock.fileno())
    guid = uuid.UUID('f689d7c8-6f1f-436b-8a53-e54fe351c322').bytes_le
    entry = c.c_void_p()
    count = c.c_ulong()
    if dll.WSAIoctl(descriptor, 0xc8000006, guid, 16, c.byref(entry),
                    c.sizeof(entry), c.byref(count), None, None):
        raise c.WinError(dll.WSAGetLastError())
    receive = c.WINFUNCTYPE(c.c_int, c.c_size_t, c.POINTER(Message),
                            c.POINTER(c.c_ulong), c.c_void_p, c.c_void_p)(entry.value)
    name = c.create_string_buffer(128)
    data = c.create_string_buffer(512)
    control = c.create_string_buffer(512)
    msg = Message(c.addressof(name), 128, c.pointer(Buffer(512, c.addressof(data))),
                  1, Buffer(512, c.addressof(control)), flags)
    count.value = 0
    result = receive(descriptor, c.byref(msg), c.byref(count), None, None)
    error = dll.WSAGetLastError() if result else 0
    if error and not any(control.raw) and not any(name.raw):
        return str(error)
    return (f'{error}/{msg.flags:#x} sa={name.raw[:28].hex()} '
            f'bytes={count.value} cmsg={msg.control.length}/{control.raw[:32].hex()}')


def diagnose(version, family, address, make_icmp):
    protocol = socket.IPPROTO_ICMP if version == 4 else socket.IPPROTO_ICMPV6
    level = socket.IPPROTO_IP if version == 4 else socket.IPPROTO_IPV6
    for connected in (False, True):
        for reset in (True, False):
            for ttl in (False, True):
                with socket.socket(family, socket.SOCK_DGRAM) as probe, \
                        socket.socket(family, socket.SOCK_DGRAM) as listener, \
                        socket.socket(family, socket.SOCK_RAW, protocol) as router:
                    listener.bind((address, 0))
                    target = listener.getsockname()
                    listener.settimeout(1)
                    if not ttl:
                        listener.close()
                    probe.setsockopt(level, 75, 1)
                    for code in [0x9800000c, 0x9800000f]:
                        value, count = c.c_int(reset), c.c_ulong()
                        if c.windll.ws2_32.WSAIoctl(c.c_size_t(probe.fileno()), code,
                                                   c.byref(value), 4, None, 0,
                                                   c.byref(count), None, None):
                            print('ioctl', code, c.windll.ws2_32.WSAGetLastError())
                    probe.bind((address, 0))
                    probe.setblocking(False)
                    if connected:
                        probe.connect(target)
                        probe.send(b'test')
                    else:
                        probe.sendto(b'test', target)
                    if ttl:
                        data, peer = listener.recvfrom(256)
                        router.bind(('127.0.0.2' if version == 4 else address, 0))
                        router.sendto(make_icmp(version, peer[1], target[1], data), (address, 0))
                    time.sleep(0.10)
                    ready = select.select([probe], [], [probe], 0)
                    results = [inspect_socket(probe, flag) for flag in (0x1000, 0, 0x1000, 0)]
                    print('IPv%d connected=%d reset=%d ttl=%d read=%d err=%d' %
                          (version, connected, reset, ttl, bool(ready[0]), bool(ready[2])), *results)
