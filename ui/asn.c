/*
    mtr  --  a network diagnostic tool
    Copyright (C) 1997,1998  Matt Kimball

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

#include "config.h"

#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <sys/types.h>
#ifdef HAVE_ERROR_H
#include <error.h>
#else
#include "portability/error.h"
#endif
#include <errno.h>

#ifdef __APPLE__
#define BIND_8_COMPAT
#include <dns_sd.h>
#include <sys/select.h>
#endif
#include <arpa/nameser.h>
#ifdef HAVE_ARPA_NAMESER_COMPAT_H
#include <arpa/nameser_compat.h>
#endif
#ifdef HAVE_NETDB_H
#include <netdb.h>
#endif
#include <netinet/in.h>
#include <resolv.h>
#include <string.h>
#include <sys/socket.h>

#include "mtr.h"
#include "asn.h"
#include "utils.h"

#define CACHE_SIZE 128
#define ITEMSEP '|'
#define NAMELEN 127
#define UNKN "???"

static char fmtinfo[128];
static char fmtfield[128];

/* items width: ASN, Route, Country, Registry, Allocated */
static const int iiwidth[] = { 12, 19, 4, 8, 11 };       /* item len + space */

/* hsearch is unavailable on some supported C libraries. Keep the text and
   its field pointers together so eviction needs no separate allocations. */
struct ipinfo_record {
    char domain[NAMELEN + 1];
    char text[NAMELEN + 1];
    char *fields[MAX_IPINFO_FIELDS];
};

static struct ipinfo_record cache[CACHE_SIZE];
static unsigned int next_record;

/* DNS TXT records can contain more than one length-prefixed string. */
static bool copy_txt(char *text, const unsigned char *data, size_t length)
{
    size_t used = 0;

    while (length) {
        size_t count = *data++;
        length--;
        if (count > length || count > NAMELEN - used) {
            return false;
        }
        /* Do not send control characters from a TXT record to the terminal. */
        for (size_t i = 0; i < count; i++) {
            if (data[i] < 32 || data[i] == 127) {
                return false;
            }
        }
        memcpy(text + used, data, count);
        used += count;
        data += count;
        length -= count;
    }
    text[used] = '\0';
    return used != 0;
}

#ifdef __APPLE__
typedef struct query_context {
    char *text;
    bool more;
} query_context_t;

static void query_callback(
    DNSServiceRef sdRef,
    DNSServiceFlags flags,
    uint32_t interfaceIndex,
    DNSServiceErrorType errorCode,
    const char *fullname,
    uint16_t rrtype,
    uint16_t rrclass,
    uint16_t rdlen,
    const void *rdata,
    uint32_t ttl,
    void *context
) {
    struct query_context *q_context = (struct query_context *)context;

    if (errorCode == kDNSServiceErr_NoError && rdlen > 1 &&
        !copy_txt(q_context->text, rdata, rdlen)) {
        q_context->text[0] = '\0';
    }
    q_context->more = (flags & kDNSServiceFlagsMoreComing) && (errorCode == kDNSServiceErr_NoError);
}
#endif

static bool ipinfo_lookup(const char *domain, char *text)
{
#ifdef __APPLE__
    DNSServiceRef serviceRef;
    struct query_context context = { .text = text };
    DNSServiceErrorType error;

    error = DNSServiceQueryRecord(&serviceRef, 0, 0, domain,
                                  kDNSServiceType_TXT, kDNSServiceClass_IN,
                                  query_callback, &context);

    if (error != kDNSServiceErr_NoError) {
        fprintf(stderr, "mtr: DNSServiceQueryRecord failed: %d\n", error);
        return false;
    }

    int dns_sd_fd = DNSServiceRefSockFD(serviceRef);
    if (dns_sd_fd < 0) {
        fprintf(stderr, "mtr: DNSServiceRefSockFD failed\n");
        DNSServiceRefDeallocate(serviceRef);
        return false;
    }

    do {
        fd_set rdfds;
        struct timeval tv;
        int result;

        FD_ZERO(&rdfds);
        FD_SET(dns_sd_fd, &rdfds);

        tv.tv_sec = 1;
        tv.tv_usec = 0;

        result = select(dns_sd_fd + 1, &rdfds, NULL, NULL, &tv);

        if (result > 0) {
            if (FD_ISSET(dns_sd_fd, &rdfds)) {
                DNSServiceProcessResult(serviceRef);
            }
        } else {
            break;
        }
    } while (context.more);

    DNSServiceRefDeallocate(serviceRef);

    return text[0] != '\0';
#else
    unsigned char answer[NS_PACKETSZ];
    ns_msg message;
    int len;

    if (res_init() < 0) {
        return false;
    }
    len = res_query(domain, ns_c_in, ns_t_txt, answer, sizeof(answer));
    if (len < 0 || (size_t)len > sizeof(answer) ||
        ns_initparse(answer, len, &message) < 0) {
        return false;
    }
    for (int i = 0; i < ns_msg_count(message, ns_s_an); i++) {
        ns_rr rr;

        if (ns_parserr(&message, ns_s_an, i, &rr) < 0) {
            return false;
        }
        if (ns_rr_type(rr) == ns_t_txt && ns_rr_class(rr) == ns_c_in) {
            return copy_txt(text, ns_rr_rdata(rr), ns_rr_rdlen(rr));
        }
    }
    return false;
#endif
}

