/*
    mtr  --  a network diagnostic tool
    Copyright (C) 2016  Matt Kimball

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 2 as
    published by the Free Software Foundation.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "probe.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#ifdef HAVE_ERROR_H
#include <error.h>
#else
#include "portability/error.h"
#endif
#ifdef HAVE_LINUX_ERRQUEUE_H
#include <linux/errqueue.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "platform.h"
#include "protocols.h"
#include "sockaddr.h"
#include "construct_unix.h"
#include "deconstruct_unix.h"
#include "timeval.h"

#ifdef HAVE_LINUX_ERRQUEUE_H
static bool receive_error_queue(
    struct net_state_t *net_state, int fd, int family, int protocol,
    struct probe_t *stream);
#endif

/*  Send an already constructed probe through its selected socket.  */
static
int send_packet(
    struct net_state_t *net_state,
    const struct probe_param_t *param,
    const char *packet,
    int packet_size,
    struct probe_t *probe)
{
    const struct net_state_platform_t *platform = &net_state->platform;
    struct sockaddr_storage dst = probe->remote_addr;
    bool ipv4 = dst.ss_family == AF_INET;
    bool raw = ipv4 ? platform->ip4_socket_raw : platform->ip6_socket_raw;
    int fd;
    int sent;

    if (param->protocol == IPPROTO_ICMP) {
        fd = ipv4 ?
            (raw ? platform->icmp4_send_socket : platform->ip4_txrx_icmp_socket) :
            (raw ? platform->icmp6_send_socket : platform->ip6_txrx_icmp_socket);
    } else {
        fd = ipv4 ?
            (raw ? platform->udp4_send_socket : platform->ip4_txrx_udp_socket) :
            (raw ? platform->udp6_send_socket : platform->ip6_txrx_udp_socket);
        if (raw) {
            /*  The UDP destination port is in the packet header.  */
            *sockaddr_port_offset(&dst) = 0;
        }
    }

    sent = sendto(fd, packet, packet_size, 0,
                  (struct sockaddr *)&dst, sockaddr_size(&dst));
#ifdef HAVE_LINUX_ERRQUEUE_H
    if (sent < 0 && !raw) {
        int saved_errno = errno;

        /*
           A shared datagram socket can return an earlier probe's queued
           error on sendto().  Retry once if there was an error to drain.
        */
        if (receive_error_queue(net_state, fd, dst.ss_family, param->protocol, NULL)) {
            sent = sendto(fd, packet, packet_size, 0,
                          (struct sockaddr *)&dst, sockaddr_size(&dst));
        } else {
            errno = saved_errno;
        }
    }
#endif

    /* The kernel puts the ping socket's assigned port in the ICMP ID. */
    if (sent >= 0 && !raw && param->protocol == IPPROTO_ICMP) {
        struct sockaddr_storage local;
        socklen_t length = sizeof(local);

        if (getsockname(fd, (struct sockaddr *)&local, &length) < 0) {
            return -1;
        }
        probe->icmp_id = *sockaddr_port_offset(&local);
    }
    return sent;
}

/*
    Nearly all fields in the IP header should be encoded in network byte
    order prior to passing to send().  However, the required byte order of
    the length field of the IP header is inconsistent between operating
    systems and operating system versions.  FreeBSD 11 requires the length
    field in network byte order, but some older versions of FreeBSD
    require host byte order.  OS X requires the length field in host
    byte order.  Linux will accept either byte order.

    Test for a byte order which works by sending a ping to localhost.
*/
static
void check_length_order(
    struct net_state_t *net_state)
{
    char packet[PACKET_BUFFER_SIZE];
    struct probe_param_t param;
    struct probe_t p0 = {.sequence = MIN_PORT };
    ssize_t bytes_sent;
    int packet_size;

#ifdef __linux__
    /*  Linux will accept either byte order and check below fails to work
     *  in some cases due to sendto() returning EPERM. */
    return;
#endif

    memset(&param, 0, sizeof(struct probe_param_t));
    param.ip_version = 4;
    param.protocol = IPPROTO_ICMP;
    param.ttl = 255;
    param.remote_address = "127.0.0.1";
    param.is_probing_byte_order = true;


    if (resolve_probe_addresses(&param, &p0.remote_addr,
                &p0.local_addr)) {
        fprintf(stderr, "Error decoding localhost address (%s/%s)\n",
                probe_err, strerror (errno));
        exit(EXIT_FAILURE);
    }

    /*  First attempt to ping the localhost with network byte order  */
    net_state->platform.ip_length_host_order = false;

