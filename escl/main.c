#include "escl_http.h"

#include "chmp.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

int main(int argc, char **argv)
{
    const char *host = getenv("PRINTER_HOST");
    unsigned port = 8080;
    int verbose = 0;
    int i;
    char model[128];
    char serial[64];
    chmp_status st;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--host") && i + 1 < argc)
            host = argv[++i];
        else if (!strcmp(argv[i], "--port") && i + 1 < argc)
            port = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--verbose"))
            verbose = 1;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            fprintf(stderr,
                    "Usage: %s --host PRINTER [--port 8080] [-v]\n"
                    "Env: PRINTER_HOST\n"
                    "\n"
                    "eSCL gateway for CHMP printers. ScannerCapabilities is served\n"
                    "locally; MakeAndModel and SerialNumber come from SNMP when\n"
                    "the printer is reachable. The printer IP is only contacted for\n"
                    "SNMP at start and on ScanJobs.\n",
                    argv[0]);
            return 0;
        }
    }

    if (!host || !host[0]) {
        fprintf(stderr, "ERROR: set --host or PRINTER_HOST\n");
        return 2;
    }

    /* As PID 1 (Docker), default SIGINT/SIGTERM are ignored — install handlers. */
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_signal;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
    }
    setvbuf(stdout, NULL, _IOLBF, 0);

    escl_set_verbose(verbose);
    escl_set_printer_host(host);

    model[0] = '\0';
    serial[0] = '\0';
    st = chmp_query_model(host, model, sizeof(model));
    if (st == CHMP_OK && model[0]) {
        char pretty[160];
        /* SNMP MDL is often "E470 series"; present as Canon … */
        if (strncasecmp(model, "Canon", 5) == 0)
            snprintf(pretty, sizeof(pretty), "%s", model);
        else
            snprintf(pretty, sizeof(pretty), "Canon %s", model);
        escl_set_make_and_model(pretty);
        printf("SNMP model: %s\n", pretty);
    } else {
        fprintf(stderr,
                "WARNING: SNMP model query failed for %s (%s); "
                "using generic name. Capabilities still served, but scans will fail "
                "until the printer is reachable.\n",
                host, chmp_strerror(st));
        escl_set_make_and_model("Canon scanner (CHMP)");
    }

    st = chmp_query_serial(host, serial, sizeof(serial));
    if (st == CHMP_OK && serial[0]) {
        escl_set_serial_number(serial);
        printf("SNMP serial: %s\n", serial);
    } else {
        fprintf(stderr, "WARNING: SNMP serial query failed for %s (%s)\n",
                host, chmp_strerror(st));
        escl_set_serial_number(NULL);
    }

    if (escl_start(port) != 0) {
        perror("escl_start");
        return 1;
    }
    printf("eSCL listening on :%u  (printer %s)\n", port, host);
    printf("  curl -s http://127.0.0.1:%u/eSCL/ScannerCapabilities\n", port);
    printf("  curl -s http://[::1]:%u/eSCL/ScannerCapabilities\n", port);
    if (verbose)
        printf("verbose request logging enabled\n");
    while (!g_stop)
        sleep(1);
    printf("shutting down\n");
    return 0;
}
