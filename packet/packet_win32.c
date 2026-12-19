/*  Native Windows packet helper for MTR.  SPDX-License-Identifier: GPL-2.0-only */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0a00
#endif

#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <mstcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <winternl.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmdparse.h"
#include "probe_limits.h"

/* Some MinGW versions lack these definitions from ws2def.h/ws2ipdef.h. */
#ifndef SIO_UDP_NETRESET
#define SIO_UDP_NETRESET _WSAIOW(IOC_VENDOR, 15)
#endif
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#ifndef TCP_FAIL_CONNECT_ON_ICMP_ERROR
#define TCP_FAIL_CONNECT_ON_ICMP_ERROR 18
#define TCP_ICMP_ERROR_INFO 19
#endif

/* Layout of ICMP_ERROR_INFO in the Windows SDK. */
struct tcp_icmp_info {
    SOCKADDR_INET sender;
    int protocol;
    BYTE type, code;
};

#if !defined(_M_X64) && !defined(__x86_64__)
#error This helper targets Windows x64.
#endif

enum {
    COMMAND_SIZE = 4096,
    IPV4_ICMP_HEADER_SIZE = 28,
    IPV6_ICMP_HEADER_SIZE = 48,
    IPV6_REPLY_ADDRESS_OFFSET = sizeof(USHORT) + sizeof(ULONG)
};

struct transports {
    bool tcp;
    bool udp;
    HANDLE fixed_udp;
};

struct helper {
    HANDLE icmp4;
    HANDLE icmp6;
    HANDLE stop;
    HANDLE input_thread;
    HANDLE output;
    SRWLOCK lock;
    CONDITION_VARIABLE drained;
    unsigned int outstanding;
    struct transports v4, v6;
    USHORT next_udp, next_tcp;
    LARGE_INTEGER frequency;
};

struct probe_params {
    SOCKADDR_INET source;
    SOCKADDR_INET destination;
    long size;
    long timeout;
    long ttl;
    long tos;
    long pattern;
    int protocol;
    USHORT port;
    USHORT local_port;
    bool device;
};

struct probe {
    struct helper *helper;
    HANDLE event;
    PTP_WAIT wait;
    int token;
    DWORD reply_size;
    SOCKET fd;
    int protocol;
    LARGE_INTEGER submitted, started;
    DWORD timeout;
    USHORT payload_size;
    HANDLE port_lock;
    SOCKADDR_INET source;
    SOCKADDR_INET destination;
    union {
        IP_OPTION_INFORMATION api;
        IP_OPTION_INFORMATION32 x64;
    } options;
};

static void send_result(struct helper *helper, int token, const char *format, ...)
{
    char line[160];
    va_list args;
    int prefix = snprintf(line, sizeof(line), "%d ", token);
    int length;
    DWORD written;

    va_start(args, format);
    length = vsnprintf(line + prefix, sizeof(line) - prefix - 1, format, args);
    va_end(args);
    if (length < 0 || (size_t)(prefix + length) >= sizeof(line) - 1) {
        fprintf(stderr, "mtr-packet-win32: protocol reply too long\n");
        return;
    }
    length += prefix;
    line[length++] = '\n';

    AcquireSRWLockExclusive(&helper->lock);
    if (WaitForSingleObject(helper->stop, 0) == WAIT_TIMEOUT &&
        (!WriteFile(helper->output, line, (DWORD)length, &written, NULL) ||
         written != (DWORD)length)) {
        SetEvent(helper->stop);
        CancelSynchronousIo(helper->input_thread);
    }
    ReleaseSRWLockExclusive(&helper->lock);
}

static bool read_number(const char *value, long *number, char **end)
{
    errno = 0;
    *number = strtol(value, end, 10);
    return *end != value && errno == 0;
}

static int set_number(SOCKET fd, int level, int option, DWORD value)
{
    return setsockopt(fd, level, option, (const char *)&value, sizeof(value));
}

static int enable_socket_errors(SOCKET fd, int protocol)
{
    DWORD size;
    BOOL enable = TRUE;

    if (protocol == IPPROTO_TCP) {
        /* One MTR sample should cause one SYN. In particular, Windows can
           otherwise retry a refused connection for about two seconds.
           A provider may deny this tuning without denying TCP tracing. */
        TCP_INITIAL_RTO_PARAMETERS rto = {
            TCP_INITIAL_RTO_UNSPECIFIED_RTT,
            TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS
        };
        WSAIoctl(fd, SIO_TCP_INITIAL_RTO, &rto, sizeof(rto),
                 NULL, 0, &size, NULL, NULL);
        return set_number(fd, IPPROTO_TCP, TCP_FAIL_CONNECT_ON_ICMP_ERROR, TRUE);
    }
    /* Request both TTL-expired and port-unreachable indications. */
    return WSAIoctl(fd, SIO_UDP_NETRESET, &enable, sizeof(enable),
                    NULL, 0, &size, NULL, NULL) ||
           WSAIoctl(fd, SIO_UDP_CONNRESET, &enable, sizeof(enable),
                    NULL, 0, &size, NULL, NULL);
}