    packet_size = construct_packet(net_state, NULL, &p0,
                                   packet, PACKET_BUFFER_SIZE,
                                   &param);
    if (packet_size < 0) {
      error(EXIT_FAILURE, errno, "Unable to send to localhost");
    }

    bytes_sent = send_packet(net_state, &param, packet, packet_size, &p0);
    if (bytes_sent > 0) {
        return;
    }

    /*  Since network byte order failed, try host byte order  */
    net_state->platform.ip_length_host_order = true;

    packet_size = construct_packet(net_state, NULL, &p0,
                                   packet, PACKET_BUFFER_SIZE,
                                   &param);
    if (packet_size < 0) {
        error(EXIT_FAILURE, errno, "Unable to send to localhost");
    }

    bytes_sent = send_packet(net_state, &param, packet, packet_size, &p0);
    if (bytes_sent < 0) {
        error(EXIT_FAILURE, errno, "Unable to send with swapped length");
    }
}

/*
    Check to see if SCTP is support.  We can't just rely on checking
    if IPPROTO_SCTP is defined, because while that is necessary,
    MacOS as of "Sierra" defines IPPROTO_SCTP, but creating an SCTP
    socket results in an error.
*/
static
void check_sctp_support(
    struct net_state_t *net_state)
{
#ifdef IPPROTO_SCTP
    int sctp_socket;

    sctp_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_SCTP);
    if (sctp_socket != -1) {
        close(sctp_socket);

        net_state->platform.sctp_support = true;
    }
#endif
}

/*  Set a socket to non-blocking mode  */
void set_socket_nonblocking(
    int socket)
{
    int flags;

    flags = fcntl(socket, F_GETFL, 0);
    if (flags == -1) {
        error(EXIT_FAILURE, errno, "Unexpected socket F_GETFL error");
    }

    if (fcntl(socket, F_SETFL, flags | O_NONBLOCK)) {
        error(EXIT_FAILURE, errno, "Unexpected socket F_SETFL O_NONBLOCK error");
    }
}

/*  Open the raw sockets for sending/receiving IPv4 packets  */
static
int open_ip4_sockets_raw(
    struct net_state_t *net_state)
{
    int send_socket_icmp;
    int send_socket_udp;
    int recv_socket;

    send_socket_icmp = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (send_socket_icmp == -1) {
        return -1;
    }

    send_socket_udp = socket(AF_INET, SOCK_RAW, IPPROTO_UDP);
    if (send_socket_udp == -1) {
        close(send_socket_icmp);

        return -1;
    }

    /*
       Open a second socket with IPPROTO_ICMP because we are only
       interested in receiving ICMP packets, not all packets.
     */
    recv_socket = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (recv_socket == -1) {
        close(send_socket_icmp);
        close(send_socket_udp);
        return -1;
    }

    net_state->platform.ip4_present = true;
    net_state->platform.ip4_socket_raw = true;
    net_state->platform.icmp4_send_socket = send_socket_icmp;
    net_state->platform.udp4_send_socket = send_socket_udp;
    net_state->platform.ip4_recv_socket = recv_socket;

    return 0;
}

#ifdef HAVE_LINUX_ERRQUEUE_H
/*  Without a raw ICMP listener, the sending socket must report hop errors.  */
int open_error_queue_socket(int family, int protocol)
{
    int type = protocol == IPPROTO_TCP ? SOCK_STREAM : SOCK_DGRAM;
    int fd = socket(family, type, protocol);
    int level = family == AF_INET ? IPPROTO_IP : IPPROTO_IPV6;
    int option = family == AF_INET ? IP_RECVERR : IPV6_RECVERR;
    int enable = 1;
    int saved_errno;

    if (fd < 0) {
        return -1;
    }

    if (setsockopt(fd, level, option, &enable, sizeof(enable)) == 0) {
        char byte;
        struct iovec iov = { .iov_base = &byte, .iov_len = sizeof(byte) };
        struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
        ssize_t length;

        /*
           A kernel can accept the socket option but reject MSG_ERRQUEUE.
           An empty, readable queue should return EAGAIN.
        */
        do {
            length = recvmsg(fd, &msg, MSG_ERRQUEUE | MSG_DONTWAIT);
        } while (length < 0 && errno == EINTR);
        if (length >= 0 || errno == EAGAIN || errno == EWOULDBLOCK) {
            return fd;
        }
    }

    saved_errno = errno;
    close(fd);
    errno = saved_errno;
    return -1;
}

