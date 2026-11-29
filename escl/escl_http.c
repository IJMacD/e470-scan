#include "escl_http.h"

#include "chmp.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef IPV6_V6ONLY
#define IPV6_V6ONLY 27
#endif

struct escl_job {
    char id[64];
    uint8_t *jpeg;
    size_t jpeg_len;
    int ready;
    int consumed;
    int aborted;
    char err[256];
    pthread_t thread;
    pthread_mutex_t mu;
    int dpi;
    int gray;
    chmp_region region;
    char host[256];
};

struct escl_state {
    char printer_host[256];
    char make_and_model[128];
    char serial_number[64];
    char uuid[64];
    char caps_xml[4096];
    int verbose;
    int busy;
    struct escl_job *job;
    pthread_mutex_t mu;
    int listen_fd;
    unsigned port;
};

static struct escl_state g;

static void escl_log(const char *fmt, ...)
{
    va_list ap;
    if (!g.verbose)
        return;
    va_start(ap, fmt);
    fputs("[escl] ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

void escl_set_verbose(int verbose)
{
    g.verbose = verbose ? 1 : 0;
}

void escl_set_printer_host(const char *host)
{
    strncpy(g.printer_host, host, sizeof(g.printer_host) - 1);
}

void escl_set_make_and_model(const char *model)
{
    if (model && model[0])
        snprintf(g.make_and_model, sizeof(g.make_and_model), "%s", model);
    else
        snprintf(g.make_and_model, sizeof(g.make_and_model), "Canon scanner (CHMP)");
}

void escl_set_serial_number(const char *serial)
{
    if (serial && serial[0])
        snprintf(g.serial_number, sizeof(g.serial_number), "%s", serial);
    else
        g.serial_number[0] = '\0';
}

static void rebuild_caps_xml(void)
{
    /* Prefer serial for a stable UUID; fall back to host hash. */
    unsigned h = 2166136261u;
    const char *p;
    const char *id = g.serial_number[0] ? g.serial_number : g.printer_host;
    const char *serial_xml = g.serial_number[0] ? g.serial_number : "unknown";
    for (p = id; *p; p++) {
        h ^= (unsigned char)*p;
        h *= 16777619u;
    }
    snprintf(g.uuid, sizeof(g.uuid),
             "00000000-0000-4000-8000-%012x", h & 0xffffffffu);

    snprintf(g.caps_xml, sizeof(g.caps_xml),
             "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
             "<scan:ScannerCapabilities "
             "xmlns:scan=\"http://schemas.hp.com/imaging/escl/2011/05/03\" "
             "xmlns:pwg=\"http://www.pwg.org/schemas/2010/12/sm\">"
             "<pwg:Version>2.63</pwg:Version>"
             "<pwg:MakeAndModel>%s</pwg:MakeAndModel>"
             "<pwg:SerialNumber>%s</pwg:SerialNumber>"
             "<scan:Manufacturer>Canon</scan:Manufacturer>"
             "<scan:UUID>%s</scan:UUID>"
             "<scan:AdminURI></scan:AdminURI>"
             "<scan:IconURI></scan:IconURI>"
             "<scan:Platen><scan:PlatenInputCaps>"
             "<scan:MinWidth>300</scan:MinWidth><scan:MaxWidth>2550</scan:MaxWidth>"
             "<scan:MinHeight>300</scan:MinHeight><scan:MaxHeight>3507</scan:MaxHeight>"
             "<scan:MaxScanRegions>1</scan:MaxScanRegions>"
             "<scan:SettingProfiles><scan:SettingProfile>"
             "<scan:ColorModes>"
             "<scan:ColorMode>RGB24</scan:ColorMode>"
             "<scan:ColorMode>Grayscale8</scan:ColorMode>"
             "</scan:ColorModes>"
             "<scan:DocumentFormats>"
             "<pwg:DocumentFormat>image/jpeg</pwg:DocumentFormat>"
             "</scan:DocumentFormats>"
             "<scan:SupportedResolutions><scan:DiscreteResolutions>"
             "<scan:DiscreteResolution>"
             "<scan:XResolution>75</scan:XResolution><scan:YResolution>75</scan:YResolution>"
             "</scan:DiscreteResolution>"
             "<scan:DiscreteResolution>"
             "<scan:XResolution>150</scan:XResolution><scan:YResolution>150</scan:YResolution>"
             "</scan:DiscreteResolution>"
             "<scan:DiscreteResolution>"
             "<scan:XResolution>300</scan:XResolution><scan:YResolution>300</scan:YResolution>"
             "</scan:DiscreteResolution>"
             "<scan:DiscreteResolution>"
             "<scan:XResolution>600</scan:XResolution><scan:YResolution>600</scan:YResolution>"
             "</scan:DiscreteResolution>"
             "</scan:DiscreteResolutions></scan:SupportedResolutions>"
             "</scan:SettingProfile></scan:SettingProfiles>"
             "</scan:PlatenInputCaps></scan:Platen>"
             "</scan:ScannerCapabilities>",
             g.make_and_model[0] ? g.make_and_model : "Canon scanner (CHMP)",
             serial_xml,
             g.uuid);
}

static void http_reply(int fd, int code, const char *reason, const char *ctype,
                       const void *body, size_t len, const char *extra_hdr)
{
    char hdr[640];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: close\r\n"
                     "%s%s%s"
                     "%s%s"
                     "\r\n",
                     code, reason, len,
                     ctype ? "Content-Type: " : "", ctype ? ctype : "", ctype ? "\r\n" : "",
                     extra_hdr ? extra_hdr : "", extra_hdr ? "\r\n" : "");
    (void)write(fd, hdr, (size_t)n);
    if (body && len)
        (void)write(fd, body, len);
}

static void *scan_thread(void *arg)
{
    struct escl_job *job = (struct escl_job *)arg;
    chmp_client *c = chmp_open(job->host, 60.0);
    uint8_t *jpeg = NULL;
    size_t len = 0;
    chmp_status st;

    escl_log("scan job %s start host=%s dpi=%d gray=%d %dx%d+%d+%d",
             job->id, job->host, job->dpi, job->gray,
             job->region.width, job->region.height, job->region.x, job->region.y);

    if (!c) {
        pthread_mutex_lock(&job->mu);
        job->aborted = 1;
        snprintf(job->err, sizeof(job->err), "chmp_open failed");
        job->ready = 1;
        pthread_mutex_unlock(&job->mu);
        escl_log("scan job %s failed: chmp_open", job->id);
    } else {
        if (g.verbose)
            chmp_set_verbose(c, 1);
        st = chmp_scan_jpeg(c, &job->region, job->dpi, job->gray, &jpeg, &len);
        chmp_close(c);
        pthread_mutex_lock(&job->mu);
        if (st == CHMP_OK) {
            job->jpeg = jpeg;
            job->jpeg_len = len;
            escl_log("scan job %s ready %zu bytes", job->id, len);
        } else {
            free(jpeg);
            job->aborted = 1;
            snprintf(job->err, sizeof(job->err), "%s", chmp_strerror(st));
            escl_log("scan job %s failed: %s", job->id, job->err);
        }
        job->ready = 1;
        pthread_mutex_unlock(&job->mu);
    }
    pthread_mutex_lock(&g.mu);
    g.busy = 0;
    pthread_mutex_unlock(&g.mu);
    return NULL;
}

static int xml_get_int(const char *xml, const char *tag, int def)
{
    char open[80];
    const char *a, *b;
    snprintf(open, sizeof(open), "<%s>", tag);
    a = strstr(xml, open);
    if (!a)
        return def;
    a += strlen(open);
    b = strchr(a, '<');
    if (!b)
        return def;
    return atoi(a);
}

static void handle_post_jobs(int fd, const char *body)
{
    struct escl_job *job;
    int dpi = 300, gray = 0;
    int x300 = 0, y300 = 0, w300 = 2550, h300 = 3507;
    char loc[128];

    pthread_mutex_lock(&g.mu);
    if (g.busy) {
        pthread_mutex_unlock(&g.mu);
        http_reply(fd, 503, "Service Unavailable", "text/plain", "busy", 4, NULL);
        return;
    }
    if (g.job) {
        free(g.job->jpeg);
        free(g.job);
        g.job = NULL;
    }
    g.busy = 1;
    pthread_mutex_unlock(&g.mu);

    if (body) {
        dpi = xml_get_int(body, "scan:XResolution", 300);
        if (dpi != 75 && dpi != 150 && dpi != 300 && dpi != 600)
            dpi = 300;
        if (strstr(body, "Grayscale8"))
            gray = 1;
        {
            const char *p;
            if ((p = strstr(body, "<pwg:XOffset>")))
                x300 = atoi(p + 13);
            if ((p = strstr(body, "<pwg:YOffset>")))
                y300 = atoi(p + 13);
            if ((p = strstr(body, "<pwg:Width>")))
                w300 = atoi(p + 11);
            if ((p = strstr(body, "<pwg:Height>")))
                h300 = atoi(p + 12);
        }
    }

    job = (struct escl_job *)calloc(1, sizeof(*job));
    if (!job) {
        pthread_mutex_lock(&g.mu);
        g.busy = 0;
        pthread_mutex_unlock(&g.mu);
        http_reply(fd, 500, "Internal Server Error", "text/plain", "oom", 3, NULL);
        return;
    }
    snprintf(job->id, sizeof(job->id), "%ld", (long)time(NULL));
    strncpy(job->host, g.printer_host, sizeof(job->host) - 1);
    job->dpi = dpi;
    job->gray = gray;
    if (x300 == 0 && y300 == 0 && w300 >= 2480 && h300 >= 3400 && dpi == 300 && !gray)
        chmp_region_paper_a4(&job->region, 300);
    else
        chmp_region_from_mm(&job->region, dpi, w300 / 300.0 * 25.4, h300 / 300.0 * 25.4,
                            x300 / 300.0 * 25.4, y300 / 300.0 * 25.4);
    pthread_mutex_init(&job->mu, NULL);

    pthread_mutex_lock(&g.mu);
    g.job = job;
    pthread_mutex_unlock(&g.mu);

    if (pthread_create(&job->thread, NULL, scan_thread, job) != 0) {
        pthread_mutex_lock(&g.mu);
        g.busy = 0;
        g.job = NULL;
        pthread_mutex_unlock(&g.mu);
        free(job);
        http_reply(fd, 500, "Internal Server Error", "text/plain", "thread", 6, NULL);
        return;
    }
    pthread_detach(job->thread);

    snprintf(loc, sizeof(loc), "Location: /eSCL/ScanJobs/%s", job->id);
    http_reply(fd, 201, "Created", NULL, "", 0, loc);
}

static void handle_next_document(int fd)
{
    struct escl_job *job;
    pthread_mutex_lock(&g.mu);
    job = g.job;
    pthread_mutex_unlock(&g.mu);
    if (!job) {
        http_reply(fd, 404, "Not Found", "text/plain", "no job", 6, NULL);
        return;
    }
    pthread_mutex_lock(&job->mu);
    if (!job->ready) {
        pthread_mutex_unlock(&job->mu);
        http_reply(fd, 503, "Service Unavailable", "text/plain", "pending", 7, "Retry-After: 2");
        return;
    }
    if (job->aborted || !job->jpeg) {
        char err[256];
        snprintf(err, sizeof(err), "%s", job->err[0] ? job->err : "scan failed");
        pthread_mutex_unlock(&job->mu);
        http_reply(fd, 500, "Internal Server Error", "text/plain", err, strlen(err), NULL);
        return;
    }
    if (job->consumed) {
        pthread_mutex_unlock(&job->mu);
        http_reply(fd, 404, "Not Found", "text/plain", "done", 4, NULL);
        return;
    }
    job->consumed = 1;
    {
        size_t n = job->jpeg_len;
        uint8_t *jpeg = job->jpeg;
        pthread_mutex_unlock(&job->mu);
        http_reply(fd, 200, "OK", "image/jpeg", jpeg, n, NULL);
    }
}

/* Read until headers complete; pull Content-Length body if present. */
static int read_http_request(int fd, char *buf, size_t buflen, char **body_out)
{
    size_t used = 0;
    ssize_t n;
    char *hdr_end = NULL;
    size_t content_len = 0;
    const char *cl;

    *body_out = NULL;
    while (used + 1 < buflen) {
        n = read(fd, buf + used, buflen - 1 - used);
        if (n <= 0)
            break;
        used += (size_t)n;
        buf[used] = '\0';
        hdr_end = strstr(buf, "\r\n\r\n");
        if (hdr_end)
            break;
    }
    if (!hdr_end)
        return (int)used;

    cl = buf;
    while (cl && cl < hdr_end) {
        if (!strncasecmp(cl, "Content-Length:", 15)) {
            content_len = (size_t)strtoul(cl + 15, NULL, 10);
            break;
        }
        cl = strstr(cl, "\r\n");
        if (!cl || cl >= hdr_end)
            break;
        cl += 2;
    }

    *body_out = hdr_end + 4;
    {
        size_t have = used - (size_t)(*body_out - buf);
        while (have < content_len && used + 1 < buflen) {
            n = read(fd, buf + used, buflen - 1 - used);
            if (n <= 0)
                break;
            used += (size_t)n;
            buf[used] = '\0';
            have = used - (size_t)(*body_out - buf);
        }
    }
    return (int)used;
}

static void handle_client(int fd)
{
    char req[65536];
    char method[16], path[512];
    char *body;
    char status_xml[768];
    const char *state;
    int n;

    n = read_http_request(fd, req, sizeof(req), &body);
    if (n <= 0) {
        close(fd);
        return;
    }
    method[0] = path[0] = '\0';
    sscanf(req, "%15s %511s", method, path);
    /* Strip query string if present. */
    {
        char *q = strchr(path, '?');
        if (q)
            *q = '\0';
    }

    escl_log("%s %s", method, path);

    if (!strcmp(method, "GET") &&
        (!strcmp(path, "/eSCL/ScannerCapabilities") || !strcmp(path, "/ScannerCapabilities"))) {
        if (!g.caps_xml[0])
            rebuild_caps_xml();
        http_reply(fd, 200, "OK", "text/xml", g.caps_xml, strlen(g.caps_xml), NULL);
    } else if (!strcmp(method, "GET") &&
               (!strcmp(path, "/eSCL/ScannerStatus") || !strcmp(path, "/ScannerStatus"))) {
        pthread_mutex_lock(&g.mu);
        state = g.busy ? "Processing" : "Idle";
        pthread_mutex_unlock(&g.mu);
        snprintf(status_xml, sizeof(status_xml),
                 "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                 "<scan:ScannerStatus "
                 "xmlns:scan=\"http://schemas.hp.com/imaging/escl/2011/05/03\" "
                 "xmlns:pwg=\"http://www.pwg.org/schemas/2010/12/sm\">"
                 "<pwg:Version>2.63</pwg:Version>"
                 "<pwg:State>%s</pwg:State>"
                 "<scan:Jobs></scan:Jobs>"
                 "</scan:ScannerStatus>",
                 state);
        http_reply(fd, 200, "OK", "text/xml", status_xml, strlen(status_xml), NULL);
    } else if (!strcmp(method, "POST") &&
               (!strcmp(path, "/eSCL/ScanJobs") || !strcmp(path, "/ScanJobs"))) {
        handle_post_jobs(fd, body);
    } else if (!strcmp(method, "GET") && strstr(path, "/NextDocument")) {
        handle_next_document(fd);
    } else if (!strcmp(method, "DELETE") && strstr(path, "/ScanJobs/")) {
        http_reply(fd, 200, "OK", "text/plain", "ok", 2, NULL);
    } else {
        escl_log("404 %s %s", method, path);
        http_reply(fd, 404, "Not Found", "text/plain", "not found", 9, NULL);
    }
    close(fd);
}

static void *accept_loop(void *arg)
{
    (void)arg;
    while (1) {
        int cfd = accept(g.listen_fd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            escl_log("accept: %s", strerror(errno));
            continue;
        }
        handle_client(cfd);
    }
    return NULL;
}

int escl_start(unsigned port)
{
    struct sockaddr_in6 addr6;
    struct sockaddr_in addr4;
    int yes = 1;
    int v6only = 0;
    pthread_t thr;
    int use_v6 = 1;

    static int once;
    if (!once) {
        pthread_mutex_init(&g.mu, NULL);
        once = 1;
    }

    if (!g.make_and_model[0])
        escl_set_make_and_model(NULL);
    rebuild_caps_xml();

    g.port = port;
    g.listen_fd = socket(AF_INET6, SOCK_STREAM, 0);
    if (g.listen_fd < 0) {
        use_v6 = 0;
        g.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (g.listen_fd < 0)
            return -1;
    }

    setsockopt(g.listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    if (use_v6) {
        /* Dual-stack: accept IPv4-mapped and native IPv6 (fixes NAPS2 → ::1). */
        setsockopt(g.listen_fd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only));
        memset(&addr6, 0, sizeof(addr6));
        addr6.sin6_family = AF_INET6;
        addr6.sin6_addr = in6addr_any;
        addr6.sin6_port = htons((uint16_t)port);
        if (bind(g.listen_fd, (struct sockaddr *)&addr6, sizeof(addr6)) < 0) {
            close(g.listen_fd);
            use_v6 = 0;
            g.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
            if (g.listen_fd < 0)
                return -1;
            setsockopt(g.listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        }
    }
    if (!use_v6) {
        memset(&addr4, 0, sizeof(addr4));
        addr4.sin_family = AF_INET;
        addr4.sin_addr.s_addr = htonl(INADDR_ANY);
        addr4.sin_port = htons((uint16_t)port);
        if (bind(g.listen_fd, (struct sockaddr *)&addr4, sizeof(addr4)) < 0)
            return -1;
    }
    if (listen(g.listen_fd, 16) < 0)
        return -1;
    if (pthread_create(&thr, NULL, accept_loop, NULL) != 0)
        return -1;
    pthread_detach(thr);
    escl_log("listening on %s :%u model=\"%s\"", use_v6 ? "IPv6+IPv4" : "IPv4", port,
             g.make_and_model);
    return 0;
}
