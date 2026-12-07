#include "chmp_internal.h"

#include <time.h>
#include <unistd.h>

static int find_jpeg_soi(const uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i + 1 < n && i < 64; i++) {
        if (p[i] == 0xFF && p[i + 1] == 0xD8)
            return 1;
    }
    return 0;
}

static size_t estimate_jpeg_size(const chmp_region *region, int gray)
{
    double bpp = gray ? 0.35 : 0.7;
    size_t n = (size_t)(region->width * region->height * bpp);
    return n < 64000 ? 64000 : n;
}

chmp_status chmp_scan_jpeg(chmp_client *c,
                           const chmp_region *region,
                           int dpi,
                           int gray,
                           uint8_t **out_jpeg,
                           size_t *out_len)
{
    struct chmp_buf resp, image;
    chmp_status st;
    uint8_t *params = NULL;
    size_t params_len = 0, n = 0;
    const uint8_t *cmd;
    time_t deadline;
    int i, empty_streak = 0;
    int poll_ed20;

    if (!c || !region || !out_jpeg || !out_len)
        return CHMP_ERR_PARAM;
    if (dpi != 75 && dpi != 150 && dpi != 300 && dpi != 600) {
        chmp_set_error(c, "unsupported dpi %d", dpi);
        return CHMP_ERR_PARAM;
    }
    if (region->width < 1 || region->height < 1) {
        chmp_set_error(c, "invalid region");
        return CHMP_ERR_PARAM;
    }

    *out_jpeg = NULL;
    *out_len = 0;
    poll_ed20 = region->auto_mode ? 1 : 0;

    chmp_buf_init(&resp);
    chmp_buf_init(&image);

    params = chmp_build_scan_params(dpi, region, gray, &params_len);
    if (!params) {
        st = CHMP_ERR_NOMEM;
        goto done;
    }

    cmd = chmp_xml_mode_shift(" ", &n);
    st = chmp_exchange(c, cmd, n, &resp, "ModeShift blank");
    if (st != CHMP_OK)
        goto done;
    st = chmp_xml_ok(c, resp.data, resp.len, "ModeShift blank");
    if (st != CHMP_OK)
        goto done;

    cmd = chmp_cmd_capability(&n);
    st = chmp_exchange(c, cmd, n, &resp, "Capability pre");
    if (st != CHMP_OK)
        goto done;
    chmp_log_capability(c, resp.data, resp.len, "Capability pre");

    cmd = chmp_xml_start_job(&n);
    st = chmp_exchange(c, cmd, n, &resp, "StartJob");
    if (st != CHMP_OK)
        goto done;
    st = chmp_xml_ok(c, resp.data, resp.len, "StartJob");
    if (st != CHMP_OK)
        goto done;

    cmd = chmp_xml_mode_shift("00000001", &n);
    st = chmp_exchange(c, cmd, n, &resp, "ModeShift job");
    if (st != CHMP_OK)
        goto done;
    st = chmp_xml_ok(c, resp.data, resp.len, "ModeShift job");
    if (st != CHMP_OK)
        goto done;

    cmd = chmp_cmd_start_session(0, &n);
    st = chmp_exchange(c, cmd, n, &resp, "StartSession");
    if (st != CHMP_OK)
        goto done;
    st = chmp_require_ok(c, resp.data, resp.len, "StartSession");
    if (st != CHMP_OK)
        goto done;

    cmd = chmp_cmd_capability(&n);
    st = chmp_exchange(c, cmd, n, &resp, "Capability session");
    if (st != CHMP_OK)
        goto done;
    chmp_log_capability(c, resp.data, resp.len, "Capability session");

    st = chmp_exchange(c, params, params_len, &resp, "ScanParam3");
    if (st != CHMP_OK)
        goto done;
    st = chmp_require_ok(c, resp.data, resp.len, "ScanParam3");
    if (st != CHMP_OK)
        goto done;

    cmd = chmp_cmd_scan_start(&n);
    st = chmp_exchange(c, cmd, n, &resp, "ScanStart3");
    if (st != CHMP_OK)
        goto done;
    st = chmp_require_ok(c, resp.data, resp.len, "ScanStart3");
    if (st != CHMP_OK)
        goto done;

    if (poll_ed20) {
        for (i = 0; i < 8; i++) {
            cmd = chmp_cmd_wait_status(&n);
            st = chmp_exchange(c, cmd, n, &resp, "WaitStatus");
            if (st != CHMP_OK)
                goto done;
            usleep(200000);
        }
    }

    deadline = time(NULL) + 180;
    while (1) {
        char err[512];
        chmp_word word;
        chmp_step step;

        cmd = chmp_cmd_status3(&n);
        st = chmp_exchange(c, cmd, n, &resp, "Status3");
        if (st != CHMP_OK)
            goto done;

        chmp_log_reply_checksum(c, resp.data, resp.len, "Status3");
        word = chmp_classify_reply(resp.data, resp.len, NULL);
        step = chmp_status3_step(resp.data, resp.len, err, sizeof err);
        if (word == CHMP_WORD_BUSY)
            chmp_vlog(c, "Status3 busy");
        else if (word == CHMP_WORD_OK && resp.len > 8)
            chmp_vlog(c, "status byte[8]=0x%02x (%s)", resp.data[8],
                      chmp_progress_name(resp.data[8]));

        if (step == CHMP_STEP_ABORT) {
            chmp_set_error(c, "%s", err);
            st = CHMP_ERR_PROTO;
            goto done;
        }
        if (step == CHMP_STEP_READY)
            break;
        if (time(NULL) > deadline) {
            chmp_set_error(c, "timed out waiting for scan data");
            st = CHMP_ERR_TIMEOUT;
            goto done;
        }
        usleep(350000);
    }

    cmd = chmp_cmd_get_dimensions(&n);
    st = chmp_exchange(c, cmd, n, &resp, "GetDimensions");
    if (st != CHMP_OK)
        goto done;
    chmp_log_dimensions(c, resp.data, resp.len, region->height);

    (void)estimate_jpeg_size(region, gray);

    for (i = 0; i < 5000; i++) {
        int end = 0;
        const uint8_t *chunk = NULL;
        size_t chunk_len = 0;

        cmd = chmp_cmd_read_image(&n);
        st = chmp_exchange(c, cmd, n, &resp, "ReadImage");
        if (st != CHMP_OK)
            goto done;

        {
            char err[512];
            chmp_step step = chmp_read_image_step(resp.data, resp.len, err, sizeof err);
            if (step == CHMP_STEP_ABORT) {
                chmp_set_error(c, "%s", err);
                st = CHMP_ERR_PROTO;
                goto done;
            }
            if (step == CHMP_STEP_CONTINUE) {
                chmp_vlog(c, "ReadImage busy");
                usleep(50000);
                continue;
            }
        }

        if (resp.len >= 16 && resp.data[8] == 0x01 && !find_jpeg_soi(resp.data, resp.len) &&
            resp.len < 512 && image.len > 0) {
            chmp_vlog(c, "trailing status block (%zu bytes), stopping", resp.len);
            break;
        }

        st = chmp_parse_image_block(c, resp.data, resp.len, &end, &chunk, &chunk_len);
        if (st != CHMP_OK)
            goto done;

        if (chunk_len) {
            if (chmp_buf_append(&image, chunk, chunk_len) != 0) {
                st = CHMP_ERR_NOMEM;
                goto done;
            }
            empty_streak = 0;
            chmp_vlog(c, "chunk=%zu total=%zu end=%d", chunk_len, image.len, end);
        } else {
            empty_streak++;
            usleep(50000);
            (void)empty_streak;
        }
        if (end)
            break;
    }
    if (i >= 5000) {
        chmp_set_error(c, "ReadImage loop hit limit");
        st = CHMP_ERR_PROTO;
        goto done;
    }

    if (image.len < 2 || image.data[0] != 0xFF || image.data[1] != 0xD8) {
        chmp_set_error(c, "output is not JPEG");
        st = CHMP_ERR_PROTO;
        goto done;
    }

    /* Cleanup best-effort */
    cmd = chmp_cmd_finish(&n);
    chmp_exchange(c, cmd, n, &resp, "Finish");
    cmd = chmp_cmd_abort_session(&n);
    if (chmp_exchange(c, cmd, n, &resp, "AbortSession") == CHMP_OK)
        chmp_log_abort(c, resp.data, resp.len);
    cmd = chmp_xml_end_job(&n);
    chmp_exchange(c, cmd, n, &resp, "EndJob");

    *out_jpeg = image.data;
    *out_len = image.len;
    image.data = NULL;
    image.len = 0;
    st = CHMP_OK;

done:
    free(params);
    chmp_buf_free(&resp);
    chmp_buf_free(&image);
    return st;
}
