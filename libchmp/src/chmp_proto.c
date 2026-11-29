#include "chmp_internal.h"

static void checksum_params(uint8_t *params, size_t len)
{
    size_t i;
    unsigned sum = 0;
    if (len == 0)
        return;
    for (i = 0; i + 1 < len; i++)
        sum += params[i];
    params[len - 1] = (uint8_t)((-sum) & 0xFF);
}

uint8_t *chmp_build_command(uint16_t code, uint16_t flags,
                            const uint8_t *params, size_t params_len,
                            int tail, size_t *out_len)
{
    uint8_t *buf;
    uint8_t *params_copy = NULL;
    size_t total;
    uint16_t value;

    if (params && params_len) {
        params_copy = (uint8_t *)malloc(params_len);
        if (!params_copy)
            return NULL;
        memcpy(params_copy, params, params_len);
        checksum_params(params_copy, params_len);
        params = params_copy;
    }

    total = 16 + (params ? params_len : 0);
    buf = (uint8_t *)calloc(1, total);
    if (!buf) {
        free(params_copy);
        return NULL;
    }

    buf[0] = (uint8_t)(code >> 8);
    buf[1] = (uint8_t)(code & 0xFF);
    buf[2] = (uint8_t)(flags >> 8);
    buf[3] = (uint8_t)(flags & 0xFF);
    value = (uint16_t)(tail < 0 ? (params ? params_len : 0) : tail);
    buf[14] = (uint8_t)(value >> 8);
    buf[15] = (uint8_t)(value & 0xFF);
    if (params && params_len)
        memcpy(buf + 16, params, params_len);

    free(params_copy);
    if (out_len)
        *out_len = total;
    return buf;
}

/* Canonical Windows A4 / Auto ScanParam3 blobs at 300 DPI color. */
static const uint8_t WINDOWS_A4_SCANPARAM3_300[] = {
    0xd8, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x38,
    0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x81, 0x2c, 0x81, 0x2c, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xb0, 0x00, 0x00, 0x0d, 0xb3, 0x08, 0x18, 0x00, 0x01,
    0xff, 0x82, 0x00, 0x02, 0x01, 0x00, 0x31, 0x38, 0x30, 0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb3
};

static const uint8_t WINDOWS_AUTO_SCANPARAM3_300[] = {
    0xd8, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x38,
    0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x81, 0x2c, 0x81, 0x2c, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xf8, 0x00, 0x00, 0x0d, 0xbc, 0x08, 0x18, 0x00, 0x02,
    0xff, 0x82, 0x00, 0x02, 0x01, 0x00, 0x31, 0x38, 0x30, 0x36, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5e
};

static void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFF);
}

uint8_t *chmp_build_scan_params(int dpi, const chmp_region *region, int gray,
                                size_t *out_len)
{
    uint8_t data[0x38];

    if (!region)
        return NULL;

    if (dpi == 300 && !gray && region->x == 0 && region->y == 0 &&
        region->width == 2480 && region->height == 3507 && !region->auto_mode) {
        uint8_t *copy = (uint8_t *)malloc(sizeof(WINDOWS_A4_SCANPARAM3_300));
        if (!copy)
            return NULL;
        memcpy(copy, WINDOWS_A4_SCANPARAM3_300, sizeof(WINDOWS_A4_SCANPARAM3_300));
        if (out_len)
            *out_len = sizeof(WINDOWS_A4_SCANPARAM3_300);
        return copy;
    }

    if (dpi == 300 && !gray && region->x == 0 && region->y == 0 &&
        region->width == 2552 && region->height == 3516 && region->auto_mode) {
        uint8_t *copy = (uint8_t *)malloc(sizeof(WINDOWS_AUTO_SCANPARAM3_300));
        if (!copy)
            return NULL;
        memcpy(copy, WINDOWS_AUTO_SCANPARAM3_300, sizeof(WINDOWS_AUTO_SCANPARAM3_300));
        if (out_len)
            *out_len = sizeof(WINDOWS_AUTO_SCANPARAM3_300);
        return copy;
    }

    memset(data, 0, sizeof(data));
    data[0x00] = 0x01;
    data[0x01] = 0x01;
    data[0x02] = 0x01;
    put_be16(data + 0x08, (uint16_t)(dpi | 0x8000));
    put_be16(data + 0x0A, (uint16_t)(dpi | 0x8000));
    put_be32(data + 0x0C, (uint32_t)region->x);
    put_be32(data + 0x10, (uint32_t)region->y);
    put_be32(data + 0x14, (uint32_t)region->width);
    put_be32(data + 0x18, (uint32_t)region->height);
    if (gray) {
        data[0x1C] = 0x04;
        data[0x1D] = 8;
    } else {
        data[0x1C] = 0x08;
        data[0x1D] = 24;
    }
    data[0x1F] = region->auto_mode ? 0x02 : 0x01;
    data[0x20] = 0xFF;
    data[0x21] = 0x82; /* JPEG */
    data[0x23] = 0x02;
    data[0x24] = 0x01;
    memcpy(data + 0x26, "1806", 4);
    data[0x2A] = region->auto_mode ? 0x03 : 0x00;
    data[0x30] = 0x03;

    return chmp_build_command(0xD820, 0, data, sizeof(data), -1, out_len);
}