/* originX.asn.cymru.com: ASN | Route | Country | Registry | Allocated */
static struct ipinfo_record *lookup_record(struct mtr_ctl *ctl, const char *domain)
{
    struct ipinfo_record *record;
    char *field;

    for (int i = 0; i < CACHE_SIZE; i++) {
        if (!strcmp(cache[i].domain, domain)) {
            return &cache[i];
        }
    }

    record = &cache[next_record];
    next_record = (next_record + 1) % CACHE_SIZE;
    memset(record, 0, sizeof(*record));
    xstrncpy(record->domain, domain, sizeof(record->domain));
    if (!ipinfo_lookup(domain, record->text)) {
        xstrncpy(record->text, UNKN, sizeof(record->text));
    }

    field = record->text;
    for (int i = 0; i < MAX_IPINFO_FIELDS; i++) {
        char *next = strchr(field, ITEMSEP);

        if (next) {
            *next++ = '\0';
        }
        record->fields[i] = trim(field, ITEMSEP);
        if (i > ctl->ipinfo_max) {
            ctl->ipinfo_max = i;
        }
        if (!next) {
            break;
        }
        field = next;
    }
    return record;
}

#ifdef ENABLE_IPV6
/* from dns.c:addr2ip6arpa() */
static void reverse_host6(
    struct in6_addr *addr,
    char *buff,
    int buff_length)
{
    int i;
    char *b = buff;
    // We need to process the top 64 bits, or 8 bytes.
    for (i = 8-1; i >= 0; i--, b += 4, buff_length -= 4)
        snprintf(b, buff_length,
                 "%x.%x.", addr->s6_addr[i] & 0xf, addr->s6_addr[i] >> 4);
    *--b = 0;
}
#endif

#ifdef ENABLE_IPV6
static bool is_well_known_nat64(struct in6_addr *addr){
    // 64:ff9b::
    return addr->s6_addr[0] == 0x00 &&  addr->s6_addr[1] == 0x64 && addr->s6_addr[2] == 0xff && addr->s6_addr[3] == 0x9b;
}
#endif

void set_ipinfo_field(
    struct mtr_ctl *ctl,
    int ipinfo_no)
{
    ctl->ipinfo_no = ipinfo_no;
    ctl->ipinfo_fields[0] = ipinfo_no;
    ctl->ipinfo_field_count = 1;
}

void parse_ipinfo_fields(
    struct mtr_ctl *ctl,
    const char *fields)
{
    char *fields_copy;
    char *field;
    char *next;

    fields_copy = xstrdup(fields);
    ctl->ipinfo_field_count = 0;

    for (field = fields_copy; field != NULL; field = next) {
        char *end;
        int ipinfo_no;

        next = strchr(field, ',');
        if (next != NULL) {
            *next = '\0';
            next++;
        }

        if (*field == '\0') {
            error(EXIT_FAILURE, 0, "empty ipinfo field in '%s'", fields);
        }

        errno = 0;
        ipinfo_no = strtol(field, &end, 0);
        if (errno != 0 || field == end || *end != '\0') {
            error(EXIT_FAILURE, errno, "invalid ipinfo field '%s' in '%s'",
                  field, fields);
        }
        if (ipinfo_no < 0 || 4 < ipinfo_no) {
            error(EXIT_FAILURE, 0, "ipinfo value %d out of range (0 - 4)",
                  ipinfo_no);
        }
        if (ctl->ipinfo_field_count == MAX_IPINFO_FIELDS) {
            error(EXIT_FAILURE, 0, "too many ipinfo fields in '%s'", fields);
        }

        ctl->ipinfo_fields[ctl->ipinfo_field_count++] = ipinfo_no;
    }

    if (ctl->ipinfo_field_count == 0) {
        error(EXIT_FAILURE, 0, "empty ipinfo field in '%s'", fields);
    }

    ctl->ipinfo_no = ctl->ipinfo_fields[0];
    free(fields_copy);
}

