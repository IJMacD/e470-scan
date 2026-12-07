#include "chmp_internal.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

/* Canon PRINT app GetStatus bodies for /canon/ij/command2/port1. */
static const char XML_STATUS_DEVICE[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\" ?>"
    "<cmd xmlns:ivec=\"http://www.canon.com/ns/cmd/2008/07/common/\">"
    "<ivec:contents>"
    "<ivec:operation>GetStatus</ivec:operation>"
    "<ivec:param_set servicetype=\"device\">"
    "</ivec:param_set>"
    "</ivec:contents>"
    "</cmd>";

static const char XML_STATUS_PRINT[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\" ?>"
    "<cmd xmlns:ivec=\"http://www.canon.com/ns/cmd/2008/07/common/\">"
    "<ivec:contents>"
    "<ivec:operation>GetStatus</ivec:operation>"
    "<ivec:param_set servicetype=\"print\">"
    "</ivec:param_set>"
    "</ivec:contents>"
    "</cmd>";

static void copy_text(const char *s, size_t n, char *out, size_t outlen)
{
    if (!out || outlen == 0)
        return;
    if (n >= 9 && memcmp(s, "<![CDATA[", 9) == 0) {
        s += 9;
        n -= 9;
        if (n >= 3 && memcmp(s + n - 3, "]]>", 3) == 0)
            n -= 3;
    }
    while (n && (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')) {
        s++;
        n--;
    }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r' ||
                 s[n - 1] == '\t'))
        n--;
    if (n >= outlen)
        n = outlen - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

/* First <tag> or <tag/> value. tag is the full name, e.g. "ivec:status". */
static void xml_tag(const uint8_t *xml, size_t len, const char *tag,
                    char *out, size_t outlen)
{
    size_t tlen = strlen(tag);
    size_t i;

    if (out && outlen)
        out[0] = '\0';
    if (!xml)
        return;
    for (i = 0; i + tlen + 2 < len; i++) {
        char next;
        const char *start;
        const char *end;
        size_t n;

        if (xml[i] != '<')
            continue;
        if (memcmp(xml + i + 1, tag, tlen) != 0)
            continue;
        next = (char)xml[i + 1 + tlen];
        if (next == '/') {
            return;
        }
        if (next != '>')
            continue;
        start = (const char *)xml + i + 2 + tlen;
        if ((size_t)(start - (const char *)xml) + 9 <= len &&
            memcmp(start, "<![CDATA[", 9) == 0) {
            start += 9;
            end = NULL;
            for (n = (size_t)(start - (const char *)xml); n + 2 < len; n++) {
                if (memcmp(xml + n, "]]>", 3) == 0) {
                    end = (const char *)xml + n;
                    break;
                }
            }
            if (!end)
                return;
        } else {
            end = memchr(start, '<', len - (size_t)(start - (const char *)xml));
            if (!end)
                return;
        }
        n = (size_t)(end - start);
        copy_text(start, n, out, outlen);
        return;
    }
}

static void parse_ifaces(const uint8_t *xml, size_t len, chmp_printer_status *st)
{
    size_t i;
    const char *key = "interface_set id=\"";

    st->n_ifaces = 0;
    if (!xml)
        return;
    for (i = 0; i + strlen(key) < len && st->n_ifaces < CHMP_STATUS_IFACES; i++) {
        chmp_iface *iface;
        const char *id;
        const char *id_end;
        const char *chunk;
        size_t chunk_len;
        size_t j;

        if (memcmp(xml + i, key, strlen(key)) != 0)
            continue;
        id = (const char *)xml + i + strlen(key);
        id_end = memchr(id, '"', len - (size_t)(id - (const char *)xml));
        if (!id_end)
            break;
        iface = &st->ifaces[st->n_ifaces];
        memset(iface, 0, sizeof(*iface));
        copy_text(id, (size_t)(id_end - id), iface->id, sizeof(iface->id));

        chunk = id_end;
        chunk_len = len - (size_t)(chunk - (const char *)xml);
        /* Stop at the next interface so a later item is not reused. */
        for (j = 1; j + strlen(key) < chunk_len; j++) {
            if (memcmp(chunk + j, key, strlen(key)) == 0) {
                chunk_len = j;
                break;
            }
        }
        xml_tag((const uint8_t *)chunk, chunk_len, "vcn:item",
                iface->method, sizeof(iface->method));
        xml_tag((const uint8_t *)chunk, chunk_len, "ivec:hwaddress",
                iface->hwaddr, sizeof(iface->hwaddr));
        st->n_ifaces++;
        i = (size_t)(chunk - (const char *)xml) + chunk_len - 1;
    }
}

void chmp_status_apply_device(const uint8_t *xml, size_t len, chmp_printer_status *st)
{
    if (!st)
        return;
    xml_tag(xml, len, "ivec:response", st->device_response, sizeof(st->device_response));
    parse_ifaces(xml, len, st);
}

void chmp_status_apply_print(const uint8_t *xml, size_t len, chmp_printer_status *st)
{
    if (!st)
        return;
    xml_tag(xml, len, "ivec:response", st->print_response, sizeof(st->print_response));
    xml_tag(xml, len, "ivec:status", st->print_state, sizeof(st->print_state));
}

static void set_err(char *err, size_t errlen, const char *msg)
{
    if (err && errlen)
        snprintf(err, errlen, "%s", msg);
}

static int set_timeouts(int fd, double timeout_sec)
{
    struct timeval tv;
    time_t sec = timeout_sec > 1 ? (time_t)timeout_sec : 30;

    tv.tv_sec = sec;
    tv.tv_usec = 0;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
        return -1;
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0)
        return -1;
    return 0;
}

/* Port1 POST replies are HTTP/1.1 keep-alive with no Content-Length.
 * libcurl waits for the connection to close, so this exchange reads the
 * headers and treats a missing length as an empty body. */
static int connect_printer(const char *host, double timeout_sec, char *err, size_t errlen)
{
    struct addrinfo hints, *res = NULL, *rp;
    int fd = -1;
    int rc;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    rc = getaddrinfo(host, "80", &hints, &res);
    if (rc != 0) {
        set_err(err, errlen, gai_strerror(rc));
        return -1;
    }
    for (rp = res; rp; rp = rp->ai_next) {
        int flags;
        struct pollfd pfd;
        socklen_t slen;
        int soerr = 0;

        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0)
            continue;
        flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
            fcntl(fd, F_SETFL, flags);
            break;
        }
        if (errno != EINPROGRESS) {
            close(fd);
            fd = -1;
            continue;
        }
        pfd.fd = fd;
        pfd.events = POLLOUT;
        rc = poll(&pfd, 1, timeout_sec > 1 ? (int)(timeout_sec * 1000) : 30000);
        slen = sizeof(soerr);
        if (rc <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0 || soerr != 0) {
            close(fd);
            fd = -1;
            continue;
        }
        fcntl(fd, F_SETFL, flags);
        break;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        set_err(err, errlen, "could not connect to status port");
        return -1;
    }
    {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    if (set_timeouts(fd, timeout_sec) != 0) {
        close(fd);
        set_err(err, errlen, "could not set socket timeout");
        return -1;
    }
    return fd;
}