static bool check_transport(int family, int protocol)
{
    SOCKET fd = socket(family, protocol == IPPROTO_TCP ? SOCK_STREAM : SOCK_DGRAM,
                       protocol);
    bool available;

    if (fd == INVALID_SOCKET) {
        return false;
    }
    available = !enable_socket_errors(fd, protocol);
    closesocket(fd);
    return available;
}

static struct transports check_transports(int family)
{
    struct transports support = {0};

    support.tcp = check_transport(family, IPPROTO_TCP);
    support.udp = check_transport(family, IPPROTO_UDP);
    return support;
}

static bool supports(const struct helper *helper, int family, int protocol)
{
    bool ipv6 = family == AF_INET6;
    const struct transports *sockets = ipv6 ? &helper->v6 : &helper->v4;

    if (protocol == IPPROTO_TCP) {
        return sockets->tcp;
    }
    if (protocol == IPPROTO_UDP) {
        return sockets->udp;
    }
    return (ipv6 ? helper->icmp6 : helper->icmp4) != INVALID_HANDLE_VALUE;
}

static bool supports_family(const struct helper *helper, int family)
{
    return supports(helper, family, IPPROTO_ICMP) ||
        supports(helper, family, IPPROTO_UDP) || supports(helper, family, IPPROTO_TCP);
}

static int protocol_number(const char *name)
{
    if (!strcmp(name, COMMAND_PROTOCOL_ICMP)) {
        return IPPROTO_ICMP;
    }
    if (!strcmp(name, COMMAND_PROTOCOL_TCP)) {
        return IPPROTO_TCP;
    }
    if (!strcmp(name, COMMAND_PROTOCOL_UDP)) {
        return IPPROTO_UDP;
    }
    return 0;
}

static void check_support(struct helper *helper, const struct command_t *command)
{
    const char *feature = NULL;
    const char *ip_version = NULL;
    const char *supported = "no";
    int protocol;

    for (int i = 0; i < command->argument_count; i++) {
        if (!strcmp(command->argument_name[i], "feature")) {
            feature = command->argument_value[i];
        } else if (!strcmp(command->argument_name[i], "ip-version")) {
            ip_version = command->argument_value[i];
        }
    }
    if (!feature || (ip_version && strcmp(ip_version, "4") &&
                     strcmp(ip_version, "6"))) {
        send_result(helper, command->token, "invalid-argument");
        return;
    }
    protocol = protocol_number(feature);
    if (!strcmp(feature, "version")) {
        supported = MTR_WIN32_VERSION;
    } else if (!strcmp(feature, COMMAND_NAME_SEND_PROBE) ||
               (!strcmp(feature, COMMAND_ARG_IP4) && supports_family(helper, AF_INET)) ||
               (!strcmp(feature, COMMAND_ARG_IP6) && supports_family(helper, AF_INET6))) {
        supported = "ok";
    } else if (protocol &&
               ((supports(helper, AF_INET, protocol) && (!ip_version || *ip_version == '4')) ||
                (supports(helper, AF_INET6, protocol) && (!ip_version || *ip_version == '6')))) {
        supported = "ok";
    }
    send_result(helper, command->token, "feature-support support %s", supported);
}

static bool read_address(const char *value, ADDRESS_FAMILY family, SOCKADDR_INET *address)
{
    void *bytes = family == AF_INET ?
        (void *)&address->Ipv4.sin_addr : (void *)&address->Ipv6.sin6_addr;

    if ((address->si_family && address->si_family != family) ||
        InetPtonA(family, value, bytes) != 1) {
        return false;
    }
    address->si_family = family;
    return true;
}

