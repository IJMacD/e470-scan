#ifndef CHMP_H
#define CHMP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum chmp_status {
    CHMP_OK = 0,
    CHMP_ERR_PARAM = 1,
    CHMP_ERR_NOMEM = 2,
    CHMP_ERR_IO = 3,
    CHMP_ERR_HTTP = 4,
    CHMP_ERR_PROTO = 5,
    CHMP_ERR_TIMEOUT = 6
} chmp_status;

typedef struct chmp_region {
    int width;
    int height;
    int x;
    int y;
    int auto_mode; /* non-zero => firmware Auto crop */
} chmp_region;

typedef struct chmp_client chmp_client;

/* Open a keep-alive HTTP session to the printer (port 80). timeout_sec applies
 * to connect and transfers. */
chmp_client *chmp_open(const char *host, double timeout_sec);
void chmp_close(chmp_client *c);

void chmp_set_verbose(chmp_client *c, int verbose);

const char *chmp_strerror(chmp_status st);
const char *chmp_last_error(const chmp_client *c);

/* Preset helpers (pixel sizes scale with dpi from 300 DPI bases). */
void chmp_region_paper_a4(chmp_region *r, int dpi);
void chmp_region_paper_auto(chmp_region *r, int dpi);
void chmp_region_from_mm(chmp_region *r, int dpi,
                         double width_mm, double height_mm,
                         double x_mm, double y_mm);

/* SNMPv1 model string (public / canon_admin). buf is always NUL-terminated. */
chmp_status chmp_query_model(const char *host, char *buf, size_t buflen);

/* SNMPv1 serial (Canon PSE / serial OID). buf is always NUL-terminated. */
chmp_status chmp_query_serial(const char *host, char *buf, size_t buflen);

#define CHMP_STATUS_IFACES 4

/* One NIC from GetStatus servicetype="device". */
typedef struct chmp_iface {
    char id[32];
    char method[64];
    char hwaddr[32];
} chmp_iface;

/* Printer GetStatus on /canon/ij/command2/port1. Strings are NUL-terminated.
 * print_state is <ivec:status> (often "idle"); empty if the reply omits it. */
typedef struct chmp_printer_status {
    char print_response[32];
    char print_state[64];
    char device_response[32];
    chmp_iface ifaces[CHMP_STATUS_IFACES];
    int n_ifaces;
} chmp_printer_status;

/* Query device and print status. Does not start a scan.
 * On failure, err (if non-NULL) receives a message. */
chmp_status chmp_query_printer_status(const char *host, double timeout_sec,
                                      int verbose, chmp_printer_status *out,
                                      char *err, size_t errlen);

/* Run a JPEG scan. On success *out_jpeg is malloc'd; caller must free(). */
chmp_status chmp_scan_jpeg(chmp_client *c,
                           const chmp_region *region,
                           int dpi,
                           int gray,
                           uint8_t **out_jpeg,
                           size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* CHMP_H */
