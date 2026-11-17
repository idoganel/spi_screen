#ifndef CC35_BRINGUP_H
#define CC35_BRINGUP_H
#include <stdint.h>
#include <stddef.h>
void cc35_start(void (*task)(void *));
void cc35_console_init(void);
void cc35_console_write(const char *text);
int cc35_console_read(uint8_t *byte);
size_t cc35_console_read_bytes(void *bytes, size_t capacity);
int cc35_console_reopen(uint32_t baud);
void cc35_delay_ms(uint32_t ms);
void cc35_memory_report(void);
#endif
