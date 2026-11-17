#ifndef DRAW_PROF_HOOKS_H
#define DRAW_PROF_HOOKS_H
#include "draw_prof.h"
#define LV_PROFILER_BEGIN_TAG(tag) draw_prof_begin(tag)
#define LV_PROFILER_END_TAG(tag) draw_prof_end(tag)
#define LV_PROFILER_BEGIN LV_PROFILER_BEGIN_TAG(__func__)
#define LV_PROFILER_END LV_PROFILER_END_TAG(__func__)
#endif