static bool parse_probe(const struct command_t *command, struct probe_params *params)
{
    for (int i = 0; i < command->argument_count; i++) {
        const char *name = command->argument_name[i];
        const char *value = command->argument_value[i];
        long number;
        char *end;

        if (!strcmp(name, COMMAND_ARG_IP4)) {
            if (!read_address(value, AF_INET, &params->destination)) {
                return false;
            }
        } else if (!strcmp(name, COMMAND_ARG_IP6)) {
            if (!read_address(value, AF_INET6, &params->destination) ||
                IN6_IS_ADDR_LINKLOCAL(&params->destination.Ipv6.sin6_addr)) {
                return false;
            }
        } else if (!strcmp(name, COMMAND_ARG_LOCAL_IP4)) {
            if (!read_address(value, AF_INET, &params->source)) {
                return false;
            }
        } else if (!strcmp(name, COMMAND_ARG_LOCAL_IP6)) {
            if (!read_address(value, AF_INET6, &params->source)) {
                return false;
            }
        } else if (!strcmp(name, COMMAND_ARG_PROTOCOL)) {
            params->protocol = protocol_number(value);
            if (!params->protocol) {
                return false;
            }
        } else if (!strcmp(name, COMMAND_ARG_LOCAL_DEVICE)) {
            /* The frontend resolves the Linux interface to a source IP. */
            params->device = true;
        } else if (!read_number(value, &number, &end) || *end) {
            return false;
        } else if (!strcmp(name, COMMAND_ARG_PORT) && number > 0 && number <= 65535) {
            params->port = (USHORT)number;
        } else if (!strcmp(name, COMMAND_ARG_LOCAL_PORT) && number > 0 && number <= 65535) {
            params->local_port = (USHORT)number;
        } else if (!strcmp(name, COMMAND_ARG_TTL) && number > 0 && number <= 255) {
            params->ttl = number;
        } else if (!strcmp(name, COMMAND_ARG_TOS) && number >= 0 && number <= 255) {
            params->tos = number;
        } else if (!strcmp(name, COMMAND_ARG_SIZE) && number >= 0 &&
                   number <= PACKET_BUFFER_SIZE) {
            params->size = number;
        } else if (!strcmp(name, COMMAND_ARG_BIT_PATTERN)) {
            /*  MTR encodes randomized bytes as signed integers.  */
            params->pattern = number;
        } else if (!strcmp(name, COMMAND_ARG_TIMEOUT) && number >= 0 &&
                   (unsigned long)number <= MAXDWORD / 1000) {
            params->timeout = number;
        } else {
            return false;
        }
    }
    if (!params->source.si_family) {
        params->source.si_family = params->destination.si_family;
    }
    if ((params->protocol == IPPROTO_ICMP && (params->port || params->local_port)) ||
        (params->device && (params->source.si_family == AF_INET ?
            params->source.Ipv4.sin_addr.s_addr == INADDR_ANY :
            IN6_IS_ADDR_UNSPECIFIED(&params->source.Ipv6.sin6_addr)))) {
        return false;
    }
    return params->destination.si_family &&
        params->destination.si_family == params->source.si_family;
}

static const char *reply_type(DWORD status)
{
    switch (status) {
    case IP_SUCCESS:
        return "reply";
    case IP_TTL_EXPIRED_TRANSIT:
        return "ttl-expired";
    case IP_DEST_NET_UNREACHABLE:
    case ERROR_NETWORK_UNREACHABLE:
        return "no-route-network";
    case IP_DEST_HOST_UNREACHABLE:
    case IP_DEST_PROT_UNREACHABLE:
    case IP_DEST_PORT_UNREACHABLE:
    case IP_DEST_UNREACHABLE:
    case IP_BAD_ROUTE:
    case ERROR_HOST_UNREACHABLE:
        return "no-route-host";
    default:
        return NULL;
    }
}

static void report_error(struct probe *probe, DWORD error)
{
    const char *type = reply_type(error);

    if (error == ERROR_SUCCESS || error == IP_REQ_TIMED_OUT ||
        error == ERROR_TIMEOUT || error == IP_TTL_EXPIRED_TRANSIT ||
        error == IP_TTL_EXPIRED_REASSEM || error == IP_SOURCE_QUENCH) {
        type = "no-reply";
    } else if (error == ERROR_ACCESS_DENIED || error == WSAEACCES) {
        type = "permission-denied";
    } else if (error == ERROR_INVALID_PARAMETER || error == IP_BAD_OPTION ||
               error == IP_BAD_DESTINATION || error == WSAEINVAL ||
               error == WSAENOPROTOOPT) {
        type = "invalid-argument";
    } else if (error == WSAEADDRINUSE) {
        type = "address-in-use";
    } else if (error == WSAENETUNREACH) {
        type = "no-route-network";
    } else if (error == WSAEHOSTUNREACH) {
        type = "no-route-host";
    } else if (error == WSAETIMEDOUT) {
        type = "no-reply";
    } else if (error == ERROR_INVALID_NETNAME || error == WSAEADDRNOTAVAIL ||
               error == IP_DEST_SCOPE_MISMATCH) {
        type = "address-not-available";
    } else if (error == ERROR_NOT_ENOUGH_MEMORY || error == IP_NO_RESOURCES ||
               error == WSAEMFILE || error == WSAENOBUFS) {
        type = "probes-exhausted";
    }

    if (type) {
        send_result(probe->helper, probe->token, "%s", type);
    } else {
        fprintf(stderr, "mtr-packet-win32: probe failed (Windows error %lu)\n",
                (unsigned long)error);
        send_result(probe->helper, probe->token, "unexpected-error winerror %lu",
                    (unsigned long)error);
    }
}