static bool tcp_queue_available(int family)
{
    int fd = open_error_queue_socket(family, IPPROTO_TCP);

    if (fd < 0) {
        return false;
    }
    close(fd);
    return true;
}
#endif

/*  Open the raw sockets for sending/receiving IPv6 packets  */
static
int open_ip6_sockets_raw(
    struct net_state_t *net_state)
{
    int send_socket_icmp;
    int send_socket_udp;
    int recv_socket;

    send_socket_icmp = socket(AF_INET6, SOCK_RAW, IPPROTO_ICMPV6);
    if (send_socket_icmp == -1) {
        return -1;
    }

    send_socket_udp = socket(AF_INET6, SOCK_RAW, IPPROTO_UDP);
    if (send_socket_udp == -1) {
        close(send_socket_icmp);

        return -1;
    }

    recv_socket = socket(AF_INET6, SOCK_RAW, IPPROTO_ICMPV6);
    if (recv_socket == -1) {
        close(send_socket_icmp);
        close(send_socket_udp);

        return -1;
    }

    net_state->platform.ip6_present = true;
    net_state->platform.ip6_socket_raw = true;
    net_state->platform.icmp6_send_socket = send_socket_icmp;
    net_state->platform.udp6_send_socket = send_socket_udp;
    net_state->platform.ip6_recv_socket = recv_socket;

    return 0;
}

/*
    The first half of the net state initialization.  Since this
    happens with elevated privileges, this is kept as minimal
    as possible to minimize security risk.
*/
void init_net_state_privileged(
    struct net_state_t *net_state)
{
    int ip4_err = 0;
    int ip6_err = 0;

    memset(net_state, 0, sizeof(struct net_state_t));

    net_state->platform.next_sequence = MIN_PORT;
    net_state->platform.ip4_txrx_icmp_socket = -1;
    net_state->platform.ip4_txrx_udp_socket = -1;
    net_state->platform.ip6_txrx_icmp_socket = -1;
    net_state->platform.ip6_txrx_udp_socket = -1;

    if (open_ip4_sockets_raw(net_state)) {
#ifdef HAVE_LINUX_ERRQUEUE_H
        net_state->platform.ip4_txrx_icmp_socket =
            open_error_queue_socket(AF_INET, IPPROTO_ICMP);
        net_state->platform.ip4_txrx_udp_socket =
            open_error_queue_socket(AF_INET, IPPROTO_UDP);
        net_state->platform.ip4_tcp_queue = tcp_queue_available(AF_INET);
        net_state->platform.ip4_present =
            net_state->platform.ip4_tcp_queue ||
            net_state->platform.ip4_txrx_icmp_socket >= 0 ||
            net_state->platform.ip4_txrx_udp_socket >= 0;
#endif
        ip4_err = errno;
    }
    if (open_ip6_sockets_raw(net_state)) {
#ifdef HAVE_LINUX_ERRQUEUE_H
        net_state->platform.ip6_txrx_icmp_socket =
            open_error_queue_socket(AF_INET6, IPPROTO_ICMPV6);
        net_state->platform.ip6_txrx_udp_socket =
            open_error_queue_socket(AF_INET6, IPPROTO_UDP);
        net_state->platform.ip6_tcp_queue = tcp_queue_available(AF_INET6);
        net_state->platform.ip6_present =
            net_state->platform.ip6_tcp_queue ||
            net_state->platform.ip6_txrx_icmp_socket >= 0 ||
            net_state->platform.ip6_txrx_udp_socket >= 0;
#endif
        ip6_err = errno;
    }

    /*
       If we couldn't open either IPv4 or IPv6 sockets, we can't do
       much, so print errors and exit.
     */
    if (!net_state->platform.ip4_present
        && !net_state->platform.ip6_present) {
        error(0, ip4_err, "Failure to open IPv4 sockets");
        error(0, ip6_err, "Failure to open IPv6 sockets");
        exit(EXIT_FAILURE);
    }
}

struct reply_socket_t {
    int fd;
    int family;
    int datagram_protocol;
};

enum { REPLY_SOCKET_COUNT = 6 };

struct reply_sockets_t {
    struct reply_socket_t sockets[REPLY_SOCKET_COUNT];
};

static
struct reply_sockets_t get_reply_sockets(const struct net_state_t *net_state)
{
    const struct net_state_platform_t *platform = &net_state->platform;

