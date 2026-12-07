#include "chmp_internal.h"

#include <stdarg.h>

void chmp_vlog(chmp_client *c, const char *fmt, ...)
{
    va_list ap;
    if (!c || !c->verbose)
        return;
    va_start(ap, fmt);
    fputs("[chmp] ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

void chmp_set_error(chmp_client *c, const char *fmt, ...)
{
    va_list ap;
    if (!c)
        return;
    va_start(ap, fmt);
    vsnprintf(c->errbuf, sizeof(c->errbuf), fmt, ap);
    va_end(ap);
}

const char *chmp_strerror(chmp_status st)
{
    switch (st) {
    case CHMP_OK: return "ok";
    case CHMP_ERR_PARAM: return "invalid parameter";
    case CHMP_ERR_NOMEM: return "out of memory";
    case CHMP_ERR_IO: return "I/O error";
    case CHMP_ERR_HTTP: return "HTTP error";
    case CHMP_ERR_PROTO: return "protocol error";
    case CHMP_ERR_TIMEOUT: return "timeout";
    default: return "unknown error";
    }
}

const char *chmp_last_error(const chmp_client *c)
{
    if (!c || !c->errbuf[0])
        return "";
    return c->errbuf;
}

int chmp_buf_init(struct chmp_buf *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return 0;
}

void chmp_buf_free(struct chmp_buf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void chmp_buf_clear(struct chmp_buf *b)
{
    b->len = 0;
}

int chmp_buf_append(struct chmp_buf *b, const void *data, size_t n)
{
    if (n == 0)
        return 0;
    if (b->len + n > b->cap) {
        size_t ncap = b->cap ? b->cap : 4096;
        while (ncap < b->len + n)
            ncap *= 2;
        uint8_t *p = (uint8_t *)realloc(b->data, ncap);
        if (!p)
            return -1;
        b->data = p;
        b->cap = ncap;
    }
    memcpy(b->data + b->len, data, n);
    b->len += n;
    return 0;
}

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    struct chmp_buf *b = (struct chmp_buf *)userdata;
    size_t n = size * nmemb;
    if (chmp_buf_append(b, ptr, n) != 0)
        return 0;
    return n;
}

chmp_client *chmp_open(const char *host, double timeout_sec)
{
    return chmp_open_path(host, CHMP_ENDPOINT, timeout_sec);
}

chmp_client *chmp_open_path(const char *host, const char *path, double timeout_sec)
{
    chmp_client *c;
    size_t url_len;

    if (!host || !host[0] || !path || path[0] != '/')
        return NULL;

    c = (chmp_client *)calloc(1, sizeof(*c));
    if (!c)
        return NULL;

    c->host = strdup(host);
    if (!c->host) {
        free(c);
        return NULL;
    }

    url_len = strlen("http://") + strlen(host) + strlen(path) + 1;
    c->base_url = (char *)malloc(url_len);
    if (!c->base_url) {
        free(c->host);
        free(c);
        return NULL;
    }
    snprintf(c->base_url, url_len, "http://%s%s", host, path);

    c->timeout_sec = timeout_sec > 0 ? timeout_sec : 30.0;
    {
        static int curl_inited;
        if (!curl_inited) {
            curl_global_init(CURL_GLOBAL_DEFAULT);
            curl_inited = 1;
        }
    }
    c->curl = curl_easy_init();
    if (!c->curl) {
        free(c->base_url);
        free(c->host);
        free(c);
        return NULL;
    }

    curl_easy_setopt(c->curl, CURLOPT_URL, c->base_url);
    curl_easy_setopt(c->curl, CURLOPT_TCP_NODELAY, 1L);
    curl_easy_setopt(c->curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(c->curl, CURLOPT_CONNECTTIMEOUT, c->timeout_sec);
    curl_easy_setopt(c->curl, CURLOPT_TIMEOUT, c->timeout_sec);
    curl_easy_setopt(c->curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c->curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c->curl, CURLOPT_USERAGENT, "libchmp/0.1");
    /* Keep the connection for POST+GET exchange pairs. */
    curl_easy_setopt(c->curl, CURLOPT_FORBID_REUSE, 0L);
    curl_easy_setopt(c->curl, CURLOPT_FRESH_CONNECT, 0L);

    return c;
}

void chmp_close(chmp_client *c)
{
    if (!c)
        return;
    if (c->curl)
        curl_easy_cleanup(c->curl);
    free(c->base_url);
    free(c->host);
    free(c);
}

void chmp_set_verbose(chmp_client *c, int verbose)
{
    if (c)
        c->verbose = verbose ? 1 : 0;
}

static chmp_status do_request(chmp_client *c, int is_post,
                              const uint8_t *body, size_t body_len,
                              struct chmp_buf *out)
{
    CURLcode rc;
    long http_code = 0;
    struct curl_slist *hdrs = NULL;

    chmp_buf_clear(out);

    hdrs = curl_slist_append(hdrs, CHMP_VERSION_HDR);
    hdrs = curl_slist_append(hdrs, "Connection: Keep-Alive");
    if (is_post)
        hdrs = curl_slist_append(hdrs, "Content-Type: application/octet-stream");

    curl_easy_setopt(c->curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(c->curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(c->curl, CURLOPT_WRITEDATA, out);
    /* Transfer timeout: image chunks can be slow; use a longer read timeout
     * for the overall scan loop caller. Per-request use connect timeout +
     * a generous transfer timeout. */
    curl_easy_setopt(c->curl, CURLOPT_TIMEOUT, c->timeout_sec > 60 ? c->timeout_sec : 120.0);

    if (is_post) {
        curl_easy_setopt(c->curl, CURLOPT_POST, 1L);
        curl_easy_setopt(c->curl, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(c->curl, CURLOPT_POSTFIELDSIZE, (long)body_len);
    } else {
        /* Clear any leftover POST body, then force GET last.
         * Setting POSTFIELDSIZE after HTTPGET re-arms an empty chunked
         * POST; Canon answers that with HTTP 409 Conflict. */
        curl_easy_setopt(c->curl, CURLOPT_POSTFIELDS, NULL);
        curl_easy_setopt(c->curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)0);
        curl_easy_setopt(c->curl, CURLOPT_HTTPGET, 1L);
    }

    rc = curl_easy_perform(c->curl);
    curl_slist_free_all(hdrs);

    if (rc == CURLE_OPERATION_TIMEDOUT) {
        chmp_set_error(c, "HTTP timeout: %s", curl_easy_strerror(rc));
        return CHMP_ERR_TIMEOUT;
    }
    if (rc != CURLE_OK) {
        chmp_set_error(c, "curl: %s", curl_easy_strerror(rc));
        return CHMP_ERR_IO;
    }

    curl_easy_getinfo(c->curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (http_code != 200) {
        chmp_set_error(c, "HTTP status %ld", http_code);
        return CHMP_ERR_HTTP;
    }
    return CHMP_OK;
}

chmp_status chmp_exchange(chmp_client *c, const uint8_t *body, size_t body_len,
                          struct chmp_buf *out, const char *label)
{
    chmp_status st;
    struct chmp_buf discard;

    chmp_buf_init(&discard);
    st = do_request(c, 1, body, body_len, &discard);
    chmp_buf_free(&discard);
    if (st != CHMP_OK)
        return st;

    st = do_request(c, 0, NULL, 0, out);
    if (st != CHMP_OK)
        return st;

    if (c->verbose) {
        char preview[48];
        size_t i, n = out->len < 12 ? out->len : 12;
        for (i = 0; i < n; i++)
            sprintf(preview + i * 2, "%02x", out->data[i]);
        preview[n * 2] = '\0';
        chmp_vlog(c, "%s: %zu bytes %s", label ? label : "exchange", out->len, preview);
    }
    return CHMP_OK;
}
