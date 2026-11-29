/*
 * SANE backend PoC for Canon CHMP-over-HTTP scanners (PIXMA E470 and similar).
 * Device name: chmp:HOST
 */

#include "chmp.h"

#include <sane/sane.h>
#include <sane/saneopts.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

#ifndef PATH_MAX
#define PATH_MAX 1024
#endif

/* dll backend loader looks for sane_<name>_… entry points */
#define sane_init                   sane_chmp_init
#define sane_exit                   sane_chmp_exit
#define sane_get_devices            sane_chmp_get_devices
#define sane_open                   sane_chmp_open
#define sane_close                  sane_chmp_close
#define sane_get_option_descriptor  sane_chmp_get_option_descriptor
#define sane_control_option         sane_chmp_control_option
#define sane_get_parameters          sane_chmp_get_parameters
#define sane_start                  sane_chmp_start
#define sane_read                   sane_chmp_read
#define sane_cancel                 sane_chmp_cancel
#define sane_set_io_mode            sane_chmp_set_io_mode
#define sane_get_select_fd          sane_chmp_get_select_fd

enum {
    OPT_NUM_OPTS = 0,
    OPT_MODE,
    OPT_RESOLUTION,
    OPT_TL_X,
    OPT_TL_Y,
    OPT_BR_X,
    OPT_BR_Y,
    NUM_OPTIONS
};

typedef struct {
    SANE_Option_Descriptor od[NUM_OPTIONS];
    SANE_String_Const mode_list[3];
    SANE_Int res_list[5];
    SANE_Range x_range;
    SANE_Range y_range;

    char host[256];
    int gray;
    int dpi;
    /* geometry in mm */
    SANE_Fixed tl_x, tl_y, br_x, br_y;

    int scanning;
    uint8_t *rgb;
    size_t rgb_len;
    size_t rgb_pos;
    int width;
    int height;
    int channels;
} ChmpDevice;

static SANE_Auth_Callback auth_cb;
static SANE_Device **dev_list;
static int n_devices;
static char conf_hosts[16][256];
static int n_conf_hosts;

static void load_conf(void)
{
    const char *dirs[] = { NULL, NULL, "/usr/local/etc/sane.d", "/etc/sane.d" };
    char path[PATH_MAX];
    char *env;
    FILE *fp;
    int i;

    n_conf_hosts = 0;
    env = getenv("SANE_CONFIG_DIR");
    dirs[0] = env;
    dirs[1] = ".";

    for (i = 0; i < 4 && n_conf_hosts == 0; i++) {
        if (!dirs[i])
            continue;
        snprintf(path, sizeof(path), "%s/chmp.conf", dirs[i]);
        fp = fopen(path, "r");
        if (!fp)
            continue;
        while (n_conf_hosts < 16 && fgets(conf_hosts[n_conf_hosts], sizeof(conf_hosts[0]), fp)) {
            char *s = conf_hosts[n_conf_hosts];
            char *p = strchr(s, '#');
            if (p)
                *p = '\0';
            while (*s == ' ' || *s == '\t')
                s++;
            p = s + strlen(s);
            while (p > s && (p[-1] == '\n' || p[-1] == '\r' || p[-1] == ' '))
                *--p = '\0';
            if (!strncmp(s, "host", 4) && (s[4] == ' ' || s[4] == '=' || s[4] == '\t')) {
                s += 4;
                while (*s == ' ' || *s == '\t' || *s == '=')
                    s++;
                if (*s) {
                    memmove(conf_hosts[n_conf_hosts], s, strlen(s) + 1);
                    n_conf_hosts++;
                }
            } else if (s[0] && s[0] != '#') {
                /* bare IP */
                memmove(conf_hosts[n_conf_hosts], s, strlen(s) + 1);
                n_conf_hosts++;
            }
        }
        fclose(fp);
    }
}