    return (struct reply_sockets_t) {{
        {platform->ip4_socket_raw ? platform->ip4_recv_socket : -1, AF_INET, 0},
        {platform->ip6_socket_raw ? platform->ip6_recv_socket : -1, AF_INET6, 0},
        {platform->ip4_txrx_icmp_socket, AF_INET, IPPROTO_ICMP},
        {platform->ip4_txrx_udp_socket, AF_INET, IPPROTO_UDP},
        {platform->ip6_txrx_icmp_socket, AF_INET6, IPPROTO_ICMP},
        {platform->ip6_txrx_udp_socket, AF_INET6, IPPROTO_UDP}
    }};
}

/*
    The second half of net state initialization, which is run
    at normal privilege levels.
*/
void init_net_state(
    struct net_state_t *net_state)
{
    struct reply_sockets_t replies = get_reply_sockets(net_state);

    for (int i = 0; i < REPLY_SOCKET_COUNT; i++) {
        if (replies.sockets[i].fd >= 0) {
            set_socket_nonblocking(replies.sockets[i].fd);
        }
    }

    if (net_state->platform.ip4_socket_raw) {
        check_length_order(net_state);
    }

    check_sctp_support(net_state);
}

/*
    Returns true if we were able to open sockets for a particular
    IP protocol version.
*/
bool is_ip_version_supported(
    struct net_state_t *net_state,
    int ip_version)
{
    if (ip_version == 4) {
        return net_state->platform.ip4_present;
    } else if (ip_version == 6) {
        return net_state->platform.ip6_present;
    } else {
        return false;
    }
}

/*  An IP version of zero queries support on any family.  */
bool is_protocol_supported(
    struct net_state_t *net_state,
    int protocol,
    int ip_version)
{
    if (protocol == IPPROTO_ICMP || protocol == IPPROTO_UDP) {
        int ip4_socket = protocol == IPPROTO_ICMP ?
            net_state->platform.ip4_txrx_icmp_socket :
            net_state->platform.ip4_txrx_udp_socket;
        int ip6_socket = protocol == IPPROTO_ICMP ?
            net_state->platform.ip6_txrx_icmp_socket :
            net_state->platform.ip6_txrx_udp_socket;

        return ((ip_version == 0 || ip_version == 4) &&
                (net_state->platform.ip4_socket_raw || ip4_socket >= 0)) ||
               ((ip_version == 0 || ip_version == 6) &&
                (net_state->platform.ip6_socket_raw || ip6_socket >= 0));
    }

    if (protocol == IPPROTO_TCP) {
        return ((ip_version == 0 || ip_version == 4) &&
                (net_state->platform.ip4_socket_raw || net_state->platform.ip4_tcp_queue)) ||
               ((ip_version == 0 || ip_version == 6) &&
                (net_state->platform.ip6_socket_raw || net_state->platform.ip6_tcp_queue));
    }
#ifdef IPPROTO_SCTP
    if (protocol == IPPROTO_SCTP) {
        return net_state->platform.sctp_support;
    }
#endif

    return false;
}

/*  Report an error during send_probe based on the errno value  */
static
void report_packet_error(
    int command_token)
{
    if (errno == EINVAL) {
        printf("%d invalid-argument\n", command_token);
    } else if (errno == ENETDOWN) {
        printf("%d network-down\n", command_token);
    } else if (errno == EHOSTDOWN) {
        printf("%d host-down\n", command_token);
    } else if (errno == ENETUNREACH) {
        printf("%d no-route-network\n", command_token);
    } else if (errno == EHOSTUNREACH) {
        printf("%d no-route-host\n", command_token);
    } else if (errno == EPERM || errno == EACCES) {
        printf("%d permission-denied\n", command_token);
    } else if (errno == EADDRINUSE) {
        printf("%d address-in-use\n", command_token);
    } else if (errno == EADDRNOTAVAIL) {
        printf("%d address-not-available\n", command_token);
    } else if (errno == EMFILE || errno == ENFILE) {
        printf("%d probes-exhausted\n", command_token);
    } else if (errno == ETIMEDOUT) {
        printf("%d wait-tcp-respone-timeout\n", command_token);
    } else {
        printf("%d unexpected-error errno %d\n", command_token, errno);
    }
}

