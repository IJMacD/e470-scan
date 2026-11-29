#ifndef ESCL_HTTP_H
#define ESCL_HTTP_H

void escl_set_printer_host(const char *host);
void escl_set_verbose(int verbose);
void escl_set_make_and_model(const char *model);
void escl_set_serial_number(const char *serial);

/* Returns 0 on success. */
int escl_start(unsigned port);

#endif