static void report_reply(struct probe *probe)
{
    ADDRESS_FAMILY family = probe->destination.si_family;
    SOCKADDR_INET address;
    const void *bytes;
    const char *type, *ip_key;
    char ip[INET6_ADDRSTRLEN];
    DWORD status, rtt_ms;
    bool has_address;
    unsigned long rtt;

    if (family == AF_INET6) {
        const ICMPV6_ECHO_REPLY *reply = (const ICMPV6_ECHO_REPLY *)(probe + 1);

        /*
           The Windows SDK packs IPV6_ADDRESS_EX. Some MinGW headers pad the
           flowinfo field, but the IP Helper API always returns packed bytes.
        */
        memcpy(&address.Ipv6.sin6_addr,
               (const unsigned char *)&reply->Address + IPV6_REPLY_ADDRESS_OFFSET,
               sizeof(address.Ipv6.sin6_addr));
        bytes = &address.Ipv6.sin6_addr;
        has_address = !IN6_IS_ADDR_UNSPECIFIED(&address.Ipv6.sin6_addr);
        ip_key = COMMAND_ARG_IP6;
        status = reply->Status;
        rtt_ms = reply->RoundTripTime;
    } else {
        const ICMP_ECHO_REPLY32 *reply = (const ICMP_ECHO_REPLY32 *)(probe + 1);

        address.Ipv4.sin_addr.s_addr = reply->Address;
        bytes = &address.Ipv4.sin_addr;
        has_address = reply->Address != INADDR_ANY;
        ip_key = COMMAND_ARG_IP4;
        status = reply->Status;
        rtt_ms = reply->RoundTripTime;
    }
    type = reply_type(status);
    if (!type || !has_address) {
        report_error(probe, status);
        return;
    }

    if (!InetNtopA(family, bytes, ip, sizeof(ip))) {
        report_error(probe, (DWORD)WSAGetLastError());
        return;
    }

    /*  The frontend stores the wire RTT in a signed int.  */
    rtt = rtt_ms > INT_MAX / 1000 ? INT_MAX : rtt_ms * 1000UL;
    send_result(probe->helper, probe->token, "%s %s %s round-trip-time %lu",
                type, ip_key, ip, rtt);
}

static void report_completion(struct probe *probe, DWORD replies, DWORD error)
{
    if (replies) {
        report_reply(probe);
        return;
    }

    if (probe->destination.si_family == AF_INET6 && error != IP_SUCCESS &&
        reply_type(error)) {
        const ICMPV6_ECHO_REPLY *reply = (const ICMPV6_ECHO_REPLY *)(probe + 1);

        /*  A completed ICMPv6 error can carry the router despite a zero count.  */
        if (reply->Status == error) {
            report_reply(probe);
            return;
        }
    }

    report_error(probe, error);
}

static void release_probe(struct probe *probe)
{
    struct helper *helper = probe->helper;

    if (probe->wait) {
        CloseThreadpoolWait(probe->wait);
    }
    if (probe->fd != INVALID_SOCKET) {
        closesocket(probe->fd);
    }
    if (probe->port_lock) {
        SetEvent(probe->port_lock);
    }
    if (probe->event) {
        CloseHandle(probe->event);
    }
    free(probe);
    AcquireSRWLockExclusive(&helper->lock);
    if (--helper->outstanding == 0) {
        WakeConditionVariable(&helper->drained);
    }
    ReleaseSRWLockExclusive(&helper->lock);
}

static VOID CALLBACK on_probe_complete(
    PTP_CALLBACK_INSTANCE instance, PVOID context, PTP_WAIT wait,
    TP_WAIT_RESULT wait_result)
{
    struct probe *probe = context;
    DWORD replies;

    (void)instance;
    (void)wait;
    (void)wait_result;
    SetLastError(ERROR_SUCCESS);
    replies = probe->destination.si_family == AF_INET6 ?
        Icmp6ParseReplies(probe + 1, probe->reply_size) :
        IcmpParseReplies(probe + 1, probe->reply_size);
    report_completion(probe, replies, GetLastError());
    release_probe(probe);
}

/* A socket belongs to exactly one probe, including all its ICMP errors. */
static void report_socket_address(struct probe *probe, const char *type,
                                  const SOCKADDR_INET *address)
{
    bool ipv6 = probe->destination.si_family == AF_INET6;
    char ip[INET6_ADDRSTRLEN];
    const void *bytes = ipv6 ? (const void *)&address->Ipv6.sin6_addr :
                               (const void *)&address->Ipv4.sin_addr;
    LARGE_INTEGER now;
    double elapsed;
    unsigned long us;

    if (address->si_family != probe->destination.si_family ||
        (ipv6 ? IN6_IS_ADDR_UNSPECIFIED(&address->Ipv6.sin6_addr) :
                address->Ipv4.sin_addr.s_addr == INADDR_ANY) ||
        !InetNtopA(address->si_family, bytes, ip, sizeof(ip))) {
        send_result(probe->helper, probe->token, "no-reply");
        return;
    }
    QueryPerformanceCounter(&now);
    elapsed = (double)(now.QuadPart - probe->started.QuadPart) * 1000000.0 /
              (double)probe->helper->frequency.QuadPart;
    us = elapsed >= INT_MAX ? INT_MAX : (unsigned long)elapsed;
    send_result(probe->helper, probe->token, "%s %s %s round-trip-time %lu",
                type, ipv6 ? COMMAND_ARG_IP6 : COMMAND_ARG_IP4, ip, us);
}