/*  Craft a custom ICMP packet for a network probe.  */
void send_probe(
    struct net_state_t *net_state,
    const struct probe_param_t *param)
{
    char packet[PACKET_BUFFER_SIZE];
    struct probe_t *probe;
    int trytimes;
    int packet_size = 0;

    /*
       For TCP and SCTP the source port is taken from the probe counter,
       so local-port sets where that counter starts.  This keeps the
       source ports of concurrent mtr processes apart.
     */
    if (param->local_port && !net_state->platform.next_sequence_seeded &&
        (param->protocol == IPPROTO_TCP ||
         param->protocol == IPPROTO_SCTP)) {
        net_state->platform.next_sequence = param->local_port;
        net_state->platform.next_sequence_seeded = true;
    }

    probe = alloc_probe(net_state, param->command_token);
    if (probe == NULL) {
        printf("%d probes-exhausted\n", param->command_token);
        return;
    }

    if (resolve_probe_addresses(param, &probe->remote_addr,
                &probe->local_addr)) {
        printf("%d invalid-argument\n", param->command_token);
        free_probe(net_state, probe);
        return;
    }

    if (gettimeofday(&probe->platform.departure_time, NULL)) {
        error(EXIT_FAILURE, errno, "gettimeofday failure");
    }

    // there might be an off-by-one in the number of tries here.
    // this is intentional.  It is no use exhausting the very last
    // open port. Max 10 retries would've been acceptable too I think.
    for (trytimes=MIN_PORT; trytimes < MAX_PORT; trytimes++) {

        packet_size = construct_packet(net_state, &probe->platform.socket,
                         probe, packet, PACKET_BUFFER_SIZE,
                         param);

        if (packet_size > 0) break; // no retry if we succeed.

        if ((param->protocol != IPPROTO_TCP) &&
            (param->protocol != IPPROTO_SCTP)) break; // no retry if not TCP/SCTP

        if ((errno != EADDRINUSE) && (errno != EADDRNOTAVAIL)) {
            break; // no retry
        }

     	probe->sequence = net_state->platform.next_sequence++;

       	if (net_state->platform.next_sequence > MAX_PORT) {
            net_state->platform.next_sequence = MIN_PORT;
        }
    }

    if (packet_size < 0) {
        /*
           When using a stream protocol, FreeBSD will return ECONNREFUSED
           when connecting to localhost if the port doesn't exist,
           even if the socket is non-blocking, so we should be
           prepared for that.
         */
        if (errno == ECONNREFUSED) {
            receive_probe(net_state, probe, ICMP_ECHOREPLY,
                          &probe->remote_addr, NULL, 0, NULL);
        } else {
            report_packet_error(param->command_token);
            free_probe(net_state, probe);
        }

        return;
    }

    if (packet_size > 0) {
        bool raw = param->ip_version == 4 ?
            net_state->platform.ip4_socket_raw :
            net_state->platform.ip6_socket_raw;

        if (send_packet(net_state, param, packet, packet_size, probe) < 0) {
            report_packet_error(param->command_token);
            free_probe(net_state, probe);
            return;
        }

        if (!raw) {
            probe->platform.queue_protocol = param->protocol;
            probe->platform.udp_fixed_dest_port = param->dest_port != 0;
        }
    } else if (param->protocol == IPPROTO_TCP && (param->ip_version == 4 ?
               net_state->platform.ip4_tcp_queue : net_state->platform.ip6_tcp_queue)) {
        probe->platform.queue_protocol = IPPROTO_TCP;
    }

    probe->platform.timeout_time = probe->platform.departure_time;
    probe->platform.timeout_time.tv_sec += param->timeout;
}

/*  When allocating a probe, assign it a unique port number  */
void platform_alloc_probe(
    struct net_state_t *net_state,
    struct probe_t *probe)
{
    probe->sequence = net_state->platform.next_sequence++;

    if (net_state->platform.next_sequence > MAX_PORT) {
        net_state->platform.next_sequence = MIN_PORT;
    }
}

/*
    When freeing the probe, close the socket for the probe,
    if one has been opened
*/
void platform_free_probe(
    struct probe_t *probe)
{
    if (probe->platform.socket) {
        close(probe->platform.socket);
        probe->platform.socket = 0;
    }
}

/*
    Compute the round trip time of a just-received probe and pass it
    to the platform agnostic response handling.
*/
void receive_probe(
    struct net_state_t *net_state,
    struct probe_t *probe,
    int icmp_type,
    const struct sockaddr_storage *remote_addr,
    struct timeval *timestamp,
    int mpls_count,
    struct mpls_label_t *mpls)
{
    unsigned int round_trip_us;
    struct timeval *departure_time = &probe->platform.departure_time;
    struct timeval now;

    if (timestamp == NULL) {
        if (gettimeofday(&now, NULL)) {
            error(EXIT_FAILURE, errno, "gettimeofday failure");
        }

        timestamp = &now;
    }

