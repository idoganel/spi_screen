#ifndef DRAW_PROF_H
#define DRAW_PROF_H
#include <stdint.h>
#include <stddef.h>

#define DRAW_PROF_TAGS 96
#define DRAW_PROF_DEPTH 32
typedef uint32_t (*draw_prof_clock_t)(void);
typedef struct {
    const char *tag;
    uint64_t cycles, self_cycles;
    uint32_t calls;
} draw_prof_tag_t;
typedef struct {
    const char *tag;
    uint32_t start;
    uint64_t children;
    unsigned index;
} draw_prof_scope_t;
typedef struct {
    draw_prof_tag_t tags[DRAW_PROF_TAGS];
    draw_prof_scope_t stack[DRAW_PROF_DEPTH];
    draw_prof_clock_t clock;
    unsigned count, depth, skipped;
    uint32_t overflow, mismatches;
} draw_prof_state_t;

/* One state per LVGL owner/draw worker. Clock deltas must fit uint32_t.
 * Tags have static lifetime and pointer identity; equal text need not coalesce. */
void draw_prof_start(draw_prof_state_t *state, draw_prof_clock_t clock);
/* Optional owner callback for host draw workers. Each owner must have its own
 * state, initialized before capture; stop/report only after all workers join. */
void draw_prof_set_context(draw_prof_state_t *(*context)(void));
void draw_prof_merge(draw_prof_state_t *destination, const draw_prof_state_t *source);
void draw_prof_stop(void);
void draw_prof_begin(const char *tag);
void draw_prof_end(const char *tag);
/* Report after stop: inclusive time ranks work; self time avoids double counting. */
void draw_prof_report(const draw_prof_state_t *state, uint32_t hz, uint32_t frames,
                      uint64_t render_cycles, char *out, size_t capacity);
#endif
