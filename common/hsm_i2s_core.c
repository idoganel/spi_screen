#include "hsm_i2s_core.h"
#include <ctype.h>
#include <stddef.h>

static const char *const hsm_i2s_loads[] = {"NONE", "CPU", "CMAC", "CTR", "SHA", "RNG", "MIX"};

const char *hsm_i2s_load_name(hsm_i2s_load_t load)
{
    return hsm_i2s_loads[load];
}

const char *hsm_i2s_verdict_name(hsm_i2s_verdict_t verdict)
{
    static const char *const names[] = {"CLEAN", "HSM_ONLY_FAULT", "LOAD_FAULT", "HSM_FAULT"};
    return names[verdict];
}

static bool hsm_i2s_word(const char **line, const char *word)
{
    const char *p = *line;
    while (isspace((unsigned char)*p)) { ++p; }
    while (*word && toupper((unsigned char)*p) == *word) { ++p; ++word; }
    if (*word || (*p && !isspace((unsigned char)*p))) { return false; }
    while (isspace((unsigned char)*p)) { ++p; }
    *line = p;
    return true;
}

static bool hsm_i2s_number(const char **line, uint32_t max, uint32_t *out)
{
    const char *p = *line;
    uint32_t n = 0;
    if (!isdigit((unsigned char)*p)) { return false; }
    do {
        n = n * 10 + (uint32_t)(*p++ - '0');
        if (n > max) { return false; }
    } while (isdigit((unsigned char)*p));
    if (!n || (*p && !isspace((unsigned char)*p))) { return false; }
    while (isspace((unsigned char)*p)) { ++p; }
    *out = n;
    *line = p;
    return true;
}

hsm_i2s_command_t hsm_i2s_parse(const char *line, hsm_i2s_case_t *request)
{
    hsm_i2s_case_t parsed = {0};
    if (!hsm_i2s_word(&line, "HSMI2S")) { return HSM_I2S_OTHER; }
    if (hsm_i2s_word(&line, "STATUS")) { return *line ? HSM_I2S_INVALID : HSM_I2S_STATUS; }
    if (hsm_i2s_word(&line, "STOP")) { return *line ? HSM_I2S_INVALID : HSM_I2S_STOP; }
    if (hsm_i2s_word(&line, "SUITE")) {
        if (!hsm_i2s_number(&line, 600, &parsed.seconds) || *line) { return HSM_I2S_INVALID; }
        *request = parsed;
        return HSM_I2S_SUITE;
    }
    if (!hsm_i2s_word(&line, "RUN")) { return HSM_I2S_INVALID; }
    for (parsed.load = HSM_I2S_NONE; parsed.load <= HSM_I2S_MIX; ++parsed.load) {
        if (hsm_i2s_word(&line, hsm_i2s_load_name(parsed.load))) { break; }
    }
    if (parsed.load > HSM_I2S_MIX || !hsm_i2s_number(&line, 4096, &parsed.bytes) ||
        (parsed.bytes != 64 && parsed.bytes != 1024 && parsed.bytes != 4096) ||
        !hsm_i2s_number(&line, 600, &parsed.seconds)) { return HSM_I2S_INVALID; }
    parsed.lcd = hsm_i2s_word(&line, "LCD");
    if (*line) { return HSM_I2S_INVALID; }
    *request = parsed;
    return HSM_I2S_RUN;
}

bool hsm_i2s_suite_case(unsigned index, uint32_t seconds, hsm_i2s_case_t *out)
{
    static const hsm_i2s_case_t cases[] = {
        {HSM_I2S_NONE, 1024, 0, false}, {HSM_I2S_CPU, 1024, 0, false},
        {HSM_I2S_CMAC, 1024, 0, false}, {HSM_I2S_CTR, 1024, 0, false},
        {HSM_I2S_SHA, 1024, 0, false}, {HSM_I2S_RNG, 1024, 0, false},
        {HSM_I2S_MIX, 1024, 0, false}, {HSM_I2S_MIX, 64, 0, false},
        {HSM_I2S_MIX, 4096, 0, false}, {HSM_I2S_CPU, 1024, 0, true},
        {HSM_I2S_MIX, 1024, 0, true},
    };
    _Static_assert(sizeof(cases) / sizeof(cases[0]) == HSM_I2S_CASES, "suite length");
    if (index >= HSM_I2S_CASES) { return false; }
    *out = cases[index];
    out->seconds = seconds;
    return true;
}

hsm_i2s_load_t hsm_i2s_operation(hsm_i2s_load_t load, uint32_t op)
{
    return load == HSM_I2S_MIX ? (hsm_i2s_load_t)(HSM_I2S_CMAC + op % 4) : load;
}

hsm_i2s_counters_t hsm_i2s_delta(hsm_i2s_counters_t start, hsm_i2s_counters_t end)
{
    return (hsm_i2s_counters_t){
        end.samples - start.samples, end.underruns - start.underruns,
        end.recoveries - start.recoveries, end.errors - start.errors,
        end.timeouts - start.timeouts, end.drain_timeouts - start.drain_timeouts,
        end.lcd_timeouts - start.lcd_timeouts, end.lcd_cancels - start.lcd_cancels,
        end.idle_ticks - start.idle_ticks,
    };
}

hsm_i2s_verdict_t hsm_i2s_verdict(hsm_i2s_load_t load, bool hsm_fault, bool stream_fault,
                                  bool none_clean, bool cpu_clean)
{
    if (hsm_fault) { return HSM_I2S_HSM_FAULT; }
    if (!stream_fault) { return HSM_I2S_CLEAN; }
    return load >= HSM_I2S_CMAC && none_clean && cpu_clean ? HSM_I2S_ONLY_FAULT : HSM_I2S_LOAD_FAULT;
}

bool hsm_i2s_duty_matches(uint32_t control_pct, uint32_t load_pct)
{
    uint32_t difference = control_pct > load_pct ? control_pct - load_pct : load_pct - control_pct;
    return difference <= 5;
}

bool hsm_i2s_watch_expired(uint32_t now, hsm_i2s_watch_t watch)
{
    return watch.pending && now - watch.started >= HSM_I2S_OP_TIMEOUT_MS;
}

hsm_i2s_end_t hsm_i2s_end(uint32_t now, uint32_t started, uint32_t duration,
                          bool audio_failed, bool stop, hsm_i2s_watch_t watch)
{
    if (hsm_i2s_watch_expired(now, watch)) { return HSM_I2S_HSM_TIMEOUT; }
    if (audio_failed) { return HSM_I2S_AUDIO_LATCH; }
    if (stop) { return HSM_I2S_USER_STOP; }
    return now - started >= duration ? HSM_I2S_DEADLINE : HSM_I2S_CONTINUE;
}
