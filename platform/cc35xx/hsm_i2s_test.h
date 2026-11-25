#ifndef CC35_HSM_I2S_TEST_H
#define CC35_HSM_I2S_TEST_H

#include <stdint.h>

int hsm_i2s_test_command(const char *line);
void hsm_i2s_test_poll(void);
int hsm_i2s_test_busy(void);
void hsm_i2s_test_help(void);

/* Generated SDK adapters publish diagnostics before status is discarded. */
void hsm_i2s_irq_seen(uint32_t flags);
void hsm_i2s_token_result(int status);

#endif