    round_trip_us =
        (timestamp->tv_sec - departure_time->tv_sec) * 1000000 +
        timestamp->tv_usec - departure_time->tv_usec;

    respond_to_probe(net_state, probe, icmp_type,
                     remote_addr, round_trip_us, mpls_count, mpls);
}

#ifdef HAVE_LINUX_ERRQUEUE_H
static
bool same_ip_address(
    const struct sockaddr_storage *a, const struct sockaddr_storage *b)
{
    return a->ss_family == b->ss_family &&
        memcmp(sockaddr_addr_offset(a), sockaddr_addr_offset(b),
               sockaddr_addr_size(a)) == 0;
}

/*
    The error queue provides the original destination in msg_name and the
    router or destination that sent the ICMP error in the control message.
*/
static int decode_queued_error(
    struct msghdr *msg,
    int family,
    int protocol,
    struct sockaddr_storage *offender)
{
    const struct sockaddr_storage *destination = msg->msg_name;
    size_t address_size = family == AF_INET ? sizeof(struct sockaddr_in) :
                                             sizeof(struct sockaddr_in6);
    int level = family == AF_INET ? IPPROTO_IP : IPPROTO_IPV6;
    int option = family == AF_INET ? IP_RECVERR : IPV6_RECVERR;
    int origin = family == AF_INET ? SO_EE_ORIGIN_ICMP : SO_EE_ORIGIN_ICMP6;
    int exceeded = family == AF_INET ? ICMP_TIME_EXCEEDED : ICMP6_TIME_EXCEEDED;
    int unreachable = family == AF_INET ? ICMP_DEST_UNREACH : ICMP6_DEST_UNREACH;
    int port_unreachable = family == AF_INET ? ICMP_PORT_UNREACH :
                                              ICMP6_PORT_UNREACH;

    if (msg->msg_flags & MSG_CTRUNC || msg->msg_namelen < address_size ||
        destination->ss_family != family) {
        return -1;
    }

    for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(msg); cmsg != NULL;
         cmsg = CMSG_NXTHDR(msg, cmsg)) {
        const struct sock_extended_err *extended_error;
        int result;

        if (cmsg->cmsg_level != level || cmsg->cmsg_type != option ||
            cmsg->cmsg_len < CMSG_LEN(sizeof(*extended_error) + address_size)) {
            continue;
        }

        extended_error = (const struct sock_extended_err *) CMSG_DATA(cmsg);
        if (extended_error->ee_origin != origin) {
            continue;
        }

        memcpy(offender, SO_EE_OFFENDER(extended_error), address_size);
        if (offender->ss_family != family) {
            continue;
        }

        if (extended_error->ee_type == exceeded && extended_error->ee_code == 0) {
            result = ICMP_TIME_EXCEEDED;
        } else if (extended_error->ee_type == unreachable) {
            result = ICMP_DEST_UNREACH;
            if (protocol == IPPROTO_UDP &&
                extended_error->ee_code == port_unreachable &&
                same_ip_address(destination, offender)) {
                result = ICMP_ECHOREPLY;
            }
        } else {
            continue;
        }

        return result;
    }
    return -1;
}

/*
   A TCP error belongs to one connect socket. Linux includes the quoted
   TCP header, even when the router returned just its first eight bytes.
   Verify both ports and the original destination before using the sender.
 */
static bool matches_tcp_probe(const struct probe_t *probe,
                              const struct sockaddr_storage *destination,
                              const void *packet, size_t length)
{
    uint16_t ports[2];

    if (length < sizeof(ports) ||
        !same_ip_address(destination, &probe->remote_addr)) {
        return false;
    }
    memcpy(ports, packet, sizeof(ports));
    return ports[0] == *sockaddr_port_offset(&probe->local_addr) &&
           ports[1] == *sockaddr_port_offset(&probe->remote_addr) &&
           ports[1] == *sockaddr_port_offset(destination);
}

static
bool receive_error_queue(
    struct net_state_t *net_state, int fd, int family, int protocol,
    struct probe_t *stream)
{
    bool drained = false;

