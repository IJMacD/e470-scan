#include "chmp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static void usage(const char *argv0)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --host HOST       scanner IP (required)\n"
            "  --out PATH        JPEG file as given, or a directory for a dated file\n"
            "  --name PREFIX     prefix of a dated file (default scan)\n"
            "  --dpi 75|150|300|600  (default 300)\n"
            "  --gray            grayscale\n"
            "  --paper a4|auto   preset (default a4)\n"
            "  --mm WxH          size in mm, e.g. 210x297\n"
            "  --px WxH          size in pixels at --dpi\n"
            "  --x MM --y MM     offsets in mm\n"
            "  --x-px N --y-px N offsets in pixels\n"
            "  --timeout SEC     (default 30)\n"
            "  --status          print device and print status, then exit\n"
            "  -v, --verbose\n"
            "  -h, --help\n",
            argv0);
}

static int parse_wxh(const char *s, double *w, double *h)
{
    char *end = NULL;
    *w = strtod(s, &end);
    if (!end || (*end != 'x' && *end != 'X' && *end != ',' && *end != (char)0xC3))
        return -1;
    /* handle ASCII x/, or skip UTF-8 × (C3 97) */
    if ((unsigned char)end[0] == 0xC3 && (unsigned char)end[1] == 0x97)
        end += 2;
    else
        end += 1;
    *h = strtod(end, &end);
    if (*w <= 0 || *h <= 0)
        return -1;
    return 0;
}

static int is_jpeg_file(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *dot = strrchr(path, '.');

    if (!dot || (slash && dot < slash))
        return 0;
    return strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0;
}

/* A .jpg/--jpeg --out path is used unchanged. Otherwise a dated file is
 * generated, in the working directory or under --out when that is a directory.
 * --name replaces the "scan" prefix of that generated name. */
static int build_out_path(const char *out_arg, const char *name,
                          char *buf, size_t buflen)
{
    time_t now = time(NULL);
    struct tm tm;
    char stamp[32];
    const char *prefix = (name && name[0]) ? name : "scan";

    localtime_r(&now, &tm);
    strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);

    if (out_arg && out_arg[0] && is_jpeg_file(out_arg)) {
        if (name && name[0]) {
            fprintf(stderr, "--name applies to a generated filename; "
                            "--out already names a JPEG\n");
            return -1;
        }
        snprintf(buf, buflen, "%s", out_arg);
        return 0;
    }
    if (!out_arg || !out_arg[0]) {
        snprintf(buf, buflen, "%s_%s.jpg", prefix, stamp);
        return 0;
    }
    if (out_arg[strlen(out_arg) - 1] == '/')
        snprintf(buf, buflen, "%s%s_%s.jpg", out_arg, prefix, stamp);
    else
        snprintf(buf, buflen, "%s/%s_%s.jpg", out_arg, prefix, stamp);
    return 0;
}