static void report_socket_icmp(struct probe *probe, const SOCKADDR_INET *sender,
                               int protocol, BYTE type, BYTE code)
{
    bool ipv6 = probe->destination.si_family == AF_INET6;

    if (protocol == (ipv6 ? IPPROTO_ICMPV6 : IPPROTO_ICMP) &&
        sender->si_family == probe->destination.si_family) {
        if (type == (ipv6 ? 3 : 11) && code == 0) {
            report_socket_address(probe, "ttl-expired", sender);
            return;
        }
        if (type == (ipv6 ? 1 : 3)) {
            report_socket_address(probe, "no-route-host", sender);
            return;
        }
    }
    send_result(probe->helper, probe->token, "no-reply");
}

static void finish_tcp(struct probe *probe, int error)
{
    struct tcp_icmp_info info = {0};
    int size = sizeof(info);

    if (error == 0 || error == WSAECONNREFUSED) {
        report_socket_address(probe, "reply", &probe->destination);
    } else if (error == WSAEHOSTUNREACH &&
               !getsockopt(probe->fd, IPPROTO_TCP, TCP_ICMP_ERROR_INFO,
                           (char *)&info, &size) && size == sizeof(info)) {
        report_socket_icmp(probe, &info.sender, info.protocol, info.type, info.code);
    } else {
        report_error(probe, (DWORD)error);
    }
}

/* Winsock returns the ICMP sender in the source address even on a UDP
   reset. Ordinary UDP data, including truncated data, is never a hop. */
static bool read_udp_error(struct probe *probe)
{
    SOCKADDR_INET sender = {0};
    int size = sizeof(sender);
    char discard;
    int error;

    if (recvfrom(probe->fd, &discard, sizeof(discard), 0,
                 (SOCKADDR *)&sender, &size) != SOCKET_ERROR) {
        return false;
    }
    error = WSAGetLastError();
    if (error == WSAEWOULDBLOCK || error == WSAEMSGSIZE) {
        return false;
    }
    if (error == WSAENETRESET) {
        report_socket_address(probe, "ttl-expired", &sender);
    } else if (error == WSAECONNRESET) {
        report_socket_address(probe, "reply", &probe->destination);
    } else {
        report_error(probe, (DWORD)error);
    }
    return true;
}

static void send_socket_probe(struct probe *probe);

static void wait_for_event(struct probe *probe, HANDLE event)
{
    LARGE_INTEGER now, due;
    FILETIME relative;
    LONGLONG remaining;

    QueryPerformanceCounter(&now);
    remaining = (LONGLONG)probe->timeout * 10000 -
        (LONGLONG)((double)(now.QuadPart - probe->submitted.QuadPart) * 10000000.0 /
                   (double)probe->helper->frequency.QuadPart);
    if (remaining <= 0 || WaitForSingleObject(probe->helper->stop, 0) == WAIT_OBJECT_0) {
        send_result(probe->helper, probe->token, "no-reply");
        release_probe(probe);
        return;
    }
    due.QuadPart = -remaining;
    relative.dwLowDateTime = due.LowPart;
    relative.dwHighDateTime = (DWORD)due.HighPart;
    SetThreadpoolWait(probe->wait, event, &relative);
}

static VOID CALLBACK on_socket_ready(
    PTP_CALLBACK_INSTANCE instance, PVOID context, PTP_WAIT wait,
    TP_WAIT_RESULT wait_result)
{
    struct probe *probe = context;
    WSANETWORKEVENTS events = {0};

    (void)instance;
    (void)wait;
    if (probe->fd == INVALID_SOCKET) {
        /* A queued UDP probe has not yet acquired the fixed source port. */
        if (wait_result == WAIT_TIMEOUT) {
            send_result(probe->helper, probe->token, "no-reply");
            release_probe(probe);
        } else {
            probe->port_lock = probe->destination.si_family == AF_INET6 ?
                probe->helper->v6.fixed_udp : probe->helper->v4.fixed_udp;
            send_socket_probe(probe);
        }
        return;
    }
    if (WSAEnumNetworkEvents(probe->fd, probe->event, &events)) {
        report_error(probe, (DWORD)WSAGetLastError());
    } else if (probe->protocol == IPPROTO_TCP) {
        if (events.lNetworkEvents & FD_CONNECT) {
            finish_tcp(probe, events.iErrorCode[FD_CONNECT_BIT]);
        } else if (wait_result == WAIT_TIMEOUT) {
            send_result(probe->helper, probe->token, "no-reply");
        } else {
            wait_for_event(probe, probe->event);
            return;
        }
    } else if (!read_udp_error(probe)) {
        wait_for_event(probe, probe->event);
        return;
    }
    release_probe(probe);
}