    while (true) {
        char packet[PACKET_BUFFER_SIZE];
        struct sockaddr_storage destination;
        struct sockaddr_storage offender = {0};
        int result;
        struct timeval timestamp;
        struct iovec iov = { .iov_base = packet, .iov_len = sizeof(packet) };
        union {
            struct cmsghdr align;
            char data[CMSG_SPACE(sizeof(struct sock_extended_err) +
                                 sizeof(struct sockaddr_storage))];
        } control;
        struct msghdr msg = {
            .msg_name = &destination,
            .msg_namelen = sizeof(destination),
            .msg_iov = &iov,
            .msg_iovlen = 1,
            .msg_control = control.data,
            .msg_controllen = sizeof(control.data)
        };
        ssize_t length = recvmsg(fd, &msg, MSG_ERRQUEUE);

        if (length < 0) {
            if (errno == EINTR) {
                continue;
            }
            return drained;
        }

        drained = true;
        if (gettimeofday(&timestamp, NULL)) {
            error(EXIT_FAILURE, errno, "gettimeofday failure");
        }
        result = decode_queued_error(&msg, family, protocol, &offender);
        if (stream) {
            if (result >= 0 && matches_tcp_probe(stream, &destination, packet, length)) {
                receive_probe(net_state, stream, result, &offender, &timestamp, 0, NULL);
            } else {
                /* Reading a queued error can clear SO_ERROR. Never count
                   an unidentifiable failure as a successful connection. */
                printf("%d no-reply\n", stream->token);
                free_probe(net_state, stream);
            }
            return true;
        }
        if (result >= 0) {
            handle_error_queue_packet(net_state, &destination, &offender, result,
                                      protocol, packet, length, &timestamp);
        }
    }
}
#endif

/*
    Drain normal replies.  UDP payloads are not ICMP replies.  UDP hop
    and destination responses are delivered separately on the error queue.
*/
static
void receive_replies_from_recv_socket(
    struct net_state_t *net_state, int fd, int family, int datagram_protocol)
{
    received_packet_func_t handle_received_packet = family == AF_INET ?
        handle_received_ip4_packet : handle_received_ip6_packet;

    if (fd < 0) {
        return;
    }

    while (true) {
        char packet[PACKET_BUFFER_SIZE];
        struct sockaddr_storage remote_addr;
        socklen_t addrlen = sizeof(remote_addr);
        struct timeval timestamp;
        ssize_t length;

#ifdef HAVE_LINUX_ERRQUEUE_H
        if (datagram_protocol) {
            receive_error_queue(net_state, fd, family, datagram_protocol, NULL);
        }
#endif
        length = recvfrom(fd, packet, sizeof(packet), 0,
                          (struct sockaddr *)&remote_addr, &addrlen);
        if (length < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK || datagram_protocol) {
                return;
            }
            error(EXIT_FAILURE, errno, "Failure receiving replies");
        }

        if (datagram_protocol != IPPROTO_UDP) {
            if (gettimeofday(&timestamp, NULL)) {
                error(EXIT_FAILURE, errno, "gettimeofday failure");
            }
            handle_received_packet(net_state, &remote_addr, packet, length,
                                   &timestamp);
        }
    }
}

/*
    Attempt to send using the probe's socket, in order to check whether
    the connection has completed, for stream oriented protocols such as
    TCP.
*/
static
void receive_replies_from_probe_socket(
    struct net_state_t *net_state,
    struct probe_t *probe)
{
    int probe_socket;
    struct timeval zero_time;
    int err;
    socklen_t err_length = sizeof(err);
    fd_set write_set;

    probe_socket = probe->platform.socket;
    if (!probe_socket) {
        return;
    }

    FD_ZERO(&write_set);
    FD_SET(probe_socket, &write_set);

    zero_time.tv_sec = 0;
    zero_time.tv_usec = 0;

    if (select(probe_socket + 1, NULL, &write_set, NULL, &zero_time) == -1) {
        if (errno == EAGAIN) {
            return;
        } else {
            error(EXIT_FAILURE, errno, "probe socket select error");
        }
    }

    /*
       If the socket is writable, the connection attempt has completed.
     */
    if (!FD_ISSET(probe_socket, &write_set)) {
        return;
    }

#ifdef HAVE_LINUX_ERRQUEUE_H
    /* Read the router address before SO_ERROR consumes the connect error. */
    if (probe->platform.queue_protocol == IPPROTO_TCP &&
        receive_error_queue(net_state, probe_socket, probe->remote_addr.ss_family,
                            IPPROTO_TCP, probe)) {
        return;
    }
#endif

    if (getsockopt(probe_socket, SOL_SOCKET, SO_ERROR, &err, &err_length)) {
        error(EXIT_FAILURE, errno, "probe socket SO_ERROR");
    }