static int send_all(int fd, const void *data, size_t n)
{
    const uint8_t *p = data;
    while (n) {
        ssize_t w = send(fd, p, n, 0);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int recv_some(int fd, uint8_t *buf, size_t cap, size_t *len)
{
    ssize_t n;
    if (*len >= cap)
        return -1;
    n = recv(fd, buf + *len, cap - *len, 0);
    if (n < 0) {
        if (errno == EINTR)
            return 0;
        return -1;
    }
    if (n == 0)
        return -1;
    *len += (size_t)n;
    return 0;
}

static int header_value(const char *headers, const char *name, char *out, size_t outlen)
{
    size_t nlen = strlen(name);
    const char *p = headers;

    while (p && *p) {
        const char *eol = strstr(p, "\r\n");
        size_t linelen = eol ? (size_t)(eol - p) : strlen(p);
        if (linelen > nlen + 1 && strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
            const char *v = p + nlen + 1;
            size_t vn;
            while (*v == ' ' || *v == '\t')
                v++;
            vn = linelen - (size_t)(v - p);
            if (vn >= outlen)
                vn = outlen - 1;
            memcpy(out, v, vn);
            out[vn] = '\0';
            return 0;
        }
        if (!eol)
            break;
        p = eol + 2;
    }
    return -1;
}

static int read_exact(int fd, uint8_t *dst, size_t n, uint8_t *already, size_t *already_len)
{
    size_t have = 0;
    if (*already_len) {
        size_t take = *already_len < n ? *already_len : n;
        memcpy(dst, already, take);
        memmove(already, already + take, *already_len - take);
        *already_len -= take;
        have = take;
    }
    while (have < n) {
        ssize_t r = recv(fd, dst + have, n - have, 0);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (r == 0)
            return -1;
        have += (size_t)r;
    }
    return 0;
}

static int read_chunked(int fd, struct chmp_buf *body, uint8_t *extra, size_t *extra_len)
{
    for (;;) {
        char line[64];
        unsigned long size;
        char *end = NULL;

        for (;;) {
            size_t i;
            for (i = 0; i + 1 < *extra_len; i++) {
                if (extra[i] == '\r' && extra[i + 1] == '\n') {
                    if (i >= sizeof(line))
                        return -1;
                    memcpy(line, extra, i);
                    line[i] = '\0';
                    memmove(extra, extra + i + 2, *extra_len - (i + 2));
                    *extra_len -= i + 2;
                    goto have_line;
                }
            }
            if (recv_some(fd, extra, 4096, extra_len) != 0)
                return -1;
        }
    have_line:
        if (line[0] == '\0')
            continue;
        size = strtoul(line, &end, 16);
        if (end == line)
            return -1;
        if (size == 0) {
            /* Trailer CRLF. */
            if (*extra_len < 2) {
                uint8_t crlf[2];
                size_t need = 2 - *extra_len;
                if (need && read_exact(fd, crlf, need, extra, extra_len) != 0)
                    return -1;
            } else {
                memmove(extra, extra + 2, *extra_len - 2);
                *extra_len -= 2;
            }
            return 0;
        }
        {
            uint8_t *chunk = malloc(size);
            uint8_t crlf[2];
            int rc;
            if (!chunk)
                return -1;
            rc = read_exact(fd, chunk, size, extra, extra_len);
            if (rc == 0)
                rc = read_exact(fd, crlf, 2, extra, extra_len);
            if (rc == 0)
                rc = chmp_buf_append(body, chunk, size);
            free(chunk);
            if (rc != 0)
                return -1;
        }
    }
}

static chmp_status http_exchange(int fd, const char *host, const char *xml,
                                 const char *label, int verbose,
                                 struct chmp_buf *body, char *err, size_t errlen)
{
    char req[1024];
    int nreq;
    uint8_t buf[8192];
    size_t len = 0;
    char *split;
    char cl[32];
    char te[64];
    long content_length = 0;
    int chunked = 0;

    nreq = snprintf(req, sizeof(req),
                    "POST %s HTTP/1.1\r\n"
                    "Host: %s\r\n"
                    "X-CHMP-Version: 1.0\r\n"
                    "Content-Type: application/octet-stream\r\n"
                    "Content-Length: %zu\r\n"
                    "Connection: Keep-Alive\r\n"
                    "\r\n",
                    CHMP_STATUS_ENDPOINT, host, strlen(xml));
    if (nreq < 0 || (size_t)nreq >= sizeof(req)) {
        set_err(err, errlen, "status request too long");
        return CHMP_ERR_PARAM;
    }
    if (send_all(fd, req, (size_t)nreq) != 0 || send_all(fd, xml, strlen(xml)) != 0) {
        set_err(err, errlen, "status POST failed");
        return CHMP_ERR_IO;
    }
    while (!memmem(buf, len, "\r\n\r\n", 4)) {
        if (recv_some(fd, buf, sizeof(buf), &len) != 0) {
            set_err(err, errlen, "status POST response timed out");
            return CHMP_ERR_TIMEOUT;
        }
    }
    /* Empty POST body: do not wait for more bytes when length is absent. */
    split = memmem(buf, len, "\r\n\r\n", 4);
    if (!split) {
        set_err(err, errlen, "status POST rejected");
        return CHMP_ERR_HTTP;
    }
    *split = '\0';
    if (!strstr((char *)buf, "200")) {
        set_err(err, errlen, "status POST rejected");
        return CHMP_ERR_HTTP;
    }

    nreq = snprintf(req, sizeof(req),
                    "GET %s HTTP/1.1\r\n"
                    "Host: %s\r\n"
                    "X-CHMP-Version: 1.0\r\n"
                    "Connection: Keep-Alive\r\n"
                    "\r\n",
                    CHMP_STATUS_ENDPOINT, host);
    if (send_all(fd, req, (size_t)nreq) != 0) {
        set_err(err, errlen, "status GET failed");
        return CHMP_ERR_IO;
    }

    len = 0;
    while (!memmem(buf, len, "\r\n\r\n", 4)) {
        if (recv_some(fd, buf, sizeof(buf), &len) != 0) {
            set_err(err, errlen, "status GET response timed out");
            return CHMP_ERR_TIMEOUT;
        }
    }
    split = memmem(buf, len, "\r\n\r\n", 4);
    if (!split) {
        set_err(err, errlen, "status GET rejected");
        return CHMP_ERR_HTTP;
    }
    *split = '\0';
    if (!strstr((char *)buf, "200")) {
        set_err(err, errlen, "status GET rejected");
        return CHMP_ERR_HTTP;
    }
    {
        size_t header_len = (size_t)(split - (char *)buf) + 4;
        size_t extra_len = len - header_len;
        uint8_t extra[8192];
        if (extra_len > sizeof(extra))
            extra_len = sizeof(extra);
        memcpy(extra, buf + header_len, extra_len);

        chunked = header_value((char *)buf, "Transfer-Encoding", te, sizeof(te)) == 0 &&
                  strstr(te, "chunked");
        if (header_value((char *)buf, "Content-Length", cl, sizeof(cl)) == 0)
            content_length = strtol(cl, NULL, 10);
        chmp_buf_clear(body);
        if (chunked) {
            if (read_chunked(fd, body, extra, &extra_len) != 0) {
                set_err(err, errlen, "bad chunked status response");
                return CHMP_ERR_PROTO;
            }
        } else if (content_length > 0) {
            uint8_t *raw = malloc((size_t)content_length);
            if (!raw) {
                set_err(err, errlen, "out of memory");
                return CHMP_ERR_NOMEM;
            }
            if (read_exact(fd, raw, (size_t)content_length, extra, &extra_len) != 0 ||
                chmp_buf_append(body, raw, (size_t)content_length) != 0) {
                free(raw);
                set_err(err, errlen, "short status response");
                return CHMP_ERR_IO;
            }
            free(raw);
        }
    }
    if (verbose) {
        size_t i, n = body->len < 12 ? body->len : 12;
        fprintf(stderr, "[chmp] %s: %zu bytes ", label, body->len);
        for (i = 0; i < n; i++)
            fprintf(stderr, "%02x", body->data[i]);
        fputc('\n', stderr);
    }
    return CHMP_OK;
}

static int body_has_ok(const struct chmp_buf *body)
{
    size_t i;
    if (!body->data)
        return 0;
    for (i = 0; i + 1 < body->len; i++) {
        if (body->data[i] == 'O' && body->data[i + 1] == 'K')
            return 1;
    }
    return 0;
}

chmp_status chmp_query_printer_status(const char *host, double timeout_sec,
                                      int verbose, chmp_printer_status *out,
                                      char *err, size_t errlen)
{
    int fd;
    struct chmp_buf resp;
    chmp_status st;
    double timeout = timeout_sec > 0 ? timeout_sec : 30.0;

    if (err && errlen)
        err[0] = '\0';
    if (!host || !host[0] || !out)
        return CHMP_ERR_PARAM;
    memset(out, 0, sizeof(*out));

    fd = connect_printer(host, timeout, err, errlen);
    if (fd < 0)
        return CHMP_ERR_IO;
    chmp_buf_init(&resp);

    st = http_exchange(fd, host, XML_STATUS_DEVICE, "GetStatus device", verbose,
                       &resp, err, errlen);
    if (st != CHMP_OK)
        goto done;
    if (!body_has_ok(&resp)) {
        set_err(err, errlen, "GetStatus device rejected");
        st = CHMP_ERR_PROTO;
        goto done;
    }
    chmp_status_apply_device(resp.data, resp.len, out);

    st = http_exchange(fd, host, XML_STATUS_PRINT, "GetStatus print", verbose,
                       &resp, err, errlen);
    if (st != CHMP_OK)
        goto done;
    if (!body_has_ok(&resp)) {
        set_err(err, errlen, "GetStatus print rejected");
        st = CHMP_ERR_PROTO;
        goto done;
    }
    chmp_status_apply_print(resp.data, resp.len, out);
    st = CHMP_OK;

done:
    chmp_buf_free(&resp);
    close(fd);
    return st;
}