static SANE_Status decode_jpeg_to_rgb(const uint8_t *jpeg, size_t jpeg_len,
                                      uint8_t **out_rgb, int *w, int *h, int *ch)
{
    struct jpeg_decompress_struct cinfo;
    struct jpeg_error_mgr jerr;
    JSAMPARRAY rows;
    int row_stride;
    uint8_t *buf;
    int y;

    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *)jpeg, (unsigned long)jpeg_len);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return SANE_STATUS_IO_ERROR;
    }
    jpeg_start_decompress(&cinfo);
    *w = (int)cinfo.output_width;
    *h = (int)cinfo.output_height;
    *ch = (int)cinfo.output_components;
    row_stride = (*w) * (*ch);
    buf = (uint8_t *)malloc((size_t)row_stride * (size_t)(*h));
    if (!buf) {
        jpeg_destroy_decompress(&cinfo);
        return SANE_STATUS_NO_MEM;
    }
    rows = (*cinfo.mem->alloc_sarray)((j_common_ptr)&cinfo, JPOOL_IMAGE, row_stride, 1);
    y = 0;
    while (cinfo.output_scanline < cinfo.output_height) {
        jpeg_read_scanlines(&cinfo, rows, 1);
        memcpy(buf + (size_t)y * (size_t)row_stride, rows[0], (size_t)row_stride);
        y++;
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    *out_rgb = buf;
    return SANE_STATUS_GOOD;
}

static void init_options(ChmpDevice *dev)
{
    SANE_Option_Descriptor *od = dev->od;

    memset(od, 0, sizeof(dev->od));

    od[OPT_NUM_OPTS].name = SANE_NAME_NUM_OPTIONS;
    od[OPT_NUM_OPTS].title = SANE_TITLE_NUM_OPTIONS;
    od[OPT_NUM_OPTS].desc = SANE_DESC_NUM_OPTIONS;
    od[OPT_NUM_OPTS].type = SANE_TYPE_INT;
    od[OPT_NUM_OPTS].unit = SANE_UNIT_NONE;
    od[OPT_NUM_OPTS].size = sizeof(SANE_Word);
    od[OPT_NUM_OPTS].cap = SANE_CAP_SOFT_DETECT;
    od[OPT_NUM_OPTS].constraint_type = SANE_CONSTRAINT_NONE;

    dev->mode_list[0] = SANE_VALUE_SCAN_MODE_COLOR;
    dev->mode_list[1] = SANE_VALUE_SCAN_MODE_GRAY;
    dev->mode_list[2] = NULL;
    od[OPT_MODE].name = SANE_NAME_SCAN_MODE;
    od[OPT_MODE].title = SANE_TITLE_SCAN_MODE;
    od[OPT_MODE].desc = SANE_DESC_SCAN_MODE;
    od[OPT_MODE].type = SANE_TYPE_STRING;
    od[OPT_MODE].size = 32;
    od[OPT_MODE].cap = SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT;
    od[OPT_MODE].constraint_type = SANE_CONSTRAINT_STRING_LIST;
    od[OPT_MODE].constraint.string_list = dev->mode_list;

    dev->res_list[0] = 4;
    dev->res_list[1] = 75;
    dev->res_list[2] = 150;
    dev->res_list[3] = 300;
    dev->res_list[4] = 600;
    od[OPT_RESOLUTION].name = SANE_NAME_SCAN_RESOLUTION;
    od[OPT_RESOLUTION].title = SANE_TITLE_SCAN_RESOLUTION;
    od[OPT_RESOLUTION].desc = SANE_DESC_SCAN_RESOLUTION;
    od[OPT_RESOLUTION].type = SANE_TYPE_INT;
    od[OPT_RESOLUTION].unit = SANE_UNIT_DPI;
    od[OPT_RESOLUTION].size = sizeof(SANE_Word);
    od[OPT_RESOLUTION].cap = SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT;
    od[OPT_RESOLUTION].constraint_type = SANE_CONSTRAINT_WORD_LIST;
    od[OPT_RESOLUTION].constraint.word_list = dev->res_list;

    /* A4 mm extents */
    dev->x_range.min = SANE_FIX(0.0);
    dev->x_range.max = SANE_FIX(210.0);
    dev->x_range.quant = SANE_FIX(0.1);
    dev->y_range.min = SANE_FIX(0.0);
    dev->y_range.max = SANE_FIX(297.0);
    dev->y_range.quant = SANE_FIX(0.1);

    od[OPT_TL_X].name = SANE_NAME_SCAN_TL_X;
    od[OPT_TL_X].title = SANE_TITLE_SCAN_TL_X;
    od[OPT_TL_X].desc = SANE_DESC_SCAN_TL_X;
    od[OPT_TL_X].type = SANE_TYPE_FIXED;
    od[OPT_TL_X].unit = SANE_UNIT_MM;
    od[OPT_TL_X].size = sizeof(SANE_Word);
    od[OPT_TL_X].cap = SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT;
    od[OPT_TL_X].constraint_type = SANE_CONSTRAINT_RANGE;
    od[OPT_TL_X].constraint.range = &dev->x_range;

    od[OPT_TL_Y] = od[OPT_TL_X];
    od[OPT_TL_Y].name = SANE_NAME_SCAN_TL_Y;
    od[OPT_TL_Y].title = SANE_TITLE_SCAN_TL_Y;
    od[OPT_TL_Y].desc = SANE_DESC_SCAN_TL_Y;
    od[OPT_TL_Y].constraint.range = &dev->y_range;

    od[OPT_BR_X] = od[OPT_TL_X];
    od[OPT_BR_X].name = SANE_NAME_SCAN_BR_X;
    od[OPT_BR_X].title = SANE_TITLE_SCAN_BR_X;
    od[OPT_BR_X].desc = SANE_DESC_SCAN_BR_X;

    od[OPT_BR_Y] = od[OPT_TL_Y];
    od[OPT_BR_Y].name = SANE_NAME_SCAN_BR_Y;
    od[OPT_BR_Y].title = SANE_TITLE_SCAN_BR_Y;
    od[OPT_BR_Y].desc = SANE_DESC_SCAN_BR_Y;
}

