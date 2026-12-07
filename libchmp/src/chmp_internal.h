#ifndef CHMP_INTERNAL_H
#define CHMP_INTERNAL_H

#include "chmp.h"

#include <curl/curl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHMP_ENDPOINT "/canon/ij/command2/port3"
#define CHMP_STATUS_ENDPOINT "/canon/ij/command2/port1"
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

/* path is an absolute URL path, e.g. CHMP_ENDPOINT. */
chmp_client *chmp_open_path(const char *host, const char *path, double timeout_sec);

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

typedef enum chmp_word {
    CHMP_WORD_OK = 0,    /* 0x0606 */
    CHMP_WORD_BUSY,      /* 0x1414 — retry */
    CHMP_WORD_NAK,       /* 0x1515 — version or framing rejected */
    CHMP_WORD_SHORT,
    CHMP_WORD_OTHER
} chmp_word;

typedef enum chmp_step {
    CHMP_STEP_CONTINUE = 0, /* busy, or Status3 not ready yet */
    CHMP_STEP_READY,        /* Status3 byte[8] == 0x03 */
    CHMP_STEP_DATA,         /* ReadImage OK; parse the block */
    CHMP_STEP_ABORT
} chmp_step;

chmp_word chmp_classify_reply(const uint8_t *resp, size_t len, uint16_t *code_out);
void chmp_format_reply_error(char *err, size_t errlen, const char *label,
                             chmp_word word, uint16_t code);
chmp_step chmp_status3_step(const uint8_t *resp, size_t len,
                            char *err, size_t errlen);
chmp_step chmp_read_image_step(const uint8_t *resp, size_t len,
                               char *err, size_t errlen);
const char *chmp_progress_name(uint8_t progress);

/* 1 if a 16- or 24-byte reply sums to 0x0c, 0 on mismatch, -1 otherwise. */
int chmp_reply_checksum_ok(const uint8_t *resp, size_t len);
/* Capability byte 18, or -1 if the body is shorter. */
int chmp_capability_mark(const uint8_t *resp, size_t len);
/* GetDimensions bytes 10–11, or -1 if the body is shorter. */
int chmp_dimension_lines(const uint8_t *resp, size_t len);
int chmp_abort_session_closed(const uint8_t *resp, size_t len);

void chmp_log_reply_checksum(chmp_client *c, const uint8_t *resp, size_t len,
                             const char *label);
void chmp_log_capability(chmp_client *c, const uint8_t *resp, size_t len,
                         const char *label);
void chmp_log_dimensions(chmp_client *c, const uint8_t *resp, size_t len,
                         int requested_height);
void chmp_log_abort(chmp_client *c, const uint8_t *resp, size_t len);

chmp_status chmp_require_ok(chmp_client *c, const uint8_t *resp, size_t len,
                            const char *label);
chmp_status chmp_xml_ok(chmp_client *c, const uint8_t *resp, size_t len,
                        const char *label);
chmp_status chmp_parse_image_block(chmp_client *c, const uint8_t *resp, size_t len,
                                   int *end, const uint8_t **data, size_t *data_len);

/* Fill the device or print fields of st from a GetStatus XML body. */
void chmp_status_apply_device(const uint8_t *xml, size_t len, chmp_printer_status *st);
void chmp_status_apply_print(const uint8_t *xml, size_t len, chmp_printer_status *st);

#endif /* CHMP_INTERNAL_H */
