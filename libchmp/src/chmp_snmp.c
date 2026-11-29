#include "chmp.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* Canon model description (ScanGear uses this with SNMPv1). */
static const uint32_t OID_CANON_DESC[] = {
    1, 3, 6, 1, 4, 1, 1602, 1, 3, 3, 1, 100, 60, 1, 3, 1
};
static const uint32_t OID_CANON_MDL[] = {
    1, 3, 6, 1, 4, 1, 1602, 1, 1, 1, 1, 0
};
/* Printer serial / PSE. */
static const uint32_t OID_CANON_SERIAL[] = {
    1, 3, 6, 1, 4, 1, 1602, 1, 2, 1, 8, 1, 3, 1, 1};
/* IEEE 1284 device ID (…;PSE:AAAA12345;…). */
static const uint32_t OID_IEEE1284_ID[] = {
    1, 3, 6, 1, 4, 1, 2699, 1, 2, 1, 2, 1, 1, 3, 1};
static const uint32_t OID_SYS_DESCR[] = { 1, 3, 6, 1, 2, 1, 1, 1, 0 };

static int ber_len_size(size_t n)
{
    if (n < 128)
        return 1;
    if (n < 256)
        return 2;
    return 3;
}

static uint8_t *ber_put_len(uint8_t *p, size_t n)
{
    if (n < 128) {
        *p++ = (uint8_t)n;
    } else if (n < 256) {
        *p++ = 0x81;
        *p++ = (uint8_t)n;
    } else {
        *p++ = 0x82;
        *p++ = (uint8_t)(n >> 8);
        *p++ = (uint8_t)n;
    }
    return p;
}

static uint8_t *ber_put_int(uint8_t *p, int v)
{
    uint8_t tmp[4];
    int n = 0;
    unsigned u = (unsigned)v;
    if (v < 0)
        return p;
    do {
        tmp[n++] = (uint8_t)(u & 0xFF);
        u >>= 8;
    } while (u);
    if (tmp[n - 1] & 0x80)
        tmp[n++] = 0;
    *p++ = 0x02;
    *p++ = (uint8_t)n;
    while (n--)
        *p++ = tmp[n];
    return p;
}

static uint8_t *ber_put_null(uint8_t *p)
{
    *p++ = 0x05;
    *p++ = 0x00;
    return p;
}

static uint8_t *ber_put_octets(uint8_t *p, const char *s)
{
    size_t n = strlen(s);
    *p++ = 0x04;
    p = ber_put_len(p, n);
    memcpy(p, s, n);
    return p + n;
}

static uint8_t *ber_put_oid(uint8_t *p, const uint32_t *oid, size_t oid_n)
{
    uint8_t body[64];
    size_t i, bn = 0;

    if (oid_n < 2)
        return p;
    body[bn++] = (uint8_t)(40 * oid[0] + oid[1]);
    for (i = 2; i < oid_n; i++) {
        uint32_t v = oid[i];
        uint8_t stack[8];
        int k = 0;
        stack[k++] = (uint8_t)(v & 0x7F);
        v >>= 7;
        while (v) {
            stack[k++] = (uint8_t)((v & 0x7F) | 0x80);
            v >>= 7;
        }
        while (k--)
            body[bn++] = stack[k];
    }
    *p++ = 0x06;
    p = ber_put_len(p, bn);
    memcpy(p, body, bn);
    return p + bn;
}

static int snmp_build_get(uint8_t *out, size_t cap, const char *community,
                          int req_id, const uint32_t *oid, size_t oid_n)
{
    uint8_t inner[128];
    uint8_t *p;
    uint8_t seq_vb[96], seq_vbl[112], pdu[160];
    size_t n_vb, n_vbl, n_pdu, n_inner;

    /* varbind: SEQUENCE { OID, NULL } */
    p = ber_put_oid(seq_vb, oid, oid_n);
    p = ber_put_null(p);
    n_vb = (size_t)(p - seq_vb);

    p = seq_vbl;
    *p++ = 0x30; /* VarBindList */
    p = ber_put_len(p, 1 + (size_t)ber_len_size(n_vb) + n_vb);
    *p++ = 0x30; /* VarBind */
    p = ber_put_len(p, n_vb);
    memcpy(p, seq_vb, n_vb);
    p += n_vb;
    n_vbl = (size_t)(p - seq_vbl);

    /* GetRequest-PDU = [0] implicit SEQUENCE */
    p = pdu;
    p = ber_put_int(p, req_id);
    p = ber_put_int(p, 0);
    p = ber_put_int(p, 0);
    memcpy(p, seq_vbl, n_vbl);
    p += n_vbl;
    n_pdu = (size_t)(p - pdu);

    p = inner;
    p = ber_put_int(p, 0); /* version SNMPv1 */
    p = ber_put_octets(p, community);
    *p++ = 0xA0; /* GetRequest */
    p = ber_put_len(p, n_pdu);
    memcpy(p, pdu, n_pdu);
    p += n_pdu;
    n_inner = (size_t)(p - inner);

    if (2 + (size_t)ber_len_size(n_inner) + n_inner > cap)
        return -1;
    p = out;
    *p++ = 0x30;
    p = ber_put_len(p, n_inner);
    memcpy(p, inner, n_inner);
    return (int)((size_t)(p - out) + n_inner);
}