SANE_Status sane_init(SANE_Int *version_code, SANE_Auth_Callback authorize)
{
    auth_cb = authorize;
    if (version_code)
        *version_code = SANE_VERSION_CODE(1, 0, 0);
    load_conf();
    return SANE_STATUS_GOOD;
}

void sane_exit(void)
{
    int i;
    if (dev_list) {
        for (i = 0; i < n_devices; i++) {
            free((void *)dev_list[i]->name);
            free((void *)dev_list[i]->model);
            free(dev_list[i]);
        }
        free(dev_list);
        dev_list = NULL;
        n_devices = 0;
    }
}

SANE_Status sane_get_devices(const SANE_Device ***device_list, SANE_Bool local_only)
{
    int i;
    (void)local_only;
    sane_exit();
    n_devices = n_conf_hosts;
    dev_list = (SANE_Device **)calloc((size_t)n_devices + 1, sizeof(SANE_Device *));
    if (!dev_list)
        return SANE_STATUS_NO_MEM;
    for (i = 0; i < n_devices; i++) {
        SANE_Device *d = (SANE_Device *)calloc(1, sizeof(SANE_Device));
        if (!d)
            return SANE_STATUS_NO_MEM;
        /* dll layer prefixes "chmp:" — store bare host only */
        {
            char model[128];
            d->name = strdup(conf_hosts[i]);
            d->vendor = "Canon";
            if (chmp_query_model(conf_hosts[i], model, sizeof(model)) == CHMP_OK)
                d->model = strdup(model);
            else
                d->model = strdup("CHMP network scanner");
        }
        d->type = "flatbed scanner";
        dev_list[i] = d;
    }
    *device_list = (const SANE_Device **)dev_list;
    return SANE_STATUS_GOOD;
}

SANE_Status sane_open(SANE_String_Const name, SANE_Handle *handle)
{
    ChmpDevice *dev;
    const char *host;

    if (!name || !name[0])
        return SANE_STATUS_INVAL;
    host = name;
    if (!strncmp(host, "chmp:", 5))
        host += 5;
    if (!host[0])
        return SANE_STATUS_INVAL;

    dev = (ChmpDevice *)calloc(1, sizeof(*dev));
    if (!dev)
        return SANE_STATUS_NO_MEM;
    strncpy(dev->host, host, sizeof(dev->host) - 1);
    dev->dpi = 300;
    dev->gray = 0;
    dev->tl_x = SANE_FIX(0.0);
    dev->tl_y = SANE_FIX(0.0);
    dev->br_x = SANE_FIX(210.0);
    dev->br_y = SANE_FIX(297.0);
    init_options(dev);
    *handle = dev;
    return SANE_STATUS_GOOD;
}

void sane_close(SANE_Handle handle)
{
    ChmpDevice *dev = (ChmpDevice *)handle;
    if (!dev)
        return;
    free(dev->rgb);
    free(dev);
}

const SANE_Option_Descriptor *sane_get_option_descriptor(SANE_Handle handle, SANE_Int option)
{
    ChmpDevice *dev = (ChmpDevice *)handle;
    if (!dev || option < 0 || option >= NUM_OPTIONS)
        return NULL;
    return &dev->od[option];
}