/* The input thread assigns ports before handing the socket to a wait. */
static USHORT next_port(USHORT *counter)
{
    USHORT port = *counter;
    *counter = port == USHRT_MAX ? MTR_FIRST_PORT : (USHORT)(port + 1);
    return port;
}

static void start_socket_probe(struct probe *probe, const struct probe_params *params)
{
    bool ipv6 = probe->destination.si_family == AF_INET6;
    bool tcp = probe->protocol == IPPROTO_TCP;
    USHORT local = params->local_port, port = params->port;

    if (tcp) {
        if (local) {
            if (!probe->helper->next_tcp) {
                probe->helper->next_tcp = local;
            }
            local = next_port(&probe->helper->next_tcp);
        }
        if (!port) {
            port = 80;
        }
    } else if (!port) {
        port = next_port(&probe->helper->next_udp);
    }

    if (ipv6) {
        probe->source.Ipv6.sin6_port = htons(local);
        probe->destination.Ipv6.sin6_port = htons(port);
    } else {
        probe->source.Ipv4.sin_port = htons(local);
        probe->destination.Ipv4.sin_port = htons(port);
    }
    /* Winsock identifies an ICMP error by socket, without a probe ID.
       For -L, serialize binds per family and count waiting time against
       the probe deadline. Other probes continue concurrently. */
    if (!tcp && local) {
        struct transports *sockets = ipv6 ? &probe->helper->v6 : &probe->helper->v4;
        if (!sockets->fixed_udp) {
            sockets->fixed_udp = CreateEventW(NULL, FALSE, TRUE, NULL);
            if (!sockets->fixed_udp) {
                report_error(probe, GetLastError());
                release_probe(probe);
                return;
            }
        }
        if (WaitForSingleObject(sockets->fixed_udp, 0) != WAIT_OBJECT_0) {
            wait_for_event(probe, sockets->fixed_udp);
            return;
        }
        probe->port_lock = sockets->fixed_udp;
    }
    send_socket_probe(probe);
}

static void send_socket_probe(struct probe *probe)
{
    int family = probe->destination.si_family;
    bool ipv6 = family == AF_INET6;
    bool tcp = probe->protocol == IPPROTO_TCP;
    int length = ipv6 ? sizeof(SOCKADDR_IN6) : sizeof(SOCKADDR_IN);
    int level = ipv6 ? IPPROTO_IPV6 : IPPROTO_IP;
    DWORD tos = probe->options.x64.Tos;
    const char *payload = (const char *)(probe + 1) + probe->reply_size;
    int error;
    SOCKET fd = socket(family, tcp ? SOCK_STREAM : SOCK_DGRAM, probe->protocol);

    probe->fd = fd;
    if (fd == INVALID_SOCKET ||
        enable_socket_errors(fd, probe->protocol) ||
        set_number(fd, level, ipv6 ? IPV6_UNICAST_HOPS : IP_TTL, probe->options.x64.Ttl) ||
        (tos && set_number(fd, level, ipv6 ? IPV6_TCLASS : IP_TOS, tos)) ||
        bind(fd, (SOCKADDR *)&probe->source, length) ||
        WSAEventSelect(fd, probe->event, tcp ? FD_CONNECT : FD_READ)) {
        report_error(probe, (DWORD)WSAGetLastError());
        release_probe(probe);
        return;
    }

    QueryPerformanceCounter(&probe->started);
    error = connect(fd, (SOCKADDR *)&probe->destination, length) ? WSAGetLastError() : 0;
    if (tcp) {
        if (error == WSAEWOULDBLOCK) {
            wait_for_event(probe, probe->event);
            return;
        }
        finish_tcp(probe, error);
    } else if (error) {
        report_error(probe, (DWORD)error);
    } else if (send(fd, payload, probe->payload_size, 0) == SOCKET_ERROR) {
        report_error(probe, (DWORD)WSAGetLastError());
    } else if (!read_udp_error(probe)) {
        wait_for_event(probe, probe->event);
        return;
    }
    release_probe(probe);
}

