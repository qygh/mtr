/*  Native Windows packet helper for MTR.  SPDX-License-Identifier: GPL-2.0-only */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0a00
#endif

#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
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

#if !defined(_M_X64) && !defined(__x86_64__)
#error This helper targets Windows x64.
#endif

/*  Keep these limits aligned with packet/command.h and packet/probe.h.  */
enum {
    COMMAND_SIZE = 4096,
    MAX_PACKET_SIZE = 9000,
    MAX_PROBES = 10240,
    IPV4_ICMP_HEADER_SIZE = 28,
    IPV6_ICMP_HEADER_SIZE = 48,
    IPV6_REPLY_ADDRESS_OFFSET = sizeof(USHORT) + sizeof(ULONG)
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
};

struct probe_params {
    SOCKADDR_INET source;
    SOCKADDR_INET destination;
    long size;
    long timeout;
    long ttl;
    long tos;
    long pattern;
};

struct probe {
    struct helper *helper;
    HANDLE event;
    PTP_WAIT wait;
    int token;
    DWORD reply_size;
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

static void check_support(struct helper *helper, const struct command_t *command)
{
    const char *feature = NULL;
    const char *ip_version = NULL;
    const char *supported = "no";
    bool ipv4 = helper->icmp4 != INVALID_HANDLE_VALUE;
    bool ipv6 = helper->icmp6 != INVALID_HANDLE_VALUE;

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
    if (!strcmp(feature, "version")) {
        supported = MTR_WIN32_VERSION;
    } else if (!strcmp(feature, COMMAND_NAME_SEND_PROBE) ||
               (!strcmp(feature, COMMAND_ARG_IP4) && ipv4) ||
               (!strcmp(feature, COMMAND_ARG_IP6) && ipv6)) {
        supported = "ok";
    } else if (!strcmp(feature, COMMAND_PROTOCOL_ICMP) &&
               ((ipv4 && (!ip_version || !strcmp(ip_version, "4"))) ||
                (ipv6 && (!ip_version || !strcmp(ip_version, "6"))))) {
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
            if (strcmp(value, COMMAND_PROTOCOL_ICMP)) {
                return false;
            }
        } else if (!read_number(value, &number, &end) || *end) {
            return false;
        } else if (!strcmp(name, COMMAND_ARG_TTL) && number > 0 && number <= 255) {
            params->ttl = number;
        } else if (!strcmp(name, COMMAND_ARG_TOS) && number >= 0 && number <= 255) {
            params->tos = number;
        } else if (!strcmp(name, COMMAND_ARG_SIZE) && number >= 0 &&
                   number <= MAX_PACKET_SIZE) {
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
               error == IP_BAD_DESTINATION) {
        type = "invalid-argument";
    } else if (error == ERROR_INVALID_NETNAME || error == WSAEADDRNOTAVAIL ||
               error == IP_DEST_SCOPE_MISMATCH) {
        type = "address-not-available";
    } else if (error == ERROR_NOT_ENOUGH_MEMORY || error == IP_NO_RESOURCES) {
        type = "probes-exhausted";
    }

    if (type) {
        send_result(probe->helper, probe->token, "%s", type);
    } else {
        fprintf(stderr, "mtr-packet-win32: ICMP request failed (Windows error %lu)\n",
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

static void send_probe(struct helper *helper, const struct command_t *command)
{
    struct probe_params params = { .size = 64, .timeout = 10, .ttl = 255 };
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
    if (icmp == INVALID_HANDLE_VALUE) {
        send_result(helper, command->token, "invalid-argument reason ip-version-not-supported");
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
    probe->wait = CreateThreadpoolWait(on_probe_complete, probe, NULL);
    if (!probe->wait) {
        report_error(probe, GetLastError());
        release_probe(probe);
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
    if (helper.icmp4 == INVALID_HANDLE_VALUE && helper.icmp6 == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "mtr-packet-win32: cannot open ICMP (Windows error %lu)\n",
                (unsigned long)GetLastError());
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