    /*
       If the connection complete successfully, or was refused, we can
       assume our probe arrived at the destination.
     */
    if (!err || err == ECONNREFUSED) {
        receive_probe(net_state, probe, ICMP_ECHOREPLY,
                      &probe->remote_addr, NULL, 0, NULL);
    } else if (probe->platform.queue_protocol == IPPROTO_TCP &&
               (err == EHOSTUNREACH || err == ETIMEDOUT)) {
        /* Older kernels signal TTL expiry without the ICMP sender. */
        printf("%d no-reply\n", probe->token);
        free_probe(net_state, probe);
    } else {
        errno = err;
        report_packet_error(probe->token);
        free_probe(net_state, probe);
    }
}

/*  Check both the IPv4 and IPv6 sockets for incoming packets  */
void receive_replies(
    struct net_state_t *net_state)
{
    struct probe_t *probe;
    struct probe_t *probe_safe_iter;

    struct reply_sockets_t replies = get_reply_sockets(net_state);

    for (int i = 0; i < REPLY_SOCKET_COUNT; i++) {
        const struct reply_socket_t *socket = &replies.sockets[i];

        receive_replies_from_recv_socket(net_state, socket->fd,
                                         socket->family,
                                         socket->datagram_protocol);
    }

    LIST_FOREACH_SAFE(probe, &net_state->outstanding_probes,
                      probe_list_entry, probe_safe_iter) {

        receive_replies_from_probe_socket(net_state, probe);
    }
}

/*  Add sockets that can report incoming replies.  */
int gather_reply_sockets(const struct net_state_t *net_state, fd_set *read_set)
{
    struct reply_sockets_t replies = get_reply_sockets(net_state);
    int nfds = 0;

    for (int i = 0; i < REPLY_SOCKET_COUNT; i++) {
        int fd = replies.sockets[i].fd;

        if (fd >= 0) {
            FD_SET(fd, read_set);
            if (fd >= nfds) {
                nfds = fd + 1;
            }
        }
    }

    return nfds;
}

/*
    Put all of our probe sockets in the read set used for an upcoming
    select so we can wake when any of them become readable.
*/
int gather_probe_sockets(
    const struct net_state_t *net_state,
    fd_set * write_set)
{
    int probe_socket;
    int nfds;
    const struct probe_t *probe;

    nfds = 0;

    LIST_FOREACH(probe, &net_state->outstanding_probes, probe_list_entry) {
        probe_socket = probe->platform.socket;

        if (probe_socket) {
            FD_SET(probe_socket, write_set);
            if (probe_socket >= nfds) {
                nfds = probe_socket + 1;
            }
        }
    }

    return nfds;
}

/*
    Check for any probes for which we have not received a response
    for some time, and report a time-out, assuming that we won't
    receive a future reply.
*/
void check_probe_timeouts(
    struct net_state_t *net_state)
{
    struct timeval now;
    struct probe_t *probe;
    struct probe_t *probe_safe_iter;

    if (gettimeofday(&now, NULL)) {
        error(EXIT_FAILURE, errno, "gettimeofday failure");
    }

    LIST_FOREACH_SAFE(probe, &net_state->outstanding_probes,
                      probe_list_entry, probe_safe_iter) {

        if (compare_timeval(probe->platform.timeout_time, now) < 0) {
            /*  Report timeout to the command stream  */
            printf("%d no-reply\n", probe->token);

            free_probe(net_state, probe);
        }
    }
}

/*
    Find the remaining time until the next probe times out.
    This may be a negative value if the next probe timeout has
    already elapsed.

    Returns false if no probes are currently outstanding, and true
    if a timeout value for the next probe exists.
*/
bool get_next_probe_timeout(
    const struct net_state_t *net_state,
    struct timeval *timeout)
{
    bool have_timeout;
    const struct probe_t *probe;
    struct timeval now;
    struct timeval probe_timeout;

    if (gettimeofday(&now, NULL)) {
        error(EXIT_FAILURE, errno, "gettimeofday failure");
    }

    have_timeout = false;
    LIST_FOREACH(probe, &net_state->outstanding_probes, probe_list_entry) {
        probe_timeout.tv_sec =
            probe->platform.timeout_time.tv_sec - now.tv_sec;
        probe_timeout.tv_usec =
            probe->platform.timeout_time.tv_usec - now.tv_usec;

        normalize_timeval(&probe_timeout);
        if (have_timeout) {
            if (compare_timeval(probe_timeout, *timeout) < 0) {
                /*  If this probe has a sooner timeout, store it instead  */
                *timeout = probe_timeout;
            }
        } else {
            *timeout = probe_timeout;
            have_timeout = true;
        }
    }

    return have_timeout;
}