static int ber_skip_len(const uint8_t *p, size_t remain, size_t *len, size_t *hdr)
{
    if (remain < 2)
        return -1;
    if (!(p[1] & 0x80)) {
        *len = p[1];
        *hdr = 2;
        return 0;
    }
    {
        int n = p[1] & 0x7F;
        size_t v = 0;
        int i;
        if (n < 1 || n > 2 || remain < 2 + (size_t)n)
            return -1;
        for (i = 0; i < n; i++)
            v = (v << 8) | p[2 + i];
        *len = v;
        *hdr = 2 + (size_t)n;
        return 0;
    }
}

static int snmp_parse_octet_string(const uint8_t *buf, size_t n, const char *community,
                                   char *out, size_t out_n)
{
    size_t i;
    const char *best = NULL;
    size_t best_len = 0;
    for (i = 0; i + 2 < n; i++) {
        if (buf[i] != 0x04)
            continue;
        {
            size_t len = 0, hdr = 0, k;
            int ok = 1;
            const char *s;
            if (ber_skip_len(buf + i, n - i, &len, &hdr) != 0)
                continue;
            if (hdr + len > n - i || len < 4 || len >= out_n || len >= 200)
                continue;
            s = (const char *)(buf + i + hdr);
            for (k = 0; k < len; k++) {
                unsigned char c = (unsigned char)s[k];
                if (c < 0x20 || c > 0x7e) {
                    ok = 0;
                    break;
                }
            }
            if (!ok)
                continue;
            if (community && strlen(community) == len && !memcmp(s, community, len))
                continue;
            if (len > best_len) {
                best = s;
                best_len = len;
            }
        }
    }
    if (!best)
        return -1;
    memcpy(out, best, best_len);
    out[best_len] = '\0';
    return 0;
}

static int snmp_get(const char *host, const char *community,
                    const uint32_t *oid, size_t oid_n, char *out, size_t out_n)
{
    uint8_t req[256], resp[512];
    int req_n, fd, n;
    struct sockaddr_in addr;
    struct timeval tv;

    req_n = snmp_build_get(req, sizeof(req), community, 1, oid, oid_n);
    if (req_n <= 0)
        return -1;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(161);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        close(fd);
        return -1;
    }
    if (sendto(fd, req, (size_t)req_n, 0, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    n = (int)recv(fd, resp, sizeof(resp), 0);
    close(fd);
    if (n <= 0)
        return -1;
    return snmp_parse_octet_string(resp, (size_t)n, community, out, out_n);
}

static void tidy_model(char *s)
{
    /* sysDescr sometimes ends with " /P." */
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '.' || s[n - 1] == ' ' || s[n - 1] == '/'))
        s[--n] = '\0';
}

chmp_status chmp_query_model(const char *host, char *buf, size_t buflen)
{
    static const char *communities[] = { "public", "canon_admin", NULL };
    /* MDL first so SANE "Canon" + model is not "Canon Canon …". */
    const uint32_t *oids[] = { OID_CANON_MDL, OID_CANON_DESC, OID_SYS_DESCR, NULL };
    const size_t oid_ns[] = {
        sizeof(OID_CANON_MDL) / sizeof(OID_CANON_MDL[0]),
        sizeof(OID_CANON_DESC) / sizeof(OID_CANON_DESC[0]),
        sizeof(OID_SYS_DESCR) / sizeof(OID_SYS_DESCR[0])
    };
    int c, o;

    if (!host || !buf || buflen < 8)
        return CHMP_ERR_PARAM;
    buf[0] = '\0';

    for (c = 0; communities[c]; c++) {
        for (o = 0; oids[o]; o++) {
            if (snmp_get(host, communities[c], oids[o], oid_ns[o], buf, buflen) == 0) {
                tidy_model(buf);
                if (buf[0])
                    return CHMP_OK;
            }
        }
    }
    return CHMP_ERR_IO;
}

static int extract_pse(const char *devid, char *out, size_t out_n)
{
    const char *p = strstr(devid, "PSE:");
    size_t i = 0;
    if (!p)
        return -1;
    p += 4;
    while (p[i] && p[i] != ';' && i + 1 < out_n)
    {
        out[i] = p[i];
        i++;
    }
    out[i] = '\0';
    return i > 0 ? 0 : -1;
}

chmp_status chmp_query_serial(const char *host, char *buf, size_t buflen)
{
    /* ScanGear uses canon_admin for the serial OID. */
    static const char *communities[] = {"canon_admin", "public", NULL};
    char tmp[256];
    int c;

    if (!host || !buf || buflen < 8)
        return CHMP_ERR_PARAM;
    buf[0] = '\0';

    for (c = 0; communities[c]; c++)
    {
        if (snmp_get(host, communities[c], OID_CANON_SERIAL,
                     sizeof(OID_CANON_SERIAL) / sizeof(OID_CANON_SERIAL[0]),
                     buf, buflen) == 0 &&
            buf[0] && strcmp(buf, communities[c]) != 0)
            return CHMP_OK;
    }

    /* Fallback: PSE: field in IEEE 1284 device ID. */
    for (c = 0; communities[c]; c++)
    {
        if (snmp_get(host, communities[c], OID_IEEE1284_ID,
                     sizeof(OID_IEEE1284_ID) / sizeof(OID_IEEE1284_ID[0]),
                     tmp, sizeof(tmp)) == 0 &&
            extract_pse(tmp, buf, buflen) == 0)
            return CHMP_OK;
    }
    return CHMP_ERR_IO;
}
