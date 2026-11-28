#include "lvport_model.h"
#if CC35_LVGL_DEMOS
#include "lvdemos/ui_lvdemos.h"
#endif
#include <ctype.h>
#include <string.h>

const lvport_mode_info_t lvport_modes[LVPORT_MODE_COUNT] = {
    {"dtcm8s", 0, 1, 0, 0}, {"dtcm8c", 0, 0, 1, 0}, {"dmem16", 1, 0, 0, 1}
};

int lvport_parse(const char *line, lvport_request_t *request)
{
    char words[4][16] = {{0}};
    unsigned count = 0;
    while (*line) {
        unsigned n = 0;
        while (isspace((unsigned char)*line)) { ++line; }
        if (!*line) { break; }
        if (count == 4) { return strcmp(words[0], "LV") == 0 ? -1 : 0; }
        while (*line && !isspace((unsigned char)*line)) {
            if (n == 15) { return strcmp(words[0], "LV") == 0 ? -1 : 0; }
            words[count][n++] = (char)toupper((unsigned char)*line++);
        }
        ++count;
    }
    if (count == 1 && strcmp(words[0], "APP") == 0) { request->operation = LVPORT_APP; request->value = 0; return 1; }
    if (!count || strcmp(words[0], "LV") != 0) { return 0; }
    request->value = 0;
    if (count == 2) {
        static const char *names[] = {"STATS", "PAUSE", "RESUME", "BENCH", "PROF"};
        static const lvport_operation_t ops[] = {LVPORT_STATS, LVPORT_PAUSE, LVPORT_RESUME, LVPORT_BENCH, LVPORT_PROF};
        for (unsigned i = 0; i < 5; ++i) {
            if (strcmp(words[1], names[i]) == 0) {
                request->operation = ops[i];
                if (ops[i] == LVPORT_BENCH || ops[i] == LVPORT_PROF) { request->value = 5; }
                return 1;
            }
        }
    }
    if (count != 3) { return -1; }
    if (strcmp(words[1], "MODE") == 0) {
        static const char *names[] = {"DTCM8S", "DTCM8C", "DMEM16"};
        for (unsigned i = 0; i < LVPORT_MODE_COUNT; ++i) {
            if (strcmp(words[2], names[i]) == 0) {
                request->operation = LVPORT_MODE; request->value = i; return 1;
            }
        }
    } else if (strcmp(words[1], "SCENE") == 0) {
        request->operation = LVPORT_SCENE;
        if (strcmp(words[2], "FAN") == 0) { return 1; }
        if (strcmp(words[2], "FULL") == 0) { request->value = 1; return 1; }
        if (strcmp(words[2], "ASSETS") == 0) { request->value = 2; return 1; }
        if (strcmp(words[2], "APP") == 0) { request->value = 3; return 1; }   /* demo: watch / fan / video */
#if CC35_LVGL_DEMOS
        ui_lvdemos_scene_t demo = ui_lvdemos_parse(words[2]);
        if (demo) { request->value = LVPORT_LVDEMOS_OFFSET + (unsigned)demo; return 1; }
#endif
    } else if (strcmp(words[1], "PERF") == 0 || strcmp(words[1], "MEM") == 0) {
        request->operation = strcmp(words[1], "MEM") == 0 ? LVPORT_MEM : LVPORT_PERF;
        if (strcmp(words[2], "0") == 0) { return 1; }
        if (strcmp(words[2], "1") == 0) { request->value = 1; return 1; }
    } else if (strcmp(words[1], "DEMO") == 0) {
#if CC35_LVGL_DEMOS
        if (strcmp(words[2], "RESULT") == 0) { request->operation = LVPORT_DEMO_RESULT; return 1; }
#endif
        request->operation = LVPORT_DEMO;
        if (strcmp(words[2], "SWEEP") == 0) { return 1; }
        if (strcmp(words[2], "REALISTIC") == 0) { request->value = 1; return 1; }
        if (strcmp(words[2], "OFF") == 0) { request->value = 2; return 1; }
        if (strcmp(words[2], "LIVE") == 0) { request->value = 3; return 1; }
    } else if (strcmp(words[1], "BENCH") == 0 || strcmp(words[1], "PROF") == 0) {
        unsigned seconds = 0;
        for (const char *p = words[2]; *p; ++p) {
            if (*p < '0' || *p > '9' || seconds > 60) { return -1; }
            seconds = seconds * 10 + (unsigned)(*p - '0');
        }
        if (seconds && seconds <= 60) {
            request->operation = strcmp(words[1], "BENCH") == 0 ? LVPORT_BENCH : LVPORT_PROF;
            request->value = seconds; return 1;
        }
    }
    return -1;
}

void lvport_summarize(const lvport_counts_t *c, uint32_t ms, uint32_t hz, lvport_summary_t *out)
{
    memset(out, 0, sizeof(*out));
    if (ms) { out->fps_milli = (uint32_t)((uint64_t)c->frames * 1000000 / ms); }
    if (ms && hz) {
        uint64_t share = c->busy * 1000000 / ((uint64_t)ms * hz);
        out->busy_permille = (uint32_t)(share > 1000 ? 1000 : share);
    }
    if (!c->frames) { return; }
    out->bands_milli = (uint32_t)(c->bands * 1000 / c->frames);
    out->bytes = (uint32_t)(c->bytes / c->frames);
    if (!hz) { return; }
    out->render_us = (uint32_t)(c->render * 1000000 / hz / c->frames);
    out->wait_us = (uint32_t)(c->wait * 1000000 / hz / c->frames);
    out->swap_us = (uint32_t)(c->swap * 1000000 / hz / c->frames);
}