int main(int argc, char **argv)
{
    const char *host = NULL;
    const char *out_arg = NULL;
    const char *name = NULL;
    const char *paper = "a4";
    const char *mm = NULL;
    const char *px = NULL;
    int dpi = 300;
    int gray = 0;
    int verbose = 0;
    int status_only = 0;
    double timeout = 30.0;
    double x_mm = 0, y_mm = 0;
    int have_x_mm = 0, have_y_mm = 0;
    int x_px = 0, y_px = 0;
    int have_x_px = 0, have_y_px = 0;
    int i;
    chmp_region region;
    chmp_client *c = NULL;
    uint8_t *jpeg = NULL;
    size_t jpeg_len = 0;
    chmp_status st;
    char outpath[1024];
    FILE *fp;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--verbose")) {
            verbose = 1;
        } else if (!strcmp(argv[i], "--gray")) {
            gray = 1;
        } else if (!strcmp(argv[i], "--host") && i + 1 < argc) {
            host = argv[++i];
        } else if (!strcmp(argv[i], "--out") && i + 1 < argc) {
            out_arg = argv[++i];
        } else if (!strcmp(argv[i], "--name") && i + 1 < argc) {
            name = argv[++i];
        } else if (!strcmp(argv[i], "--dpi") && i + 1 < argc) {
            dpi = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--paper") && i + 1 < argc) {
            paper = argv[++i];
        } else if (!strcmp(argv[i], "--mm") && i + 1 < argc) {
            mm = argv[++i];
        } else if (!strcmp(argv[i], "--px") && i + 1 < argc) {
            px = argv[++i];
        } else if (!strcmp(argv[i], "--x") && i + 1 < argc) {
            x_mm = atof(argv[++i]);
            have_x_mm = 1;
        } else if (!strcmp(argv[i], "--y") && i + 1 < argc) {
            y_mm = atof(argv[++i]);
            have_y_mm = 1;
        } else if (!strcmp(argv[i], "--x-px") && i + 1 < argc) {
            x_px = atoi(argv[++i]);
            have_x_px = 1;
        } else if (!strcmp(argv[i], "--y-px") && i + 1 < argc) {
            y_px = atoi(argv[++i]);
            have_y_px = 1;
        } else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) {
            timeout = atof(argv[++i]);
        } else if (!strcmp(argv[i], "--status")) {
            status_only = 1;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    if (!host || !host[0]) {
        fprintf(stderr, "ERROR: --host is required\n");
        usage(argv[0]);
        return 2;
    }
    if (name && (!name[0] || strchr(name, '/') || strchr(name, '\\'))) {
        fprintf(stderr, "--name must be a filename prefix\n");
        return 2;
    }

    if (status_only) {
        chmp_printer_status info;
        char err[512];
        int n;

        st = chmp_query_printer_status(host, timeout, verbose, &info, err, sizeof(err));
        if (st != CHMP_OK) {
            fprintf(stderr, "ERROR: %s%s%s\n", chmp_strerror(st),
                    err[0] ? ": " : "", err);
            return 1;
        }
        printf("print: %s\n", info.print_state[0] ? info.print_state : "(none)");
        if (info.print_response[0])
            printf("print response: %s\n", info.print_response);
        if (info.device_response[0])
            printf("device: %s\n", info.device_response);
        for (n = 0; n < info.n_ifaces; n++) {
            printf("interface %s %s %s\n",
                   info.ifaces[n].id,
                   info.ifaces[n].method,
                   info.ifaces[n].hwaddr);
        }
        return 0;
    }

    if (mm && px) {
        fprintf(stderr, "use only one of --mm or --px\n");
        return 2;
    }
    if (have_x_mm && have_x_px) {
        fprintf(stderr, "use only one of --x and --x-px\n");
        return 2;
    }
    if (have_y_mm && have_y_px) {
        fprintf(stderr, "use only one of --y and --y-px\n");
        return 2;
    }

    memset(&region, 0, sizeof(region));
    if (mm) {
        double w, h;
        if (parse_wxh(mm, &w, &h) != 0) {
            fprintf(stderr, "invalid --mm\n");
            return 2;
        }
        chmp_region_from_mm(&region, dpi, w, h,
                            have_x_mm ? x_mm : 0.0,
                            have_y_mm ? y_mm : 0.0);
        if (have_x_px)
            region.x = x_px;
        if (have_y_px)
            region.y = y_px;
    } else if (px) {
        double w, h;
        if (parse_wxh(px, &w, &h) != 0) {
            fprintf(stderr, "invalid --px\n");
            return 2;
        }
        region.width = (int)(w + 0.5);
        region.height = (int)(h + 0.5);
        region.x = have_x_px ? x_px : (have_x_mm ? (int)(x_mm / 25.4 * dpi) : 0);
        region.y = have_y_px ? y_px : (have_y_mm ? (int)(y_mm / 25.4 * dpi) : 0);
    } else if (!strcmp(paper, "auto")) {
        chmp_region_paper_auto(&region, dpi);
    } else if (!strcmp(paper, "a4")) {
        chmp_region_paper_a4(&region, dpi);
        if (have_x_mm || have_y_mm || have_x_px || have_y_px) {
            region.x = have_x_px ? x_px : (have_x_mm ? (int)(x_mm / 25.4 * dpi) : 0);
            region.y = have_y_px ? y_px : (have_y_mm ? (int)(y_mm / 25.4 * dpi) : 0);
        }
    } else {
        fprintf(stderr, "unknown --paper %s\n", paper);
        return 2;
    }

    if (build_out_path(out_arg, name, outpath, sizeof(outpath)) != 0)
        return 2;

    printf("Connecting to %s…\n", host);
    printf("Scanning %dx%d @ %d DPI%s…\n", region.width, region.height, dpi,
           gray ? " gray" : "");

    c = chmp_open(host, timeout);
    if (!c) {
        fprintf(stderr, "ERROR: chmp_open failed\n");
        return 1;
    }
    chmp_set_verbose(c, verbose);

    st = chmp_scan_jpeg(c, &region, dpi, gray, &jpeg, &jpeg_len);
    if (st != CHMP_OK) {
        fprintf(stderr, "ERROR: %s (%s)\n", chmp_strerror(st), chmp_last_error(c));
        chmp_close(c);
        return 1;
    }
    chmp_close(c);

    fp = fopen(outpath, "wb");
    if (!fp) {
        perror(outpath);
        free(jpeg);
        return 1;
    }
    if (fwrite(jpeg, 1, jpeg_len, fp) != jpeg_len) {
        perror("fwrite");
        fclose(fp);
        free(jpeg);
        return 1;
    }
    fclose(fp);
    free(jpeg);
    printf("Saved %zu bytes → %s\n", jpeg_len, outpath);
    return 0;
}
