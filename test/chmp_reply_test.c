/* Checks reply parsers against the G3010 Canon PRINT capture. */
#include "chmp_internal.h"

#include <stdio.h>
#include <string.h>

static int fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", msg);
        fails++;
    }
}

/* Capability before StartSession. byte[18] == 0x00, sum == 0x0c. */
static const uint8_t CAP_BEFORE[24] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x01, 0x00, 0x03, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xfb
};

/* Capability after StartSession. byte[18] == 0x21. */
static const uint8_t CAP_AFTER[24] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x01, 0x00, 0x03, 0x00, 0x00,
    0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0x00, 0xda
};

static const uint8_t STATUS_IDLE[16] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const uint8_t STATUS_SCANNING[16] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xfe
};

static const uint8_t STATUS_READY[16] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xfd
};

/* Not in the pcap. pixma-rs saw 0x01 mid-scan; it must keep polling. */
static const uint8_t STATUS_PREPARE[16] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff
};

/* GetDimensions: bytes 10–11 = 0x0d99 = 3481 lines. */
static const uint8_t DIMENSIONS[16] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x0d, 0x99, 0x00, 0x00, 0x00, 0x5a
};

/* AbortSession reply from the capture. byte[8] == 0x28 means the session closed. */
static const uint8_t ABORT_CLOSED[16] = {
    0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const uint8_t BUSY[2] = { 0x14, 0x14 };
static const uint8_t NAK[2] = { 0x15, 0x15 };

static void expect_checksum(const uint8_t *p, size_t n, const char *msg)
{
    expect(chmp_reply_checksum_ok(p, n) == 1, msg);
}

int main(void)
{
    char err[512];
    struct chmp_client client;
    chmp_status st;

    expect(chmp_capability_mark(CAP_BEFORE, sizeof CAP_BEFORE) == 0x00,
           "capability mark before session");
    expect(chmp_capability_mark(CAP_AFTER, sizeof CAP_AFTER) == 0x21,
           "capability mark after session");
    expect_checksum(CAP_BEFORE, sizeof CAP_BEFORE, "capability checksum before");
    expect_checksum(CAP_AFTER, sizeof CAP_AFTER, "capability checksum after");

    expect_checksum(STATUS_IDLE, sizeof STATUS_IDLE, "idle checksum");
    expect_checksum(STATUS_SCANNING, sizeof STATUS_SCANNING, "scanning checksum");
    expect_checksum(STATUS_READY, sizeof STATUS_READY, "ready checksum");
    expect(strcmp(chmp_progress_name(STATUS_IDLE[8]), "idle") == 0, "idle name");
    expect(strcmp(chmp_progress_name(STATUS_SCANNING[8]), "scanning") == 0,
           "scanning name");
    expect(strcmp(chmp_progress_name(STATUS_READY[8]), "ready") == 0, "ready name");

    expect(chmp_status3_step(STATUS_IDLE, sizeof STATUS_IDLE, err, sizeof err)
               == CHMP_STEP_CONTINUE,
           "idle keeps polling");
    expect(chmp_status3_step(STATUS_SCANNING, sizeof STATUS_SCANNING, err, sizeof err)
               == CHMP_STEP_CONTINUE,
           "scanning keeps polling");
    expect(chmp_status3_step(STATUS_READY, sizeof STATUS_READY, err, sizeof err)
               == CHMP_STEP_READY,
           "ready stops the poll");

    expect(chmp_status3_step(STATUS_PREPARE, sizeof STATUS_PREPARE, err, sizeof err)
               == CHMP_STEP_CONTINUE,
           "0x01 is in progress");
    expect(strcmp(chmp_progress_name(0x01), "preparing") == 0, "0x01 name");
    expect(chmp_reply_checksum_ok(STATUS_PREPARE, sizeof STATUS_PREPARE) == 1,
           "preparing checksum");

    expect(chmp_abort_session_closed(ABORT_CLOSED, sizeof ABORT_CLOSED) == 1,
           "abort byte 0x28 closes the session");

    expect(chmp_dimension_lines(DIMENSIONS, sizeof DIMENSIONS) == 3481,
           "dimension line count");
    expect_checksum(DIMENSIONS, sizeof DIMENSIONS, "dimensions checksum");

    expect(chmp_classify_reply(BUSY, sizeof BUSY, NULL) == CHMP_WORD_BUSY, "busy word");
    expect(chmp_read_image_step(BUSY, sizeof BUSY, err, sizeof err) == CHMP_STEP_CONTINUE,
           "busy is retried");
    expect(chmp_status3_step(BUSY, sizeof BUSY, err, sizeof err) == CHMP_STEP_CONTINUE,
           "status busy keeps polling");

    expect(chmp_classify_reply(NAK, sizeof NAK, NULL) == CHMP_WORD_NAK, "nak word");
    expect(chmp_read_image_step(NAK, sizeof NAK, err, sizeof err) == CHMP_STEP_ABORT,
           "nak aborts ReadImage");
    expect(strstr(err, "0x1515") != NULL, "nak code in ReadImage error");
    expect(strstr(err, "CHMP version") != NULL, "nak mentions version");
    expect(strstr(err, "command framing") != NULL, "nak mentions framing");

    memset(&client, 0, sizeof client);
    st = chmp_require_ok(&client, NAK, sizeof NAK, "ScanStart3");
    expect(st == CHMP_ERR_PROTO, "setup nak is an error");
    expect(strstr(client.errbuf, "0x1515") != NULL, "setup nak code");
    expect(strstr(client.errbuf, "CHMP version or command framing") != NULL,
           "setup nak reason");

    expect(chmp_reply_checksum_ok(BUSY, sizeof BUSY) == -1,
           "short busy body is not checksummed");

    {
        static const char device_xml[] =
            "<ivec:response>OK</ivec:response>"
            "<ivec:interface_set id=\"wireless0\">"
            "<vcn:item>infrastructure_mode</vcn:item>"
            "<ivec:hwaddress><![CDATA[6C:3C:7C:9D:B7:F8]]></ivec:hwaddress>"
            "</ivec:interface_set>"
            "<ivec:interface_set id=\"wireless1\">"
            "<vcn:item>access_point_mode</vcn:item>"
            "<ivec:hwaddress><![CDATA[6E:3C:7C:9D:B7:F8]]></ivec:hwaddress>"
            "</ivec:interface_set>";
        static const char print_xml[] =
            "<ivec:response>OK</ivec:response>"
            "<ivec:status>idle</ivec:status>"
            "<ivec:status_detail/>";
        chmp_printer_status info;

        memset(&info, 0, sizeof info);
        chmp_status_apply_device((const uint8_t *)device_xml, strlen(device_xml), &info);
        chmp_status_apply_print((const uint8_t *)print_xml, strlen(print_xml), &info);
        expect(strcmp(info.device_response, "OK") == 0, "device response");
        expect(strcmp(info.print_response, "OK") == 0, "print response");
        expect(strcmp(info.print_state, "idle") == 0, "print state");
        expect(info.n_ifaces == 2, "two interfaces");
        expect(strcmp(info.ifaces[0].id, "wireless0") == 0, "iface 0 id");
        expect(strcmp(info.ifaces[0].method, "infrastructure_mode") == 0, "iface 0 method");
        expect(strcmp(info.ifaces[0].hwaddr, "6C:3C:7C:9D:B7:F8") == 0, "iface 0 mac");
        expect(strcmp(info.ifaces[1].id, "wireless1") == 0, "iface 1 id");
        expect(strcmp(info.ifaces[1].method, "access_point_mode") == 0, "iface 1 method");
        expect(strcmp(info.ifaces[1].hwaddr, "6E:3C:7C:9D:B7:F8") == 0, "iface 1 mac");
    }

    if (fails) {
        fprintf(stderr, "%d check(s) failed\n", fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
