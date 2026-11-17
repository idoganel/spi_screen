#ifndef WIFI_PORT_H
#define WIFI_PORT_H
#include <stddef.h>

/* Dumps the SDK diagnostic ring to the console (CC35_WIFI_DIAG=1 builds); no-op otherwise. */
void wifi_diag_dump(void);
void wifi_diag_report(char *out, size_t capacity);

#endif