void chmp_region_paper_a4(chmp_region *r, int dpi)
{
    /* Match Python: int(round(w300 * dpi / 300)) */
    r->width = (int)(2480.0 * dpi / 300.0 + 0.5);
    r->height = (int)(3507.0 * dpi / 300.0 + 0.5);
    r->x = 0;
    r->y = 0;
    r->auto_mode = 0;
}

void chmp_region_paper_auto(chmp_region *r, int dpi)
{
    r->width = (int)(2552.0 * dpi / 300.0 + 0.5);
    r->height = (int)(3516.0 * dpi / 300.0 + 0.5);
    if (dpi == 300) {
        r->width = 2552;
        r->height = 3516;
    }
    r->x = 0;
    r->y = 0;
    r->auto_mode = 1;
}

void chmp_region_from_mm(chmp_region *r, int dpi,
                         double width_mm, double height_mm,
                         double x_mm, double y_mm)
{
    /* Python uses int() truncate for mm_to_px */
    r->width = (int)(width_mm / 25.4 * dpi);
    r->height = (int)(height_mm / 25.4 * dpi);
    r->x = (int)(x_mm / 25.4 * dpi);
    r->y = (int)(y_mm / 25.4 * dpi);
    r->auto_mode = 0;
}

/* Static XML command blobs */
static const char XML_MODE_SHIFT_BLANK[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\" ?>"
    "<cmd xmlns:ivec=\"http://www.canon.com/ns/cmd/2008/07/common/\" "
    "xmlns:vcn=\"http://www.canon.com/ns/cmd/2008/07/canon/\">"
    "<ivec:contents>"
    "<ivec:operation>VendorCmd</ivec:operation>"
    "<ivec:param_set servicetype=\"scan\">"
    "<ivec:jobID> </ivec:jobID>"
    "<vcn:ijoperation>ModeShift</vcn:ijoperation>"
    "<vcn:ijmode>1</vcn:ijmode>"
    "</ivec:param_set>"
    "</ivec:contents>"
    "</cmd>";

static const char XML_MODE_SHIFT_JOB[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\" ?>"
    "<cmd xmlns:ivec=\"http://www.canon.com/ns/cmd/2008/07/common/\" "
    "xmlns:vcn=\"http://www.canon.com/ns/cmd/2008/07/canon/\">"
    "<ivec:contents>"
    "<ivec:operation>VendorCmd</ivec:operation>"
    "<ivec:param_set servicetype=\"scan\">"
    "<ivec:jobID>00000001</ivec:jobID>"
    "<vcn:ijoperation>ModeShift</vcn:ijoperation>"
    "<vcn:ijmode>1</vcn:ijmode>"
    "</ivec:param_set>"
    "</ivec:contents>"
    "</cmd>";

static const char XML_START_JOB[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\" ?>"
    "<cmd xmlns:ivec=\"http://www.canon.com/ns/cmd/2008/07/common/\">"
    "<ivec:contents>"
    "<ivec:operation>StartJob</ivec:operation>"
    "<ivec:param_set servicetype=\"scan\">"
    "<ivec:jobID>00000001</ivec:jobID>"
    "<ivec:bidi>1</ivec:bidi>"
    "</ivec:param_set>"
    "</ivec:contents>"
    "</cmd>";

static const char XML_END_JOB[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\" ?>"
    "<cmd xmlns:ivec=\"http://www.canon.com/ns/cmd/2008/07/common/\">"
    "<ivec:contents>"
    "<ivec:operation>EndJob</ivec:operation>"
    "<ivec:param_set servicetype=\"scan\">"
    "<ivec:jobID>00000001</ivec:jobID>"
    "</ivec:param_set>"
    "</ivec:contents>"
    "</cmd>";

const uint8_t *chmp_xml_mode_shift(const char *job_id, size_t *out_len)
{
    const char *s = (job_id && job_id[0] == '0') ? XML_MODE_SHIFT_JOB : XML_MODE_SHIFT_BLANK;
    if (out_len)
        *out_len = strlen(s);
    return (const uint8_t *)s;
}

const uint8_t *chmp_xml_start_job(size_t *out_len)
{
    if (out_len)
        *out_len = strlen(XML_START_JOB);
    return (const uint8_t *)XML_START_JOB;
}

const uint8_t *chmp_xml_end_job(size_t *out_len)
{
    if (out_len)
        *out_len = strlen(XML_END_JOB);
    return (const uint8_t *)XML_END_JOB;
}

#define DEF_CMD16(fn, b0,b1,b2,b3,b4,b5,b6,b7,b8,b9,b10,b11,b12,b13,b14,b15) \
    const uint8_t *fn(size_t *out_len) { \
        static const uint8_t bytes[16] = { \
            b0,b1,b2,b3,b4,b5,b6,b7,b8,b9,b10,b11,b12,b13,b14,b15 \
        }; \
        if (out_len) *out_len = 16; \
        return bytes; \
    }

DEF_CMD16(chmp_cmd_capability,
          0xf3,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x10)
DEF_CMD16(chmp_cmd_wait_status,
          0xed,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08)
DEF_CMD16(chmp_cmd_status3,
          0xda,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08)
DEF_CMD16(chmp_cmd_get_dimensions,
          0xdc,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08)
DEF_CMD16(chmp_cmd_read_image,
          0xd4,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x10,0x00,0x08)
DEF_CMD16(chmp_cmd_finish,
          0xe1,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x00)
DEF_CMD16(chmp_cmd_abort_session,
          0xef,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00)
DEF_CMD16(chmp_cmd_scan_start,
          0xd9,0x20,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00)

const uint8_t *chmp_cmd_start_session(uint16_t flags, size_t *out_len)
{
    /* Built dynamically — stored in TLS-ish static for PoC (single-threaded). */
    static uint8_t buf[16];
    memset(buf, 0, sizeof(buf));
    buf[0] = 0xdb;
    buf[1] = 0x20;
    buf[2] = (uint8_t)(flags >> 8);
    buf[3] = (uint8_t)(flags & 0xFF);
    if (out_len)
        *out_len = 16;
    return buf;
}

chmp_status chmp_require_ok(chmp_client *c, const uint8_t *resp, size_t len,
                            const char *label)
{
    uint16_t code;
    if (len < 2) {
        chmp_set_error(c, "%s: short response", label);
        return CHMP_ERR_PROTO;
    }
    code = (uint16_t)((resp[0] << 8) | resp[1]);
    if (code != 0x0606) {
        chmp_set_error(c, "%s failed: code=0x%04x", label, code);
        return CHMP_ERR_PROTO;
    }
    return CHMP_OK;
}

chmp_status chmp_xml_ok(chmp_client *c, const uint8_t *resp, size_t len,
                        const char *label)
{
    size_t i;
    int found = 0;
    if (resp) {
        for (i = 0; i + 1 < len; i++) {
            if (resp[i] == 'O' && resp[i + 1] == 'K') {
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        chmp_set_error(c, "%s rejected", label);
        return CHMP_ERR_PROTO;
    }
    return CHMP_OK;
}

chmp_status chmp_parse_image_block(chmp_client *c, const uint8_t *resp, size_t len,
                                   int *end, const uint8_t **data, size_t *data_len)
{
    uint32_t n;
    chmp_status st = chmp_require_ok(c, resp, len, "ReadImage");
    if (st != CHMP_OK)
        return st;
    if (len < 16) {
        chmp_set_error(c, "short image response");
        return CHMP_ERR_PROTO;
    }
    *end = (resp[8] & 0x20) != 0;
    n = ((uint32_t)resp[12] << 24) | ((uint32_t)resp[13] << 16) |
        ((uint32_t)resp[14] << 8) | (uint32_t)resp[15];
    if (16 + n <= len) {
        *data = resp + 16;
        *data_len = n;
    } else {
        *data = resp + 16;
        *data_len = len > 16 ? len - 16 : 0;
    }
    return CHMP_OK;
}