static void send_probe(struct helper *helper, const struct command_t *command)
{
    struct probe_params params = { .size = 64, .timeout = 10, .ttl = 255,
                                   .protocol = IPPROTO_ICMP };
    struct probe *probe;
    USHORT payload_size;
    DWORD reply_size, timeout, replies, error;
    HANDLE icmp;
    int header_size;
    size_t reply_header_size;
    char *payload;
    bool ipv6;

    if (!parse_probe(command, &params)) {
        send_result(helper, command->token, "invalid-argument");
        return;
    }
    ipv6 = params.destination.si_family == AF_INET6;
    icmp = ipv6 ? helper->icmp6 : helper->icmp4;
    if (!supports(helper, params.destination.si_family, params.protocol)) {
        send_result(helper, command->token, "invalid-argument reason protocol-not-supported");
        return;
    }
    header_size = ipv6 ? IPV6_ICMP_HEADER_SIZE : IPV4_ICMP_HEADER_SIZE;
    payload_size = params.size > header_size ? (USHORT)(params.size - header_size) : 0;
    reply_header_size = ipv6 ? sizeof(ICMPV6_ECHO_REPLY) : sizeof(ICMP_ECHO_REPLY);
    reply_size = (DWORD)(reply_header_size + payload_size + 8 + sizeof(IO_STATUS_BLOCK));
    if (ipv6) {
        /*  ICMPv6 errors can quote the original IPv6 and echo headers.  */
        reply_size += IPV6_ICMP_HEADER_SIZE;
    }
    probe = calloc(1, sizeof(*probe) + reply_size + payload_size);
    AcquireSRWLockExclusive(&helper->lock);
    if (!probe || helper->outstanding >= MAX_PROBES) {
        ReleaseSRWLockExclusive(&helper->lock);
        free(probe);
        send_result(helper, command->token, "probes-exhausted");
        return;
    }
    helper->outstanding++;
    ReleaseSRWLockExclusive(&helper->lock);

    probe->fd = INVALID_SOCKET;
    probe->protocol = params.protocol;
    probe->helper = helper;
    probe->token = command->token;
    probe->reply_size = reply_size;
    probe->source = params.source;
    probe->destination = params.destination;
    probe->options.x64.Ttl = (UCHAR)params.ttl;
    probe->options.x64.Tos = (UCHAR)params.tos;
    payload = (char *)(probe + 1) + reply_size;
    memset(payload, (unsigned char)params.pattern, payload_size);
    timeout = params.timeout ? (DWORD)params.timeout * 1000 : 1;

    probe->event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!probe->event) {
        report_error(probe, GetLastError());
        release_probe(probe);
        return;
    }
    probe->wait = CreateThreadpoolWait(params.protocol == IPPROTO_ICMP ?
        on_probe_complete : on_socket_ready, probe, NULL);
    if (!probe->wait) {
        report_error(probe, GetLastError());
        release_probe(probe);
        return;
    }

    if (params.protocol != IPPROTO_ICMP) {
        QueryPerformanceCounter(&probe->submitted);
        probe->timeout = timeout;
        probe->payload_size = payload_size;
        start_socket_probe(probe, &params);
        return;
    }

    SetLastError(ERROR_SUCCESS);
    if (ipv6) {
        replies = Icmp6SendEcho2(icmp, probe->event, NULL, NULL,
                                 &probe->source.Ipv6, &probe->destination.Ipv6,
                                 payload, payload_size, &probe->options.api,
                                 probe + 1, reply_size, timeout);
    } else if (probe->source.Ipv4.sin_addr.s_addr == INADDR_ANY) {
        replies = IcmpSendEcho2(icmp, probe->event, NULL, NULL,
                                probe->destination.Ipv4.sin_addr.s_addr, payload, payload_size,
                                &probe->options.api, probe + 1, reply_size, timeout);
    } else {
        replies = IcmpSendEcho2Ex(icmp, probe->event, NULL, NULL,
                                  probe->source.Ipv4.sin_addr.s_addr,
                                  probe->destination.Ipv4.sin_addr.s_addr, payload,
                                  payload_size, &probe->options.api, probe + 1,
                                  reply_size, timeout);
    }
    error = GetLastError();
    if (!replies && error == ERROR_IO_PENDING) {
        /*  A manual-reset event retains completion even if it fires here.  */
        SetThreadpoolWait(probe->wait, probe->event, NULL);
        return;
    }
    report_completion(probe, replies, error);
    release_probe(probe);
}

static void dispatch(struct helper *helper, char *line, bool discard)
{
    long token;
    char *end;
    struct command_t command;
    bool valid_token = read_number(line, &token, &end) &&
        token >= INT_MIN && token <= INT_MAX && isspace((unsigned char)*end);

    if (discard || !valid_token || parse_command(&command, line)) {
        send_result(helper, valid_token ? (int)token : 0, "invalid-argument");
    } else if (!strcmp(command.command_name, "check-support")) {
        check_support(helper, &command);
    } else if (!strcmp(command.command_name, COMMAND_NAME_SEND_PROBE)) {
        send_probe(helper, &command);
    } else {
        send_result(helper, command.token, "unknown-command");
    }
}

