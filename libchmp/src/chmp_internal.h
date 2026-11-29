#ifndef CHMP_INTERNAL_H
#define CHMP_INTERNAL_H

#include "chmp.h"

#include <curl/curl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHMP_ENDPOINT "/canon/ij/command2/port3"
#define CHMP_VERSION_HDR "X-CHMP-Version: 1.0"

struct chmp_buf {
    uint8_t *data;
    size_t len;
    size_t cap;
};

struct chmp_client {
    char *host;
    char *base_url; /* http://host/canon/ij/command2/port3 */
    CURL *curl;
    double timeout_sec;
    int verbose;
    char errbuf[512];
};

void chmp_vlog(chmp_client *c, const char *fmt, ...);
void chmp_set_error(chmp_client *c, const char *fmt, ...);

int chmp_buf_init(struct chmp_buf *b);
void chmp_buf_free(struct chmp_buf *b);
int chmp_buf_append(struct chmp_buf *b, const void *data, size_t n);
void chmp_buf_clear(struct chmp_buf *b);

/* HTTP exchange: POST body then GET; response body in out. */
chmp_status chmp_exchange(chmp_client *c, const uint8_t *body, size_t body_len,
                          struct chmp_buf *out, const char *label);

/* Protocol helpers */
uint8_t *chmp_build_command(uint16_t code, uint16_t flags,
                            const uint8_t *params, size_t params_len,
                            int tail /* -1 => use params_len */,
                            size_t *out_len);
uint8_t *chmp_build_scan_params(int dpi, const chmp_region *region, int gray,
                                size_t *out_len);

const uint8_t *chmp_xml_mode_shift(const char *job_id, size_t *out_len);
const uint8_t *chmp_xml_start_job(size_t *out_len);
const uint8_t *chmp_xml_end_job(size_t *out_len);

const uint8_t *chmp_cmd_capability(size_t *out_len);
const uint8_t *chmp_cmd_start_session(uint16_t flags, size_t *out_len);
const uint8_t *chmp_cmd_wait_status(size_t *out_len);
const uint8_t *chmp_cmd_status3(size_t *out_len);
const uint8_t *chmp_cmd_get_dimensions(size_t *out_len);
const uint8_t *chmp_cmd_read_image(size_t *out_len);
const uint8_t *chmp_cmd_finish(size_t *out_len);
const uint8_t *chmp_cmd_abort_session(size_t *out_len);
const uint8_t *chmp_cmd_scan_start(size_t *out_len);

chmp_status chmp_require_ok(chmp_client *c, const uint8_t *resp, size_t len,
                            const char *label);
chmp_status chmp_xml_ok(chmp_client *c, const uint8_t *resp, size_t len,
                        const char *label);
chmp_status chmp_parse_image_block(chmp_client *c, const uint8_t *resp, size_t len,
                                   int *end, const uint8_t **data, size_t *data_len);

#endif /* CHMP_INTERNAL_H */
