#include "hsm_i2s_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* assert() would open a Windows dialog and stall the check script. */
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void test_parse(void)
{
    hsm_i2s_case_t c;
    CHECK(hsm_i2s_parse("LCD STATUS", &c) == HSM_I2S_OTHER);
    CHECK(hsm_i2s_parse("HSMI2SISH STATUS", &c) == HSM_I2S_OTHER);
    CHECK(hsm_i2s_parse(" hsmi2s\tstatus \r\n", &c) == HSM_I2S_STATUS);
    CHECK(hsm_i2s_parse("HSMI2S STOP", &c) == HSM_I2S_STOP);
    CHECK(hsm_i2s_parse("HSMI2S SUITE 600", &c) == HSM_I2S_SUITE && c.seconds == 600);
    CHECK(hsm_i2s_parse("HSMI2S RUN MiX 4096 600 lCd", &c) == HSM_I2S_RUN);
    CHECK(c.load == HSM_I2S_MIX && c.bytes == 4096 && c.seconds == 600 && c.lcd);
    CHECK(hsm_i2s_parse("HSMI2S RUN NONE 64 1", &c) == HSM_I2S_RUN);
    CHECK(c.load == HSM_I2S_NONE && c.bytes == 64 && c.seconds == 1 && !c.lcd);
    CHECK(hsm_i2s_parse("HSMI2S RUN SHA 1024 30", &c) == HSM_I2S_RUN && c.load == HSM_I2S_SHA);
    const char *invalid[] = {
        "HSMI2S", "HSMI2S STOP now", "HSMI2S STATUS RUN RNG 64 1", "HSMI2S SUITE 0",
        "HSMI2S SUITE 601", "HSMI2S SUITE 4294967297", "HSMI2S SUITE -1", "HSMI2S SUITE 1 lcd",
        "HSMI2S RUN BOGUS 64 1", "HSMI2S RUN CTR 63 20", "HSMI2S RUN CTR 1040 1",
        "HSMI2S RUN CTR 4097 1", "HSMI2S RUN CTR 64 0", "HSMI2S RUN CTR 64 601",
        "HSMI2S RUN CTR 64s 1", "HSMI2S RUN CMAC 64", "HSMI2S RUN RNG 64 1 lcd junk",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        CHECK(hsm_i2s_parse(invalid[i], &c) == HSM_I2S_INVALID);
    }
}

static void test_suite(void)
{
    const char *const names[] = {"NONE", "CPU", "CMAC", "CTR", "SHA", "RNG", "MIX", "MIX", "MIX", "CPU", "MIX"};
    hsm_i2s_case_t c;
    for (unsigned i = 0; i < HSM_I2S_CASES; ++i) {
        CHECK(hsm_i2s_suite_case(i, 200, &c));
        CHECK(!strcmp(names[i], hsm_i2s_load_name(c.load)));
        CHECK(c.seconds == 200 && c.lcd == (i >= 9));
        CHECK(c.bytes == (i == 7 ? 64U : i == 8 ? 4096U : 1024U));
    }
    CHECK(!hsm_i2s_suite_case(HSM_I2S_CASES, 1, &c));
    CHECK(hsm_i2s_operation(HSM_I2S_MIX, 0) == HSM_I2S_CMAC);
    CHECK(hsm_i2s_operation(HSM_I2S_MIX, 1) == HSM_I2S_CTR);
    CHECK(hsm_i2s_operation(HSM_I2S_MIX, 2) == HSM_I2S_SHA);
    CHECK(hsm_i2s_operation(HSM_I2S_MIX, UINT32_MAX) == HSM_I2S_RNG);
    CHECK(hsm_i2s_operation(HSM_I2S_SHA, 100) == HSM_I2S_SHA);
}

static void test_delta(void)
{
    hsm_i2s_counters_t a = {UINT32_MAX, 10, UINT32_MAX - 1, 2, 100, 200, UINT32_MAX, 7, UINT32_MAX - 9};
    hsm_i2s_counters_t b = {3, 12, 3, 5, 101, 209, 0, 8, 20};
    hsm_i2s_counters_t d = hsm_i2s_delta(a, b);
    CHECK(d.samples == 4 && d.underruns == 2 && d.recoveries == 5 && d.errors == 3);
    CHECK(d.timeouts == 1 && d.drain_timeouts == 9 && d.lcd_timeouts == 1 && d.lcd_cancels == 1);
    CHECK(d.idle_ticks == 30);
}

static void test_verdicts(void)
{
    for (hsm_i2s_load_t load = HSM_I2S_NONE; load <= HSM_I2S_MIX; ++load) {
        for (unsigned mask = 0; mask < 16; ++mask) {
            static const hsm_i2s_verdict_t controls[] = {
                HSM_I2S_CLEAN, HSM_I2S_HSM_FAULT, HSM_I2S_LOAD_FAULT, HSM_I2S_HSM_FAULT,
            };
            hsm_i2s_verdict_t wanted = controls[mask % 4];
            if (mask == 14 && load >= HSM_I2S_CMAC) { wanted = HSM_I2S_ONLY_FAULT; }
            CHECK(hsm_i2s_verdict(load, (mask & 1) != 0, (mask & 2) != 0,
                                  (mask & 4) != 0, (mask & 8) != 0) == wanted);
        }
    }
    CHECK(!strcmp(hsm_i2s_verdict_name(HSM_I2S_ONLY_FAULT), "HSM_ONLY_FAULT"));
    CHECK(hsm_i2s_duty_matches(40, 45));
    CHECK(hsm_i2s_duty_matches(40, 35));
    CHECK(!hsm_i2s_duty_matches(40, 34));
    CHECK(!hsm_i2s_duty_matches(40, 46));
}

static void test_watchdog(void)
{
    const uint32_t start = UINT32_MAX - 80;
    hsm_i2s_watch_t fake_hsm = {true, start};
    CHECK(hsm_i2s_end(start + 249U, start, 1000, false, false, fake_hsm) == HSM_I2S_CONTINUE);
    CHECK(hsm_i2s_end(start + 249U, start, 1000, true, false, fake_hsm) == HSM_I2S_AUDIO_LATCH);
    CHECK(hsm_i2s_end(start + 250U, start, 1000, false, false, fake_hsm) == HSM_I2S_HSM_TIMEOUT);
    /* Before the tick counter wraps, the deadline lies past the wrap. */
    CHECK(hsm_i2s_end(start + 10U, start, 1000, false, false, fake_hsm) == HSM_I2S_CONTINUE);
    fake_hsm.pending = false;
    CHECK(hsm_i2s_end(start + 250U, start, 1000, false, false, fake_hsm) == HSM_I2S_CONTINUE);
    CHECK(hsm_i2s_end(start + 251U, start, 1000, false, true, fake_hsm) == HSM_I2S_USER_STOP);
    CHECK(hsm_i2s_end(start + 999U, start, 1000, false, false, fake_hsm) == HSM_I2S_CONTINUE);
    CHECK(hsm_i2s_end(start + 1000U, start, 1000, false, false, fake_hsm) == HSM_I2S_DEADLINE);
}

int main(void)
{
    test_parse();
    test_suite();
    test_delta();
    test_verdicts();
    test_watchdog();
    return 0;
}