static int read_commands(struct helper *helper, HANDLE input)
{
    char chunk[COMMAND_SIZE];
    char line[COMMAND_SIZE];
    size_t used = 0;
    bool discard = false;
    bool peek_pipe = GetFileType(input) == FILE_TYPE_PIPE;

    while (WaitForSingleObject(helper->stop, 0) == WAIT_TIMEOUT) {
        DWORD limit = sizeof(chunk), length = 0;
        BOOL success;

        if (peek_pipe) {
            DWORD available;

            /*  Keep stdin interruptible if the other end closes stdout.  */
            success = PeekNamedPipe(input, NULL, 0, NULL, &available, NULL);
            if (!success) {
                DWORD error = GetLastError();

                if (error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION) {
                    peek_pipe = false;
                    continue;
                }
                SetLastError(error);
            }
            if (success && !available) {
                WaitForSingleObject(helper->stop, 10);
                continue;
            }
            if (success && available < limit) {
                limit = available;
            }
        } else {
            success = TRUE;
        }

        if (success && WaitForSingleObject(helper->stop, 0) != WAIT_TIMEOUT) {
            break;
        }
        if (!success || !ReadFile(input, chunk, limit, &length, NULL)) {
            DWORD error = GetLastError();

            if (error == ERROR_BROKEN_PIPE || error == ERROR_HANDLE_EOF ||
                error == ERROR_NO_DATA || error == ERROR_OPERATION_ABORTED) {
                return EXIT_SUCCESS;
            }
            fprintf(stderr, "mtr-packet-win32: input failed (Windows error %lu)\n",
                    (unsigned long)error);
            return EXIT_FAILURE;
        }
        if (!length) {
            break;
        }
        for (DWORD i = 0; i < length; i++) {
            if (chunk[i] == '\n') {
                line[used] = '\0';
                dispatch(helper, line, discard);
                used = 0;
                discard = false;
                if (WaitForSingleObject(helper->stop, 0) != WAIT_TIMEOUT) {
                    break;
                }
            } else if (used >= sizeof(line) - 1 || !chunk[i]) {
                discard = true;
            } else if (!discard) {
                line[used++] = chunk[i];
            }
        }
    }
    return EXIT_SUCCESS;
}

int main(void)
{
    struct helper helper = {0};
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE process = GetCurrentProcess();
    int result = EXIT_FAILURE;
    WSADATA winsock;
    int error = WSAStartup(MAKEWORD(2, 2), &winsock);

    if (error) {
        fprintf(stderr, "mtr-packet-win32: Winsock startup failed (error %d)\n", error);
        return result;
    }

    helper.icmp4 = IcmpCreateFile();
    helper.icmp6 = Icmp6CreateFile();
    helper.v4 = check_transports(AF_INET);
    helper.v6 = check_transports(AF_INET6);
    helper.next_udp = MTR_FIRST_PORT;
    QueryPerformanceFrequency(&helper.frequency);
    if (!supports_family(&helper, AF_INET) && !supports_family(&helper, AF_INET6)) {
        fprintf(stderr, "mtr-packet-win32: no supported probe transport\n");
        WSACleanup();
        return result;
    }

    helper.output = GetStdHandle(STD_OUTPUT_HANDLE);
    helper.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (helper.stop &&
        DuplicateHandle(process, GetCurrentThread(), process, &helper.input_thread,
                        0, FALSE, DUPLICATE_SAME_ACCESS)) {
        InitializeSRWLock(&helper.lock);
        InitializeConditionVariable(&helper.drained);
        result = read_commands(&helper, input);
        AcquireSRWLockExclusive(&helper.lock);
        while (helper.outstanding) {
            SleepConditionVariableSRW(&helper.drained, &helper.lock, INFINITE, 0);
        }
        ReleaseSRWLockExclusive(&helper.lock);
        CloseHandle(helper.input_thread);
    } else {
        fprintf(stderr, "mtr-packet-win32: cannot initialize pipes (Windows error %lu)\n",
                (unsigned long)GetLastError());
    }
    if (helper.v4.fixed_udp) {
        CloseHandle(helper.v4.fixed_udp);
    }
    if (helper.v6.fixed_udp) {
        CloseHandle(helper.v6.fixed_udp);
    }
    if (helper.stop) {
        CloseHandle(helper.stop);
    }
    if (helper.icmp4 != INVALID_HANDLE_VALUE) {
        IcmpCloseHandle(helper.icmp4);
    }
    if (helper.icmp6 != INVALID_HANDLE_VALUE) {
        IcmpCloseHandle(helper.icmp6);
    }
    WSACleanup();
    return result;
}
