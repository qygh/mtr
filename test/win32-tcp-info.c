/* Verify the Windows TCP failure path using SDK-format ICMP metadata.
   Only this test executable substitutes the socket option read. */
#define _WIN32_WINNT 0x0a00
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

static ICMP_ERROR_INFO sample;
static int sample_length;

static int read_test_option(SOCKET fd, int level, int option, char *data, int *size)
{
    (void)fd;
    assert(level == IPPROTO_TCP && option == TCP_ICMP_ERROR_INFO);
    assert(*size == (int)sizeof(sample));
    *size = sample_length;
    memcpy(data, &sample, sample_length);
    return 0;
}

#define main packet_helper_main
#define getsockopt read_test_option
#define MTR_WIN32_VERSION "test"
#include "../packet/packet_win32.c"
#undef getsockopt
#undef main

static void expect_reply(struct probe *probe, HANDLE input, const char *expected)
{
    char line[160];
    DWORD length;

    QueryPerformanceCounter(&probe->started);
    finish_tcp(probe, WSAEHOSTUNREACH);
    assert(PeekNamedPipe(input, NULL, 0, NULL, &length, NULL) && length);
    assert(ReadFile(input, line, sizeof(line) - 1, &length, NULL));
    line[length] = '\0';
    assert(!strncmp(line, expected, strlen(expected)));
}

int main(void)
{
    WSADATA data;
    struct helper helper = {0};
    struct probe probe = { .helper = &helper, .protocol = IPPROTO_TCP, .token = 7 };
    HANDLE input;

    assert(!WSAStartup(MAKEWORD(2, 2), &data));
    assert(CreatePipe(&input, &helper.output, NULL, 0));
    helper.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    assert(helper.stop);
    InitializeSRWLock(&helper.lock);
    QueryPerformanceFrequency(&helper.frequency);

    sample_length = (int)sizeof(sample);
    probe.destination.si_family = AF_INET;
    assert(read_address("192.0.2.1", AF_INET, &sample.srcaddress));
    sample.protocol = IPPROTO_ICMP;
    sample.type = 11;
    expect_reply(&probe, input, "7 ttl-expired ip-4 192.0.2.1 round-trip-time ");
    sample.code = 1; /* Reassembly timeout is not transit expiry. */
    expect_reply(&probe, input, "7 no-reply\n");

    probe.destination.si_family = AF_INET6;
    memset(&sample, 0, sizeof(sample));
    assert(read_address("2001:db8::1", AF_INET6, &sample.srcaddress));
    sample.protocol = IPPROTO_ICMPV6;
    sample.type = 3;
    expect_reply(&probe, input, "7 ttl-expired ip-6 2001:db8::1 round-trip-time ");
    sample.type = 1;
    expect_reply(&probe, input, "7 no-route-host ip-6 2001:db8::1 round-trip-time ");
    sample.protocol = IPPROTO_ICMP;
    expect_reply(&probe, input, "7 no-reply\n");
    sample_length = 0;
    expect_reply(&probe, input, "7 no-route-host\n");

    CloseHandle(input);
    CloseHandle(helper.output);
    CloseHandle(helper.stop);
    WSACleanup();
    puts("TCP ICMP metadata checks passed");
    return 0;
}
