#ifndef SIV_DEBUG_H
#define SIV_DEBUG_H

#include <stdint.h>

#ifdef SIV_DEBUG_TRACE
void siv_debug_begin(void);
void siv_debug_stage(uint32_t stage);
#else
#define siv_debug_begin() ((void)0)
#define siv_debug_stage(stage) ((void)(stage))
#endif

#endif
