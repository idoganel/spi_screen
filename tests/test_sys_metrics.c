#include "sys_metrics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void test_gaps(void)
{
    sys_gaps_t g = {0};
    CHECK(sys_gaps_percentile(&g, 99) == 0 && sys_gaps_sd(&g) == 0);
    sys_gaps_add(&g, 33000);
    sys_gaps_add(&g, 34000);
    CHECK(g.min == 33000 && g.max == 34000 && g.sum / g.periods.count == 33500);
    CHECK(g.sum_sq == UINT64_C(2245000000) && sys_gaps_sd(&g) == 500);
    CHECK(sys_gaps_percentile(&g, 50) == 33023 && sys_gaps_percentile(&g, 95) == 34000);
    memset(&g, 0, sizeof(g));
    sys_gaps_add(&g, 16383); sys_gaps_add(&g, 16384);
    sys_gaps_add(&g, 50000); sys_gaps_add(&g, 50001);
    sys_gaps_add(&g, 66667); sys_gaps_add(&g, 66668);
    sys_gaps_add(&g, 81919); sys_gaps_add(&g, 81920);
    CHECK(g.bins[0] == 1 && g.bins[1] == 1);
    CHECK(g.bins[SYS_GAP_BINS - 2] == 1 && g.bins[SYS_GAP_BINS - 1] == 1);
    CHECK(g.periods.count == 8 && g.periods.over50 == 5 && g.over66 == 3);
    CHECK(sys_gaps_percentile(&g, 1) == 16383 && sys_gaps_percentile(&g, 99) == 81920);
    memset(&g, 0, sizeof(g));
    sys_gaps_add(&g, 100000);
    sys_gaps_add(&g, 17000000);
    CHECK(g.bins[SYS_GAP_BINS - 1] == 2 && g.max == 17000000);
    CHECK(g.sum == 17100000 && g.held_us == 17000000);
    CHECK(g.sum_sq == UINT64_C(289010000000000) && sys_gaps_sd(&g) == 8450000);
    CHECK(sys_gaps_percentile(&g, 99) == 17000000);
    memset(&g, 0, sizeof(g));
    sys_gaps_add(&g, 10); sys_gaps_add(&g, 11);
    CHECK(sys_gaps_sd(&g) == 0);
    sys_gaps_add(&g, 13);
    CHECK(sys_gaps_sd(&g) == 1);
    memset(&g, 0, sizeof(g));
    sys_gaps_add(&g, UINT32_MAX);
    CHECK(g.sum_sq == UINT64_C(18446744065119617025) && sys_gaps_sd(&g) == 0);
    sys_gaps_add(&g, UINT32_MAX);
    CHECK(g.sum_sq == UINT64_MAX && g.sum == 2 * (uint64_t)UINT32_MAX);
    CHECK(sys_gaps_percentile(&g, 99) == UINT32_MAX && sys_gaps_sd(&g) == 0);
}

static void test_tasks(void)
{
    sys_task_counter_t previous[] = {{1, 100}, {2, UINT32_MAX - 3U}, {3, 500}};
    sys_task_counter_t current[] = {{2, 2}, {4, 15}, {1, 130}};
    const uint32_t ticks[] = {6, 15, 30};
    const int exists[] = {1, 0, 1};
    for (size_t i = 0; i < sizeof(current) / sizeof(current[0]); ++i) {
        int known;
        CHECK(sys_task_delta(previous, 3, current[i], &known) == ticks[i]);
        CHECK(known == exists[i]);
    }
    char name[] = "Tmr Svc\t:=\nX";
    sys_task_name(name);
    CHECK(strcmp(name, "Tmr_Svc____X") == 0);
}

static void test_video_stream(void)
{
    sys_line_t line = {0};
    sys_video_stream_t video = {0};
    sys_video_stream_sample(&video, 500000, 1, &line);
    CHECK(line.vgap_max_us == 0 && line.video_age_ms == 0);
    video.playing = 1;
    sys_video_stream_frame(&video, UINT32_MAX - 999u, 17000000);
    sys_video_stream_frame(&video, 4000, 5000);
    sys_video_stream_sample(&video, 2000, 0, &line);
    CHECK(line.vgap_max_us == 17000000 && line.video_age_ms == 0);
    sys_video_stream_sample(&video, 16004000, 0, &line);
    CHECK(line.vgap_max_us == 17000000 && line.video_age_ms == 16000);
    sys_video_stream_sample(&video, 17004000, 1, &line);
    CHECK(line.vgap_max_us == 17000000 && line.video_age_ms == 17000);
    video.playing = 0;
    sys_video_stream_sample(&video, 17005000, 1, &line);
    CHECK(line.vgap_max_us == 0 && line.video_age_ms == 0);
    sys_video_stream_frame(&video, 17037000, 33000);
    sys_video_stream_sample(&video, 17037000, 1, &line);
    CHECK(line.vgap_max_us == 33000);
}

int main(void)
{
    test_gaps();
    test_tasks();
    test_video_stream();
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
    s.over50 = 2; s.fan_rpm = 2450; s.fan_duty = 50;
    s.spi_bytes = UINT32_MAX; s.spi_busy = 62500;
    s.vgap_max_us = 17000000; s.video_age_ms = 33; s.erase_ms = 16966;
    size_t n = sys_line_format(text, sizeof(text), &s);
    CHECK(n == strlen(text) && strstr(text, "SYS t=2000 cpu_idle=77 fps=62.500 p95_ms=12.345 ") == text);
    CHECK(strstr(text, "heap_min=4294967295") &&
          strstr(text, "http_bytes=123 video_fps=0.000 over33=1 periods=3 idle_ticks=1540 over50=2 fan_rpm=2450 fan_duty=50 "
                       "spi_bytes=4294967295 spi_busy=62500 "));
    const char *suffix = strstr(text, "vgap_max_us=");
    CHECK(suffix && strcmp(suffix, "vgap_max_us=17000000 video_age_ms=33 erase_ms=16966\r\n") == 0);
    CHECK(!sys_line_format(tiny, sizeof(tiny), &s) && tiny[0] == 0);
    CHECK(!sys_line_format(NULL, 0, &s));
    memset(&s, 0xff, sizeof(s));
    n = sys_line_format(text, sizeof(text), &s);
    CHECK(n == strlen(text) && n > 0 && n < 900);
    printf("SYS line with saturated counters: %zu bytes including CRLF\n", n);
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
