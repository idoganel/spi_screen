#include "draw_prof.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)
static draw_prof_state_t test_state;
static uint32_t test_time;
static uint32_t test_clock(void) { return test_time; }
int main(void)
{
    static const char a[] = "a", b[] = "b", a_other[] = "a";
    char report[2048], tags[DRAW_PROF_TAGS + 1];
    draw_prof_start(&test_state, test_clock);
    test_time = UINT32_MAX - 9;
    draw_prof_begin(a);
    test_time += 5;
    draw_prof_begin(b);
    test_time += 10;
    draw_prof_end(b);
    test_time += 5;
    draw_prof_end(a);
    draw_prof_begin(a_other); draw_prof_end(a_other);
    draw_prof_stop();
    CHECK(test_state.count == 3 && test_state.tags[0].cycles == 20);
    CHECK(test_state.tags[0].self_cycles == 10 && test_state.tags[1].cycles == 10);
    CHECK(test_state.tags[0].calls == 1 && !test_state.mismatches);
    draw_prof_begin(a); draw_prof_end(a);
    CHECK(test_state.tags[0].calls == 1);
    draw_prof_report(&test_state, 1000000, 2, 20, report, sizeof(report));
    CHECK(strstr(report, "10.00 0.500 5.00 50.00 a"));
    draw_prof_report(&test_state, 0, 0, 0, report, 1);
    CHECK(!report[0]);
    draw_prof_start(&test_state, test_clock);
    for(unsigned i = 0; i < DRAW_PROF_TAGS + 1; ++i) {
        draw_prof_begin(&tags[i]); ++test_time; draw_prof_end(&tags[i]);
    }
    CHECK(test_state.count == DRAW_PROF_TAGS && test_state.overflow == 1);
    draw_prof_stop();
    draw_prof_start(&test_state, test_clock);
    for(unsigned i = 0; i < DRAW_PROF_DEPTH + 2; ++i) draw_prof_begin(a);
    for(unsigned i = 0; i < DRAW_PROF_DEPTH + 2; ++i) draw_prof_end(a);
    CHECK(test_state.depth == 0 && test_state.skipped == 0 && test_state.overflow == 2);
    draw_prof_end(a);
    CHECK(test_state.mismatches == 1);
    draw_prof_stop();
    puts("profiler nesting, pointer keys, wrap, overflow, disabled and report passed");
    return 0;
}
