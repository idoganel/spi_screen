/* Adapted from doom_cc35/wifi_port.c. SDK diagnostics may contain keys, so
 * discard arguments before formatting; no debug-ring escape hatch. */
#include "wifi_port.h"
#include <stdarg.h>
int Report(const char *format, ...) { (void)format; return 0; }
int ReportWithTime(const char *format, ...) { (void)format; return 0; }
int ReportNoLock(const char *format, ...) { (void)format; return 0; }
void syslog(int priority, const char *format, ...) { (void)priority; (void)format; }
void vsyslog(int priority, const char *format, va_list args) { (void)priority; (void)format; (void)args; }
void openlog(const char *ident, int option, int facility) { (void)ident; (void)option; (void)facility; }
void closelog(void) { }
void wifi_diag_dump(void) { }
void wifi_diag_report(char *out, size_t capacity) { if (capacity) { out[0] = 0; } }