SANE_Status sane_control_option(SANE_Handle handle, SANE_Int option,
                                SANE_Action action, void *value, SANE_Int *info)
{
    ChmpDevice *dev = (ChmpDevice *)handle;
    if (info)
        *info = 0;
    if (!dev)
        return SANE_STATUS_INVAL;

    if (action == SANE_ACTION_GET_VALUE) {
        switch (option) {
        case OPT_NUM_OPTS:
            *(SANE_Word *)value = NUM_OPTIONS;
            return SANE_STATUS_GOOD;
        case OPT_MODE:
            strcpy((char *)value, dev->gray ? SANE_VALUE_SCAN_MODE_GRAY : SANE_VALUE_SCAN_MODE_COLOR);
            return SANE_STATUS_GOOD;
        case OPT_RESOLUTION:
            *(SANE_Word *)value = dev->dpi;
            return SANE_STATUS_GOOD;
        case OPT_TL_X:
            *(SANE_Fixed *)value = dev->tl_x;
            return SANE_STATUS_GOOD;
        case OPT_TL_Y:
            *(SANE_Fixed *)value = dev->tl_y;
            return SANE_STATUS_GOOD;
        case OPT_BR_X:
            *(SANE_Fixed *)value = dev->br_x;
            return SANE_STATUS_GOOD;
        case OPT_BR_Y:
            *(SANE_Fixed *)value = dev->br_y;
            return SANE_STATUS_GOOD;
        default:
            return SANE_STATUS_INVAL;
        }
    }

    if (action == SANE_ACTION_SET_VALUE) {
        if (dev->scanning)
            return SANE_STATUS_DEVICE_BUSY;
        switch (option) {
        case OPT_MODE:
            dev->gray = (strcmp((char *)value, SANE_VALUE_SCAN_MODE_GRAY) == 0);
            if (info)
                *info |= SANE_INFO_RELOAD_PARAMS;
            return SANE_STATUS_GOOD;
        case OPT_RESOLUTION:
            dev->dpi = *(SANE_Word *)value;
            if (info)
                *info |= SANE_INFO_RELOAD_PARAMS;
            return SANE_STATUS_GOOD;
        case OPT_TL_X:
            dev->tl_x = *(SANE_Fixed *)value;
            if (info)
                *info |= SANE_INFO_RELOAD_PARAMS;
            return SANE_STATUS_GOOD;
        case OPT_TL_Y:
            dev->tl_y = *(SANE_Fixed *)value;
            if (info)
                *info |= SANE_INFO_RELOAD_PARAMS;
            return SANE_STATUS_GOOD;
        case OPT_BR_X:
            dev->br_x = *(SANE_Fixed *)value;
            if (info)
                *info |= SANE_INFO_RELOAD_PARAMS;
            return SANE_STATUS_GOOD;
        case OPT_BR_Y:
            dev->br_y = *(SANE_Fixed *)value;
            if (info)
                *info |= SANE_INFO_RELOAD_PARAMS;
            return SANE_STATUS_GOOD;
        default:
            return SANE_STATUS_INVAL;
        }
    }
    return SANE_STATUS_INVAL;
}

SANE_Status sane_get_parameters(SANE_Handle handle, SANE_Parameters *params)
{
    ChmpDevice *dev = (ChmpDevice *)handle;
    double w_mm, h_mm;
    if (!dev || !params)
        return SANE_STATUS_INVAL;

    if (dev->scanning && dev->rgb) {
        params->pixels_per_line = dev->width;
        params->lines = dev->height;
        params->depth = 8;
        params->format = (dev->channels == 1) ? SANE_FRAME_GRAY : SANE_FRAME_RGB;
        params->bytes_per_line = dev->width * dev->channels;
        params->last_frame = SANE_TRUE;
        return SANE_STATUS_GOOD;
    }

    w_mm = SANE_UNFIX(dev->br_x) - SANE_UNFIX(dev->tl_x);
    h_mm = SANE_UNFIX(dev->br_y) - SANE_UNFIX(dev->tl_y);
    if (w_mm <= 0)
        w_mm = 210;
    if (h_mm <= 0)
        h_mm = 297;
    params->pixels_per_line = (SANE_Int)(w_mm / 25.4 * dev->dpi);
    params->lines = (SANE_Int)(h_mm / 25.4 * dev->dpi);
    params->depth = 8;
    params->format = dev->gray ? SANE_FRAME_GRAY : SANE_FRAME_RGB;
    params->bytes_per_line = params->pixels_per_line * (dev->gray ? 1 : 3);
    params->last_frame = SANE_TRUE;
    return SANE_STATUS_GOOD;
}

