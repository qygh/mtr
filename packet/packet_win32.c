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
    IPV4_ICMP_HEADER_SIZE = 28
};

struct helper {
    HANDLE icmp;
    HANDLE stop;
    HANDLE input_thread;
    HANDLE output;
    SRWLOCK lock;
    CONDITION_VARIABLE drained;
    unsigned int outstanding;
};

struct probe_params {
    IPAddr source;
    IPAddr destination;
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
               !strcmp(feature, COMMAND_ARG_IP4) ||
               (!strcmp(feature, COMMAND_PROTOCOL_ICMP) &&
                (!ip_version || !strcmp(ip_version, "4")))) {
        supported = "ok";
    }
    send_result(helper, command->token, "feature-support support %s", supported);
}

static bool read_ipv4(const char *value, IPAddr *address)
{
    struct in_addr parsed;

    if (InetPtonA(AF_INET, value, &parsed) != 1) {
        return false;
    }
    *address = parsed.s_addr;
    return true;
}

static bool parse_probe(const struct command_t *command, struct probe_params *params)
{
    bool has_destination = false;

    for (int i = 0; i < command->argument_count; i++) {
        const char *name = command->argument_name[i];
        const char *value = command->argument_value[i];
        long number;
        char *end;

        if (!strcmp(name, COMMAND_ARG_IP4)) {
            if (!read_ipv4(value, &params->destination)) {
                return false;
            }
            has_destination = true;
        } else if (!strcmp(name, COMMAND_ARG_LOCAL_IP4)) {
            if (!read_ipv4(value, &params->source)) {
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
    return has_destination;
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
    } else if (error == ERROR_INVALID_NETNAME || error == WSAEADDRNOTAVAIL) {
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
    const ICMP_ECHO_REPLY32 *reply = (const ICMP_ECHO_REPLY32 *)(probe + 1);
    struct in_addr address;
    char ip[INET_ADDRSTRLEN];
    const char *type = reply_type(reply->Status);
    unsigned long rtt;

    if (!type || reply->Address == INADDR_ANY) {
        report_error(probe, reply->Status);
        return;
    }

    address.s_addr = reply->Address;
    if (!InetNtopA(AF_INET, &address, ip, sizeof(ip))) {
        report_error(probe, (DWORD)WSAGetLastError());
        return;
    }

    /*  The frontend stores the wire RTT in a signed int.  */
    rtt = reply->RoundTripTime > INT_MAX / 1000 ?
        INT_MAX : reply->RoundTripTime * 1000UL;
    send_result(probe->helper, probe->token, "%s ip-4 %s round-trip-time %lu",
                type, ip, rtt);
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

    (void)instance;
    (void)wait;
    (void)wait_result;
    SetLastError(ERROR_SUCCESS);
    if (IcmpParseReplies(probe + 1, probe->reply_size)) {
        report_reply(probe);
    } else {
        report_error(probe, GetLastError());
    }
    release_probe(probe);
}

static void send_probe(struct helper *helper, const struct command_t *command)
{
    struct probe_params params = { .size = 64, .timeout = 10, .ttl = 255 };
    struct probe *probe;
    USHORT payload_size;
    DWORD reply_size, timeout, replies, error;
    char *payload;

    if (!parse_probe(command, &params)) {
        send_result(helper, command->token, "invalid-argument");
        return;
    }
    payload_size = params.size > IPV4_ICMP_HEADER_SIZE ?
        (USHORT)(params.size - IPV4_ICMP_HEADER_SIZE) : 0;
    reply_size = (DWORD)(sizeof(ICMP_ECHO_REPLY) + payload_size + 8 +
                         sizeof(IO_STATUS_BLOCK));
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
    if (params.source == INADDR_ANY) {
        replies = IcmpSendEcho2(helper->icmp, probe->event, NULL, NULL,
                                params.destination, payload, payload_size,
                                &probe->options.api, probe + 1, reply_size, timeout);
    } else {
        replies = IcmpSendEcho2Ex(helper->icmp, probe->event, NULL, NULL,
                                  params.source, params.destination, payload,
                                  payload_size, &probe->options.api, probe + 1,
                                  reply_size, timeout);
    }
    error = GetLastError();
    if (!replies && error == ERROR_IO_PENDING) {
        /*  A manual-reset event retains completion even if it fires here.  */
        SetThreadpoolWait(probe->wait, probe->event, NULL);
        return;
    }
    if (replies) {
        report_reply(probe);
    } else {
        report_error(probe, error);
    }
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

    helper.icmp = IcmpCreateFile();
    if (helper.icmp == INVALID_HANDLE_VALUE) {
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
    IcmpCloseHandle(helper.icmp);
    WSACleanup();
    return result;
}
