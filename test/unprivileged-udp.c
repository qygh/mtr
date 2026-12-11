/*  Exercise the Linux datagram backend without access to ICMP sockets.  */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/ip_icmp.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>

#include <linux/errqueue.h>

int socket(int family, int type, int protocol)
{
    int (*system_socket)(int, int, int) = dlsym(RTLD_NEXT, "socket");

    if ((family == AF_INET || family == AF_INET6) &&
        (type == SOCK_RAW || protocol == IPPROTO_ICMP ||
         protocol == IPPROTO_ICMPV6)) {
        errno = EACCES;
        return -1;
    }
    return system_socket(family, type, protocol);
}

/*
    A closed loopback port produces a real error-queue message.  Turn it
    into a hop or a local error so those tests do not need a network router.
*/
ssize_t recvmsg(int fd, struct msghdr *msg, int flags)
{
    ssize_t (*system_recvmsg)(int, struct msghdr *, int) =
        dlsym(RTLD_NEXT, "recvmsg");
    ssize_t length;
    int ttl;
    socklen_t ttl_len = sizeof(ttl);

    if ((flags & MSG_ERRQUEUE) && getenv("MTR_TEST_REJECT_ERRQUEUE")) {
        errno = EINVAL;
        return -1;
    }

    length = system_recvmsg(fd, msg, flags);
    if (length < 0 || !(flags & MSG_ERRQUEUE) ||
        getsockopt(fd, IPPROTO_IP, IP_TTL, &ttl, &ttl_len) < 0) {
        return length;
    }

    for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(msg); cmsg;
         cmsg = CMSG_NXTHDR(msg, cmsg)) {
        struct sock_extended_err *extended_error;
        struct sockaddr_in *offender;

        if (cmsg->cmsg_level != IPPROTO_IP || cmsg->cmsg_type != IP_RECVERR ||
            cmsg->cmsg_len < CMSG_LEN(sizeof(*extended_error) +
                                     sizeof(*offender))) {
            continue;
        }

        extended_error = (struct sock_extended_err *)CMSG_DATA(cmsg);
        offender = (struct sockaddr_in *)SO_EE_OFFENDER(extended_error);
        if (extended_error->ee_origin != SO_EE_ORIGIN_ICMP ||
            extended_error->ee_type != ICMP_DEST_UNREACH ||
            extended_error->ee_code != ICMP_PORT_UNREACH ||
            offender->sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
            continue;
        }

        if (ttl == 1) {
            extended_error->ee_type = ICMP_TIME_EXCEEDED;
            extended_error->ee_code = ICMP_EXC_TTL;
            extended_error->ee_errno = EHOSTUNREACH;
            offender->sin_addr.s_addr = htonl(0xc0000201); /* 192.0.2.1 */
        } else if (ttl == 2) {
            extended_error->ee_origin = SO_EE_ORIGIN_LOCAL;
        }
    }
    return length;
}