SANE_Status sane_start(SANE_Handle handle)
{
    ChmpDevice *dev = (ChmpDevice *)handle;
    chmp_client *c;
    chmp_region region;
    uint8_t *jpeg = NULL;
    size_t jpeg_len = 0;
    chmp_status st;
    SANE_Status ss;
    double w_mm, h_mm, x_mm, y_mm;

    if (!dev)
        return SANE_STATUS_INVAL;
    if (dev->scanning)
        return SANE_STATUS_DEVICE_BUSY;

    free(dev->rgb);
    dev->rgb = NULL;
    dev->rgb_len = 0;
    dev->rgb_pos = 0;

    x_mm = SANE_UNFIX(dev->tl_x);
    y_mm = SANE_UNFIX(dev->tl_y);
    w_mm = SANE_UNFIX(dev->br_x) - x_mm;
    h_mm = SANE_UNFIX(dev->br_y) - y_mm;
    if (w_mm < 1)
        w_mm = 210;
    if (h_mm < 1)
        h_mm = 297;

    /* Exact A4 at origin uses canonical Windows blob */
    if (!dev->gray && dev->dpi == 300 && x_mm < 0.05 && y_mm < 0.05 &&
        w_mm > 209.0 && w_mm < 211.0 && h_mm > 296.0 && h_mm < 298.0) {
        chmp_region_paper_a4(&region, 300);
    } else {
        chmp_region_from_mm(&region, dev->dpi, w_mm, h_mm, x_mm, y_mm);
    }

    c = chmp_open(dev->host, 60.0);
    if (!c)
        return SANE_STATUS_IO_ERROR;
    st = chmp_scan_jpeg(c, &region, dev->dpi, dev->gray, &jpeg, &jpeg_len);
    chmp_close(c);
    if (st != CHMP_OK) {
        free(jpeg);
        return SANE_STATUS_IO_ERROR;
    }

    ss = decode_jpeg_to_rgb(jpeg, jpeg_len, &dev->rgb, &dev->width, &dev->height, &dev->channels);
    free(jpeg);
    if (ss != SANE_STATUS_GOOD)
        return ss;

    dev->rgb_len = (size_t)dev->width * (size_t)dev->height * (size_t)dev->channels;
    dev->rgb_pos = 0;
    dev->scanning = 1;
    return SANE_STATUS_GOOD;
}

SANE_Status sane_read(SANE_Handle handle, SANE_Byte *data, SANE_Int max_length, SANE_Int *length)
{
    ChmpDevice *dev = (ChmpDevice *)handle;
    size_t remain, n;
    if (!dev || !length)
        return SANE_STATUS_INVAL;
    *length = 0;
    if (!dev->scanning || !dev->rgb)
        return SANE_STATUS_EOF;
    remain = dev->rgb_len - dev->rgb_pos;
    if (remain == 0) {
        free(dev->rgb);
        dev->rgb = NULL;
        dev->scanning = 0;
        return SANE_STATUS_EOF;
    }
    n = remain;
    if (n > (size_t)max_length)
        n = (size_t)max_length;
    memcpy(data, dev->rgb + dev->rgb_pos, n);
    dev->rgb_pos += n;
    *length = (SANE_Int)n;
    return SANE_STATUS_GOOD;
}

void sane_cancel(SANE_Handle handle)
{
    ChmpDevice *dev = (ChmpDevice *)handle;
    if (!dev)
        return;
    free(dev->rgb);
    dev->rgb = NULL;
    dev->scanning = 0;
    dev->rgb_pos = 0;
    dev->rgb_len = 0;
}

SANE_Status sane_set_io_mode(SANE_Handle handle, SANE_Bool non_blocking)
{
    (void)handle;
    return non_blocking ? SANE_STATUS_UNSUPPORTED : SANE_STATUS_GOOD;
}

SANE_Status sane_get_select_fd(SANE_Handle handle, SANE_Int *fd)
{
    (void)handle;
    (void)fd;
    return SANE_STATUS_UNSUPPORTED;
}