static char *get_ipinfo(
    struct mtr_ctl *ctl,
    ip_t * addr,
    int ipinfo_no)
{
    char key[NAMELEN];
    char lookup_key[NAMELEN];
    struct ipinfo_record *record;

    if (!addr || ipinfo_no < 0 || ipinfo_no >= MAX_IPINFO_FIELDS)
        return NULL;

    if (ctl->af == AF_INET6) {
#ifdef ENABLE_IPV6
        if (is_well_known_nat64(addr)) {
            // Treats the final 4 bytes as IPv4 address
            unsigned char buff[4];
            memcpy(buff, addr->s6_addr + 12, 4);
            if (snprintf
                (key, NAMELEN, "%d.%d.%d.%d", buff[3], buff[2], buff[1],
                 buff[0]) >= NAMELEN)
                return NULL;
            if (snprintf(lookup_key, NAMELEN, "%s.%s", key, ctl->ipinfo_provider4)
                >= NAMELEN)
                return NULL;
        } else {
            reverse_host6(addr, key, NAMELEN);
            if (snprintf(lookup_key, NAMELEN, "%s.%s", key, ctl->ipinfo_provider6)
                >= NAMELEN)
                return NULL;
        }
#else
        return NULL;
#endif
    } else {
        unsigned char buff[4];
        memcpy(buff, addr, 4);
        if (snprintf
            (key, NAMELEN, "%d.%d.%d.%d", buff[3], buff[2], buff[1],
             buff[0]) >= NAMELEN)
            return NULL;
        if (snprintf(lookup_key, NAMELEN, "%s.%s", key, ctl->ipinfo_provider4)
            >= NAMELEN)
            return NULL;
    }

    record = lookup_record(ctl, lookup_key);
    return record->fields[ipinfo_no] && *record->fields[ipinfo_no] ?
           record->fields[ipinfo_no] : NULL;
}

ATTRIBUTE_CONST size_t get_iiwidth_len(
    void)
{
    return (sizeof(iiwidth) / sizeof((iiwidth)[0]));
}

ATTRIBUTE_CONST int get_iiwidth(
    int ipinfo_no)
{
    static const int len = (sizeof(iiwidth) / sizeof((iiwidth)[0]));

    if (ipinfo_no < len)
        return iiwidth[ipinfo_no];
    return iiwidth[ipinfo_no % len];
}

int get_iiwidth_selected(
    struct mtr_ctl *ctl)
{
    int width = 0;
    int i;

    for (i = 0; i < ctl->ipinfo_field_count; i++) {
        if (i)
            width++;
        width += get_iiwidth(ctl->ipinfo_fields[i]);
        if (ctl->ipinfo_fields[i] == 0)
            width += 2;        /* align header: AS */
    }

    return width;
}

int ipinfo_field_selected(
    struct mtr_ctl *ctl,
    int ipinfo_no)
{
    int i;

    for (i = 0; i < ctl->ipinfo_field_count; i++) {
        if (ctl->ipinfo_fields[i] == ipinfo_no)
            return 1;
    }

    return 0;
}

char *fmt_ipinfo_field(
    struct mtr_ctl *ctl,
    ip_t * addr,
    int ipinfo_no)
{
    char *ipinfo = get_ipinfo(ctl, addr, ipinfo_no);
    char fmt[8];

    snprintf(fmt, sizeof(fmt), "%s%%-%ds", ipinfo_no ? "" : "AS",
             get_iiwidth(ipinfo_no));
    snprintf(fmtfield, sizeof(fmtfield), fmt, ipinfo ? ipinfo : UNKN);

    return fmtfield;
}

char *fmt_ipinfo(
    struct mtr_ctl *ctl,
    ip_t * addr)
{
    size_t offset = 0;
    int i;

    fmtinfo[0] = '\0';
    for (i = 0; i < ctl->ipinfo_field_count; i++) {
        int ipinfo_no = ctl->ipinfo_fields[i];
        char *ipinfo = fmt_ipinfo_field(ctl, addr, ipinfo_no);
        int written;

        if (i && offset < sizeof(fmtinfo) - 1) {
            fmtinfo[offset++] = ' ';
            fmtinfo[offset] = '\0';
        }

        written = snprintf(fmtinfo + offset, sizeof(fmtinfo) - offset, "%s",
                           ipinfo);
        if (written < 0 || (size_t) written >= sizeof(fmtinfo) - offset) {
            fmtinfo[sizeof(fmtinfo) - 1] = '\0';
            break;
        }
        offset += written;
    }

    return fmtinfo;
}

int is_printii(
    struct mtr_ctl *ctl)
{
    return (ctl->ipinfo_field_count > 0);
}

void asn_open(
    struct mtr_ctl *ctl)
{
    (void)ctl;
    memset(cache, 0, sizeof(cache));
    next_record = 0;
}

void asn_close(
    struct mtr_ctl *ctl)
{
    (void)ctl;
    memset(cache, 0, sizeof(cache));
}
