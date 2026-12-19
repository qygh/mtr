/* A private TXT resolver for frontend tests. Do not send external queries. */
#include <arpa/nameser.h>
#include <resolv.h>
#include <string.h>

int res_query(const char *name, int dns_class, int type,
              unsigned char *answer, int capacity)
{
    /* One question and one answer, with a compressed owner name. */
    static const unsigned char prefix[] = {
        0, 1, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0,
        3, 'm', 't', 'r', 4, 't', 'e', 's', 't', 0, 0, 16, 0, 1,
        0xc0, 0x0c, 0, 16, 0, 1, 0, 0, 0, 60, 0
    };
    const char *first;
    const char *last = " | ZZ | example | 2020-01-01";
    unsigned char *p;
    size_t length;

    if (dns_class != ns_c_in || type != ns_t_txt) {
        return -1;
    }
    if (!strcmp(name, "1.0.0.127.mtr.test")) {
        first = " 64512 | 192.0.2.0/24";
    } else if (!strcmp(name, "0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.mtr.test")) {
        first = " 64513 | 2001:db8::/32";
    } else if (!strcmp(name, "1.0.0.127.invalid.test")) {
        first = "64514";
    } else if (!strcmp(name, "1.0.0.127.control.test")) {
        first = "64515\033";
    } else if (!strcmp(name, "1.0.0.127.partial.test")) {
        first = "64516";
        last = "";
    } else {
        return -1;
    }
    length = 2 + strlen(first) + strlen(last);
    if (capacity < 0 || (size_t)capacity < sizeof(prefix) + 1 + length) {
        return -1;
    }
    memcpy(answer, prefix, sizeof(prefix));
    p = answer + sizeof(prefix);
    *p++ = (unsigned char)length;
    *p++ = (unsigned char)strlen(first);
    memcpy(p, first, strlen(first));
    p += strlen(first);
    *p++ = !strcmp(first, "64514") ? 255 : (unsigned char)strlen(last);
    memcpy(p, last, strlen(last));
    return (int)(sizeof(prefix) + 1 + length);
}
