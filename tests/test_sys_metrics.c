#include "sys_metrics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
int main(void)
{
    sys_counter_t c = {UINT32_MAX - 3U, 123};
    CHECK(sys_counter_extend(&c, 2) == 129);
    CHECK(sys_counter_extend(&c, 2) == 129);
    CHECK(sys_counter_extend(&c, UINT32_MAX - 1U) == UINT64_C(4294967421));
    CHECK(sys_counter_extend(&c, 3) == UINT64_C(4294967426));
    sys_hist_t h = {0};
    CHECK(sys_hist_percentile(&h, 95) == 0);
    for (unsigned i = 1; i <= 100; ++i) { sys_hist_add(&h, i * 1000); }
    CHECK(h.count == 100 && h.maximum == 100000);
    CHECK(sys_hist_percentile(&h, 50) == 51000);
    CHECK(sys_hist_percentile(&h, 95) == 96000);
    CHECK(sys_hist_percentile(&h, 99) == 100000);
    CHECK(sys_hist_percentile(&h, 0) == 0 && sys_hist_percentile(&h, 101) == 0);
    memset(&h, 0, sizeof(h));
    sys_hist_add(&h, 0); sys_hist_add(&h, 999); sys_hist_add(&h, 500000);
    CHECK(sys_hist_percentile(&h, 50) == 1000 && sys_hist_percentile(&h, 99) == 500000);
    sys_periods_t periods = {0};
    sys_period_add(&periods, 33000);
    sys_period_add(&periods, 33333);
    sys_period_add(&periods, 33334);
    CHECK(periods.count == 3 && periods.over33 == 1 && periods.over50 == 0);
    sys_period_add(&periods, 50000);
    sys_period_add(&periods, 50001);
    CHECK(periods.count == 5 && periods.over33 == 3 && periods.over50 == 1);
    periods = (sys_periods_t){0};
    CHECK(!periods.count && !periods.over33 && !periods.over50);
    sys_line_t s = {0}; char text[1024], tiny[4] = "xxx";
    s.t = 2000; s.frames = 125; s.p95_us = 12345; s.cpu_idle = 77;
    s.heap_min = UINT32_MAX; s.http_bytes = 123; s.over33 = 1; s.periods = 3; s.idle_ticks = 1540;
    s.over50 = 2;
    size_t n = sys_line_format(text, sizeof(text), &s);
    CHECK(n == strlen(text) && strstr(text, "SYS t=2000 cpu_idle=77 fps=62.500 p95_ms=12.345 ") == text);
    CHECK(strstr(text, "heap_min=4294967295") &&
          strstr(text, "http_bytes=123 video_fps=0.000 over33=1 periods=3 idle_ticks=1540 over50=2\r\n"));
    CHECK(!sys_line_format(tiny, sizeof(tiny), &s) && tiny[0] == 0);
    CHECK(!sys_line_format(NULL, 0, &s));
    memset(&s, 0xff, sizeof(s));
    CHECK(sys_line_format(text, sizeof(text), &s) != 0);
    /* A host process-CPU microbenchmark, not a fabricated M33 measurement. */
    const unsigned iterations = 1000000;
    clock_t begin = clock();
    for (unsigned i = 0; i < iterations; ++i) {
        sys_hist_add(&h, i & 16383U); (void)sys_counter_extend(&c, i);
    }
    double us = (double)(clock() - begin) * 1000000.0 / CLOCKS_PER_SEC / iterations;
    printf("SYS host histogram+wrap us/sample=%.6f expected_at_62.5_fps_pct=%.6f count=%lu\n",
        us, us * 62.5 / 10000, (unsigned long)h.count);
    puts("histogram edges/overflow, quantiles, multi-wrap counter and complete formatter passed");
    return 0;
}
